#include "engine/box_types.hpp"
#include "engine/renderer.hpp"
#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <numbers>
#include <stdexcept>
#include <string_view>
#include <unordered_set>
#include <vector>

using namespace meridian;
namespace {
using Microsoft::WRL::ComPtr;
using Image = std::vector<uint8_t>;
constexpr int width = 320, height = 224;
constexpr int cx = width / 2, cy = height / 2;
constexpr Vec3 red{1, 0, 0}, green{0, 1, 0}, white{1, 1, 1};
constexpr BoxFace faces[]{BoxFace::NegativeX, BoxFace::PositiveX, BoxFace::NegativeY,
                          BoxFace::PositiveY, BoxFace::NegativeZ, BoxFace::PositiveZ};
int checks = 0, failures = 0, draws = 0, picks = 0, samples = 0;

void check(bool ok, const char* why) {
    ++checks;
    if (!ok)
        throw std::runtime_error(why);
}
struct Device {
    ComPtr<ID3D11Device> gpu;
    ComPtr<ID3D11DeviceContext> context;
    Renderer renderer;
    explicit Device(std::string_view option) {
        ComPtr<IDXGIAdapter1> chosen;
        if (option == "--amd") {
            ComPtr<IDXGIFactory1> factory;
            if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
                throw std::runtime_error("Cannot enumerate graphics adapters");
            for (UINT i = 0;; ++i) {
                if (FAILED(factory->EnumAdapters1(i, chosen.ReleaseAndGetAddressOf())))
                    throw std::runtime_error("AMD adapter unavailable");
                DXGI_ADAPTER_DESC1 desc{};
                if (SUCCEEDED(chosen->GetDesc1(&desc)) && desc.VendorId == 0x1002 &&
                    !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
                    break;
            }
        }
        auto create = [&](D3D_DRIVER_TYPE type) {
            const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
            return D3D11CreateDevice(chosen.Get(), type, nullptr, 0, &level, 1, D3D11_SDK_VERSION,
                                     gpu.ReleaseAndGetAddressOf(), nullptr, context.ReleaseAndGetAddressOf());
        };
        bool warp = option == "--warp";
        if (!warp && FAILED(create(chosen ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE))) {
            if (!option.empty())
                throw std::runtime_error("Requested hardware unavailable");
            warp = true;
        }
        if (warp && FAILED(create(D3D_DRIVER_TYPE_WARP)))
            throw std::runtime_error("WARP unavailable");
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        DXGI_ADAPTER_DESC desc{};
        if (FAILED(gpu.As(&dxgi)) || FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&desc)))
            throw std::runtime_error("Cannot identify the D3D11 adapter");
        std::cout << "Taper QA on " << (warp ? "WARP" : "hardware") << " vendor 0x" << std::hex
                  << desc.VendorId << " device 0x" << desc.DeviceId << std::dec << '\n';
        check(option != "--amd" || desc.VendorId == 0x1002, "Unexpected adapter substitution");
        renderer.init(gpu.Get(), context.Get());
    }
    RenderStats draw(const Scene& s, uint32_t id = 0, const std::unordered_set<uint32_t>* group = nullptr,
                     const BoxTaper* preview = nullptr, int w = width, int h = height) {
        validate(s);
        renderer.draw(s, w, h, false, id, group, preview);
        ++draws;
        if (!renderer.warning().empty())
            throw std::runtime_error(renderer.warning());
        const auto stats = renderer.stats();
        check(renderer.view() && stats.width == w && stats.height == h, "Wrong render dimensions");
        return stats;
    }
    Image read() {
        auto image = renderer.pixels();
        check(image.size() == width * height * 4, "Missing RGBA readback");
        return image;
    }
    void pick(const Scene& s, int x, int y, uint32_t id) {
        const auto actual = renderer.pick(s, (x + .5f) / width, (y + .5f) / height);
        ++picks;
        if (actual != id)
            std::cout << "  At " << x << ',' << y << " expected ID " << id << " got " << actual << '\n';
        check(actual == id, "Incorrect selection ID");
    }
};

Scene calibration(Dimension dimension, CameraView view = CameraView::Free) {
    Scene s;
    s.dimension = dimension;
    s.style = Style::Clean;
    s.camera = {{0, 0, -4.2f}, {}, 90, 7, view};
    s.environment.background = {};
    s.environment.ambient = 1;
    s.environment.intensity = 0;
    s.environment.sunColor = white;
    s.environment.shadows = false;
    return s;
}
Entity box(uint32_t id, Vec3 position, Vec3 size, BoxTaper taper = {}, Vec3 color = white) {
    Entity e;
    e.id = id;
    e.position = position;
    e.size = size;
    e.taper = taper;
    e.color = color;
    return e;
}
int channel(const Image& frame, int x, int y, int k) {
    return frame.at(4 * (y * width + x) + k);
}
bool matches(const Image& frame, int x, int y, Vec3 color) {
    for (int k = 0; k < 3; ++k)
        if (std::abs(channel(frame, x, y, k) - 255 * color[k]) > 9)
            return false;
    return true;
}
void probe(Device& d, const Scene& scene, const Image& frame, int x, int y, uint32_t id, Vec3 color) {
    d.pick(scene, x, y, id);
    check(matches(frame, x, y, color), "Unexpected RGB at ID probe");
}

// Independently project the eight corners, then take their convex hull. No
// engine mesh, camera transform, ray test or rasterization helper is used.
struct Point {
    double x, y;
};
void rotate(double& x, double& y, float degrees) {
    const double radians = degrees * std::numbers::pi / 180;
    const double a = std::cos(radians), b = std::sin(radians), old = x;
    x = a * old - b * y;
    y = b * old + a * y;
}
Point project(const Entity& e, Dimension mode, int corner) {
    std::array<double, 3> p{};
    const int axis = int(e.taper.face) / 2;
    const bool end = ((corner >> axis) & 1) == (int(e.taper.face) & 1);
    for (int k = 0; k < 3; ++k) {
        p[k] = (corner & (1 << k) ? .5 : -.5) * e.size[k];
        if (end && k != axis)
            p[k] *= e.taper.scale;
    }
    auto& [x, y, z] = p;
    rotate(x, y, e.rotation.z);
    rotate(y, z, e.rotation.x);
    rotate(z, x, e.rotation.y);
    x += e.position.x;
    y += e.position.y;
    z += e.position.z;
    if (mode == Dimension::Layered)
        return {cx + 32 * (x - y) / std::sqrt(2.), cy - 32 * (x + y - 2 * z) / std::sqrt(6.)};
    const double pixels = mode == Dimension::Flat ? 32 : cy / (4.2 + z);
    return {cx + pixels * x, cy - pixels * y};
}
struct Hull {
    struct Edge {
        double a, b, c;
    };
    std::vector<Edge> edges;
    Hull(const Entity& e, Dimension mode) {
        std::array<Point, 8> p;
        for (int i = 0; i < 8; ++i)
            p[i] = project(e, mode, i);
        std::sort(p.begin(), p.end(), [](Point x, Point y) { return x.x == y.x ? x.y < y.y : x.x < y.x; });
        for (int half = 0; half < 2; ++half) {
            std::vector<Point> chain;
            for (auto q : p) {
                while (chain.size() >= 2) {
                    const auto a = chain[chain.size() - 2], b = chain.back();
                    if ((b.x - a.x) * (q.y - a.y) - (b.y - a.y) * (q.x - a.x) > 1e-8)
                        break;
                    chain.pop_back();
                }
                chain.push_back(q);
            }
            for (size_t i = 1; i < chain.size(); ++i) {
                const auto a = chain[i - 1], b = chain[i];
                const double length = std::hypot(b.x - a.x, b.y - a.y);
                const double nx = (a.y - b.y) / length, ny = (b.x - a.x) / length;
                edges.push_back({nx, ny, -nx * a.x - ny * a.y});
            }
            std::reverse(p.begin(), p.end());
        }
    }
    double margin(double x, double y) const {
        double dist = 1e9;
        for (auto edge : edges)
            dist = std::min(dist, edge.a * x + edge.b * y + edge.c);
        return dist;
    }
};

void silhouettes(Device& d, Dimension mode) {
    auto s = calibration(mode, mode == Dimension::Layered ? CameraView::Isometric : CameraView::Free);
    auto& e = s.entities.emplace_back(box(0x7fffffff, {.25f, -.15f, .1f}, {3.25f, 2.75f, 2}));
    if (mode == Dimension::Flat)
        e.rotation.z = 17;
    if (mode == Dimension::Space)
        e.rotation = {21, -37, 28};
    const Hull full(e, mode);
    // In a front orthographic view a Z taper projects to a full rectangle.
    const int count = mode == Dimension::Flat ? 4 : 6;
    constexpr float scales[]{.05f, .25f, .625f};
    for (int i = 0; i < count; ++i) {
        e.taper = {faces[i], scales[i % 3]};
        const Hull shape(e, mode);
        d.draw(s);
        const auto image = d.read();
        int inside = 0, cut = 0, ties = 0, wrong = 0;
        int ix = 0, iy = 0, bx = 0, by = 0;
        double inner = 0, outer = 0;
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const auto distance = shape.margin(x + .5, y + .5);
                // Omit only the 1/8-pixel band around a mathematical edge.
                // Elsewhere require exact coverage, including the background.
                if (std::abs(distance) <= .125) {
                    ++ties;
                    continue;
                }
                ++samples;
                if (!matches(image, x, y, distance > 0 ? white : Vec3{}))
                    ++wrong;
                if (distance > 0) {
                    ++inside;
                    if (distance > inner) {
                        inner = distance;
                        ix = x;
                        iy = y;
                    }
                } else {
                    const auto removed = std::min(-distance, full.margin(x + .5, y + .5));
                    cut += removed > .125;
                    if (removed > outer) {
                        outer = removed;
                        bx = x;
                        by = y;
                    }
                }
            }
        }
        std::cout << "  Face " << i << " scale " << e.taper.scale << " inside " << inside << " removed "
                  << cut << " edge ties " << ties << " errors " << wrong << '\n';
        check(inside > 3000 && cut > 1500 && ties < 128 && outer > 7, "Degenerate mask reference");
        check(!wrong, "Projected coverage differs from the analytic hull");
        d.pick(s, ix, iy, e.id);
        d.pick(s, bx, by, 0);
        d.pick(s, 3, 3, 0);
    }
}

void overlap(Device& d) {
    auto s = calibration(Dimension::Space, CameraView::TopDown);
    // Across X in [-2,2], the taper's top falls from Y=1 to Y=.25.
    // A flat top at Y=.625 must win exactly on the positive-X side.
    s.entities.push_back(box(257, {}, {4, 2, 2}, {BoxFace::PositiveX, .25f}, red));
    s.entities.push_back(box(513, {0, .5f, 0}, {4, .25f, 2}, {}, green));
    Image first;
    for (int i = 0; i < 2; ++i) {
        d.draw(s);
        auto image = d.read();
        for (int dx : {-32, -2, 1, 31})
            probe(d, s, image, cx + dx, cy, dx < 0 ? 257 : 513, dx < 0 ? red : green);
        if (i == 0)
            first = image;
        else
            check(first == image, "Submission order changed opaque depth");
        std::reverse(s.entities.begin(), s.entities.end());
    }

    // Flat uses the later entity even though it is farther from the eye.
    s = calibration(Dimension::Flat);
    s.entities.push_back(box(83, {0, 0, -2}, {3, 3, 1}, {}, green));
    s.entities.push_back(box(89, {0, 0, 2}, {3, 3, 1}, {BoxFace::PositiveY, .25f}, red));
    d.draw(s);
    auto image = d.read();
    probe(d, s, image, cx, cy, 89, red);
    probe(d, s, image, cx + 32, cy - 32, 83, green);
    probe(d, s, image, cx + 32, cy + 32, 89, red);
    std::reverse(s.entities.begin(), s.entities.end());
    d.draw(s);
    probe(d, s, d.read(), cx, cy, 83, green);
}

void preview(Device& d) {
    auto s = calibration(Dimension::Flat);
    constexpr uint32_t left = 0x70000001, right = 0x70000101;
    s.entities.push_back(box(left, {-2, 0, 0}, {3, 3, 1}, {}, red));
    s.entities.push_back(box(right, {2, 0, 0}, {3, 3, 1}, {}, green));
    const auto stored = serializeScene(s);
    const std::unordered_set<uint32_t> group{left, right};
    const BoxTaper up{BoxFace::PositiveY, .25f}, down{BoxFace::NegativeY, .25f};
    d.draw(s);
    const auto plain = d.read();
    d.draw(s, left, &group);
    const auto selected = d.read();
    for (const auto& edit : {up, down, up}) {
        const auto stats = d.draw(s, left, &group, &edit);
        const auto image = d.read();
        const int shift = edit == up ? -32 : 32;
        check(stats.draws == 2 && stats.instances == 2, "Preview did not split selected geometry");
        probe(d, s, image, cx - 32, cy + shift, 0, {});
        probe(d, s, image, cx - 32, cy - shift, left, red);
        probe(d, s, image, cx + 96, cy + shift, right, green);
        check(serializeScene(s) == stored, "An unsaved preview changed the scene");
    }
    // A null group uses raw entity IDs instead of temporary group indices.
    d.draw(s, right, nullptr, &up);
    const auto other = d.read();
    probe(d, s, other, cx - 32, cy - 32, left, red);
    probe(d, s, other, cx + 96, cy - 32, 0, {});
    d.draw(s, left, &group);
    check(d.read() == selected, "Preview leaked into the next selection frame");
    d.draw(s);
    check(d.read() == plain && serializeScene(s) == stored, "Preview persisted after deselection");
    d.draw(s, 0, nullptr, &up);
    check(d.read() == plain, "A preview without a primary selection affected the scene");

    // Drag a stored taper back to a full face. It must join the existing
    // ordinary box batch immediately, then separate again on cancellation.
    s.entities[0].taper = up;
    const BoxTaper reset{BoxFace::NegativeX, 1};
    const auto stats = d.draw(s, left, &group, &reset);
    check(stats.draws == 1 && d.read() == selected, "A full-size preview did not rejoin the box batch");
    check(s.entities[0].taper == up, "Reset preview overwrote the stored taper");
    d.draw(s, left, &group);
    probe(d, s, d.read(), cx - 32, cy - 32, 0, {});
}

uint64_t batches(Device& d) {
    d.renderer.clearAssets();
    auto s = calibration(Dimension::Space, CameraView::TopDown);
    s.entities.push_back(box(1, {}, {1, 1, 1}));
    const auto one = d.draw(s);
    check(one.assetLoads == 1 && one.assetBytes && one.triangles == 12, "Cannot measure one box");
    d.renderer.clearAssets();
    s.entities.clear();
    using F = BoxFace;
    const float adjacent = std::nextafter(.5f, 1.f);
    const BoxTaper shapes[]{{},
                            {F::PositiveX, .25f},
                            {F::NegativeX, 1},
                            {F::NegativeX, .25f},
                            {F::PositiveY, 1},
                            {F::PositiveX, .5f},
                            {F::NegativeY, 1},
                            {F::PositiveX, adjacent},
                            {F::PositiveX, 1},
                            {F::PositiveX, .25f},
                            {F::NegativeZ, 1},
                            {F::NegativeX, .25f},
                            {F::PositiveZ, 1},
                            {F::PositiveX, .5f},
                            {F::PositiveX, adjacent}};
    for (int i = 0; i < 15; ++i) {
        auto e = box(0x30000001u + i * 256u, {(i % 5 - 2) * 2.f, 0, (1 - i / 5) * 2.f}, {1.5f, .875f, 1.5f},
                     shapes[i], i % 2 ? red : green);
        e.segments = 6 + i; // Irrelevant on boxes.
        s.entities.push_back(e);
    }
    // A different, fully culled taper should never be uploaded.
    s.entities.push_back(box(79, {90, 0, 0}, {2, 2, 2}, {F::NegativeZ, .333f}));
    Image initial;
    for (int pass = 0; pass < 3; ++pass) {
        if (pass == 2)
            d.renderer.clearAssets();
        const auto stats = d.draw(s);
        const auto image = d.read();
        std::cout << "  Pass " << pass << " draws " << stats.draws << " loads " << stats.assetLoads
                  << " resident bytes " << stats.assetBytes << '\n';
        check(stats.draws == 5 && stats.instances == 15 && stats.triangles == 180 && stats.culled == 1 &&
                  stats.visible == 15 && stats.uploadBytes == 15 * 96,
              "Distinct face or scale lost, or identical geometry split");
        check(stats.assetLoads == (pass == 1 ? 0u : 5u) && stats.assetBytes == 5 * one.assetBytes,
              "Incorrect mesh reuse or geometry cache accounting");
        if (!pass) {
            initial = image;
            for (int i = 0; i < 15; ++i) {
                const auto& e = s.entities[i];
                const int x = cx + 64 * (i % 5 - 2), y = cy + 64 * (i / 5 - 1);
                probe(d, s, image, x, y, e.id, e.color);
                // At this section a quarter taper is narrower than 11 pixels
                // and a half taper is wider. Check both ends for reversed X.
                const int dx = e.taper.face == F::NegativeX ? -17 : 16;
                const bool cut = e.taper.scale == .25f;
                probe(d, s, image, x + dx, y + 11, cut ? 0u : e.id, cut ? Vec3{} : e.color);
            }
            std::reverse(s.entities.begin(), s.entities.end());
        } else
            check(image == initial, "Batch reordering or cache rebuild changed the image");
    }
    return one.assetBytes;
}

void editing(Device& d, uint64_t bytes) {
    d.renderer.clearAssets();
    auto s = calibration(Dimension::Flat);
    auto& e = s.entities.emplace_back(box(12, {}, {3, 3, 1}));
    auto edit = [&](int step) {
        e.taper = {BoxFace::PositiveY, .25f + step / 256.f};
        return d.draw(s, 0, nullptr, nullptr, 64, 64);
    };
    // One distinct profile per frame. Age 120 remains resident, 121 expires.
    for (int i = 0; i <= 121; ++i) {
        const auto stats = edit(i);
        check(stats.assetLoads == 1 && stats.assetBytes == bytes * std::min(i + 1, 121),
              "Unexpected cache growth or premature eviction during continuous edits");
    }
    check(edit(2).assetLoads == 0, "A recently edited profile was not reusable");
    check(edit(0).assetLoads == 1, "Expired profile was retained");
    check(edit(0).assetLoads == 0, "Unchanged profile was reuploaded");
    std::cout << "  122 distinct edits. Peak resident bytes " << 121 * bytes << '\n';
}

void normals(Device& d) {
    auto s = calibration(Dimension::Space, CameraView::TopDown);
    s.environment.ambient = 0;
    s.environment.intensity = 3;
    auto& e = s.entities.emplace_back(box(73, {}, {2, 4, 2}));
    // Height on the top face falls from 2 to .5 in two horizontal units.
    // The slope magnitude is 3/4, so the horizontal normal component is 3/5.
    // Clean uses linear diffuse gain .30 times the sun intensity.
    const int bright = int(std::lround(255 * (1.055 * std::pow(.30 * 3 * .6, 1 / 2.4) - .055)));
    for (int face : {0, 1, 4, 5}) {
        e.taper = {faces[face], .25f};
        for (int sign : {-1, 1}) {
            s.environment.sun = {};
            s.environment.sun[face / 2] = float(sign);
            const int expected = (face % 2 ? 1 : -1) == sign ? bright : 0;
            d.draw(s);
            const auto image = d.read();
            int error = 0;
            for (int x = cx - 3; x <= cx + 3; ++x)
                for (int y = cy - 3; y <= cy + 3; ++y)
                    for (int k = 0; k < 3; ++k)
                        error = std::max(error, std::abs(channel(image, x, y, k) - expected));
            d.pick(s, cx, cy, e.id);
            check(error <= 3, "Side normal does not match the nonuniform world-space slope");
        }
    }
    std::cout << "  Expected bright and dark RGB codes " << bright << " and 0\n";
}

void shadows(Device& d) {
    auto s = calibration(Dimension::Space, CameraView::TopDown);
    s.environment.intensity = 2;
    s.environment.ambient = .05f;
    s.environment.sun = {1, 1, 0};
    s.entities.push_back(box(31, {0, -.05f, 0}, {10, .1f, 7}));
    s.entities[0].castShadow = false;
    s.entities.push_back(box(32, {1.5f, 3, 0}, {2, .5f, 3}, {BoxFace::PositiveZ, .2f}, red));
    d.draw(s);
    const auto clear = d.read();
    s.environment.shadows = true;
    const BoxTaper flipped{BoxFace::NegativeZ, .2f};
    // The plane Y=0 receives X'=X-Y and Z'=Z. Shadow centre is X=-1.5.
    // At Z=+/-1 its half widths are 5/12 and 13/12, so +/-3/4 gives
    // an unambiguous classification even with the filtered shadow edge.
    for (int pass = 0; pass < 3; ++pass) {
        const bool editing = pass == 1;
        const auto stats = d.draw(s, 32, nullptr, editing ? &flipped : nullptr);
        const auto image = d.read();
        check(stats.shadowDraws == 1 && stats.shadowInstances == 1 && stats.uploadBytes == 3 * 96,
              "Unexpected shadow instance submission");
        int contrast = 255, outside = 0;
        for (int side : {-1, 1}) {
            const int x = cx - 48 + side * 24;
            const int wide = cy + (editing ? -32 : 32), narrow = 2 * cy - wide;
            for (int dy = -2; dy <= 2; ++dy)
                for (int dx = -2; dx <= 2; ++dx) {
                    auto drop = [&](int y) {
                        return channel(clear, x + dx, y + dy, 1) - channel(image, x + dx, y + dy, 1);
                    };
                    contrast = std::min(contrast, drop(wide));
                    outside = std::max(outside, std::abs(drop(narrow)));
                }
            d.pick(s, x, wide, 31);
            d.pick(s, x, narrow, 31);
        }
        std::cout << "  Shadow pass " << pass << " minimum drop " << contrast << " exposed error " << outside
                  << '\n';
        check(contrast >= 60 && outside <= 3, "Shadow silhouette or preview did not follow the taper");
    }
}
template <class Run> void group(Device& d, const char* name, Run run) {
    std::cout << name << '\n';
    try {
        d.renderer.clearAssets();
        run();
    } catch (const std::exception& error) {
        ++failures;
        std::cout << "  FAILED " << error.what() << '\n';
    }
}
} // namespace

int main(int argc, char** argv) {
    const std::string_view option = argc > 1 ? argv[1] : "";
    if (argc > 2 || (argc == 2 && option != "--amd" && option != "--hardware" && option != "--warp")) {
        std::cerr << "Usage: test-qa-taper-render [--amd|--hardware|--warp]\n";
        return 2;
    }
    try {
        Device d(option);
        group(d, "Flat silhouettes", [&] { silhouettes(d, Dimension::Flat); });
        group(d, "Layered isometric silhouettes", [&] { silhouettes(d, Dimension::Layered); });
        group(d, "Rotated perspective silhouettes", [&] { silhouettes(d, Dimension::Space); });
        group(d, "Depth and painter order", [&] { overlap(d); });
        group(d, "Unsaved primary selection", [&] { preview(d); });
        group(d, "Mesh sharing and edit lifetime", [&] { editing(d, batches(d)); });
        group(d, "Sloped surface normals", [&] { normals(d); });
        group(d, "Projected shadows and preview", [&] { shadows(d); });
        std::cout << "Taper render QA ran " << checks << " checks in " << draws << " frames with " << picks
                  << " ID probes and " << samples << " coverage samples. Failed groups " << failures << '\n';
        return failures ? 1 : 0;
    } catch (const std::exception& error) {
        std::cerr << "Taper render QA unavailable. " << error.what() << '\n';
        return 1;
    }
}
