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

using namespace meridian;
namespace {
using Microsoft::WRL::ComPtr;
using Triple = std::array<double, 3>;
constexpr int w = 384, h = 256;
constexpr Vec3 aim{2, -1, 3};
constexpr double a = .70710678118654752, b = .40824829046386302, c = .57735026918962576;

// Independent orthonormal bases. No camera, matrix, or projection helper from the engine.
struct View {
    const char* name;
    Dimension dimension;
    CameraView mode;
    Triple right, up, forward;
    Vec3 pitchYawRoll;
    Vec3 point(double x, double y, double z) const {
        Vec3 p = aim;
        for (int k = 0; k < 3; ++k)
            p[k] += float(x * right[k] + y * up[k] + z * forward[k]);
        return p;
    }
    Vec3 toSun(double slope = 0) const {
        Vec3 p;
        for (int k = 0; k < 3; ++k)
            p[k] = float(slope * right[k] - forward[k]);
        return p;
    }
};
constexpr View iso{"Space isometric", Dimension::Space, CameraView::Isometric, {a, 0, a},
                   {-b, 2 * b, b},    {-c, -c, c},      {35.26438968f, -45, 0}};
constexpr View top{"Space top-down", Dimension::Space, CameraView::TopDown, {1, 0, 0},
                   {0, 0, 1},        {0, -1, 0},       {90, 0, 0}};
constexpr View diamond{"Layered isometric", Dimension::Layered, CameraView::Isometric,   {a, -a, 0},
                       {b, b, -2 * b},      {c, c, c},          {-35.26438968f, 45, -60}};
constexpr View front{
    "Free perspective", Dimension::Space, CameraView::Free, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {}};

int checks = 0, failed = 0, draws = 0, picks = 0;
void check(bool ok, const char* name) {
    ++checks;
    if (!ok)
        throw std::runtime_error(name);
}
template <class F> void group(const View& view, const char* name, F run) {
    std::cout << view.name << " / " << name << '\n';
    try {
        run();
    } catch (const std::exception& e) {
        ++failed;
        std::cout << "  FAILED " << e.what() << '\n';
    }
}
struct Frame {
    int width, height;
    std::vector<uint8_t> pixels;
    int at(int x, int y, int k) const { return pixels.at((y * width + x) * 4 + k); }
    int mask(int x, int y) const {
        return (at(x, y, 0) > 200) | ((at(x, y, 1) > 200) << 1) | ((at(x, y, 2) > 200) << 2);
    }
};
struct Device {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> dc;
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
        auto create = [&](D3D_DRIVER_TYPE driver) {
            return D3D11CreateDevice(chosen.Get(), driver, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                     device.ReleaseAndGetAddressOf(), nullptr, dc.ReleaseAndGetAddressOf());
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
        if (FAILED(device.As(&dxgi)) || FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&desc)))
            throw std::runtime_error("Unable to identify D3D11 adapter");
        std::cout << "Camera QA on " << (warp ? "WARP" : "hardware") << " vendor 0x" << std::hex
                  << desc.VendorId << " device 0x" << desc.DeviceId << std::dec << '\n';
        if (option == "--amd" && desc.VendorId != 0x1002)
            throw std::runtime_error("Unexpected AMD device substitution");
        renderer.init(device.Get(), dc.Get());
    }
    Frame draw(const Scene& s, int width = w, int height = h) {
        validate(s);
        renderer.draw(s, width, height, false);
        ++draws;
        if (!renderer.warning().empty())
            throw std::runtime_error(renderer.warning());
        return {width, height, renderer.pixels()};
    }
    void pick(const Scene& s, int x, int y, uint32_t expected) {
        const auto actual = renderer.pick(s, (x + .5f) / w, (y + .5f) / h);
        ++picks;
        if (actual != expected)
            std::cout << "  Pixel " << x << ' ' << y << " expected ID " << expected << " got " << actual
                      << '\n';
        check(actual == expected, "Incorrect object ID");
    }
};
Scene scene(const View& view, float distance = 4) {
    Scene s;
    s.style = Style::Clean;
    s.dimension = view.dimension;
    s.camera.view = view.mode;
    s.camera.position = {aim.x, aim.y, aim.z - distance};
    s.camera.target = aim;
    s.camera.fov = 90;
    s.camera.span = 8;
    s.environment.background = {};
    s.environment.ambient = s.environment.intensity = 0;
    s.environment.shadows = false;
    s.environment.sunColor = {1, 1, 1};
    s.environment.sun = view.toSun();
    SurfaceMaterial card;
    card.id = 8;
    card.unlit = true;
    s.materials.push_back(card);
    return s;
}
Entity panel(const View& view, uint32_t id = 31) {
    Entity e;
    e.id = id;
    e.position = aim;
    e.shape = Shape::Plane;
    e.rotation = view.pitchYawRoll;
    e.color = {1, 1, 1};
    e.size = {24, 24, .01f};
    e.roughness = e.metallic = 1;
    e.castShadow = false;
    return e;
}

void axes(Device& t, const View& v) {
    auto s = scene(v, 12);
    constexpr double leg = 2.5;
    constexpr int scale = h / 8;
    const int markerCount = v.dimension == Dimension::Layered ? 5 : 4;
    for (int i = 0; i < markerCount; ++i) {
        if (v.mode == CameraView::TopDown && i == 1)
            continue; // +Y falls exactly on the origin. The depth test below checks this ray.
        Entity e;
        e.id = uint32_t(90001 + i);
        e.material = 8;
        e.position = aim;
        e.size = {.5f, .5f, .5f};
        e.color = {1, 1, 1};
        if (i < 3) {
            e.color = {};
            e.color[i] = 1;
            e.position[i] += float(leg);
        } else if (i == 4) {
            // A foreground marker on the same XY anchor must rise on screen.
            e.color = {1, 1, 0};
            e.position.z -= float(leg);
        }
        s.entities.push_back(e);
    }
    auto f = t.draw(s);
    double shortest = 1e9, longest = 0;
    for (const auto& e : s.entities) {
        constexpr int masks[]{1, 2, 4, 7, 3};
        const int i = int(e.id) - 90001, code = masks[i];
        const double u = w * .5 + (i < 3 ? scale * leg * v.right[i] : 0);
        double y = h * .5 - (i < 3 ? scale * leg * v.up[i] : 0);
        if (i == 4)
            y -= scale * leg * std::sqrt(2. / 3);
        int n = 0;
        double sx = 0, sy = 0;
        for (int row = 0; row < h; ++row)
            for (int col = 0; col < w; ++col)
                if (f.mask(col, row) == code) {
                    ++n;
                    sx += col + .5;
                    sy += row + .5;
                }
        check(n > 100, "Missing axis cube");
        sx /= n;
        sy /= n;
        std::cout << "  Marker " << i << " expected " << u << ' ' << y << " measured " << sx << ' ' << sy
                  << '\n';
        check(std::hypot(sx - u, sy - y) <= .75, "Axis cube displaced by more than 0.75 px");
        t.pick(s, int(u), int(y), e.id);
        if (i < 3) {
            const double r = std::hypot(sx - w * .5, sy - h * .5);
            shortest = std::min(shortest, r);
            longest = std::max(longest, r);
        }
    }
    const double expected = scale * leg * (v.mode == CameraView::TopDown ? 1. : std::sqrt(2. / 3));
    std::cout << "  Axis radius " << shortest << " to " << longest << ", expected " << expected << '\n';
    check(longest - shortest <= 1 && std::abs(shortest - expected) <= .75 &&
              std::abs(longest - expected) <= .75,
          "Unequal foreshortening");
    t.pick(s, 3, 3, 0);
}

// A two by one card offset to the right and down. All four edges land at integer pixel boundaries.
void rectangle(Device& t, const Scene& s, int pixelsPerUnit) {
    auto f = t.draw(s);
    int errors = 0, lit = 0;
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) {
            const bool inside =
                i >= w / 2 && i < w / 2 + 2 * pixelsPerUnit && j >= h / 2 && j < h / 2 + pixelsPerUnit;
            lit += f.mask(i, j) == 7;
            errors += f.mask(i, j) != (inside ? 7 : 0);
        }
    std::cout << "  Scale " << pixelsPerUnit << " px/unit, white pixels " << lit << ", mismatches " << errors
              << '\n';
    check(errors == 0, "Unexpected projected rectangle");
    t.pick(s, w / 2, h / 2, s.entities.front().id);
    t.pick(s, w / 2 + 2 * pixelsPerUnit - 1, h / 2 + pixelsPerUnit - 1, s.entities.front().id);
    t.pick(s, w / 2 + 2 * pixelsPerUnit, h / 2, 0);
}
void scaleAndFallback(Device& t, const View& v) {
    auto s = scene(v);
    auto e = panel(v);
    e.material = 8;
    e.size = {2, 1, .01f};
    e.position = v.point(1, -.5, 0);
    s.entities.push_back(e);
    rectangle(t, s, 32);
    s.entities[0].position = v.point(1, -.5, 12);
    if (v.mode == CameraView::Free) {
        rectangle(t, s, 8); // vertical FOV 90 at z=16
        s.dimension = Dimension::Layered;
        s.camera.view = CameraView::TopDown;
        rectangle(t, s, 8);
        s.dimension = Dimension::Flat;
        for (auto mode : {CameraView::Free, CameraView::Isometric, CameraView::TopDown}) {
            s.camera.view = mode;
            rectangle(t, s, 32);
        }
    } else {
        rectangle(t, s, 32);
        s.camera.fov = 13;
        s.camera.position = {aim.x + 20, aim.y, aim.z};
        rectangle(t, s, 32);
        s.camera.span = 16;
        rectangle(t, s, 16);
    }
}
void overlap(Device& t, const View& v) {
    auto s = scene(v, 7);
    auto nearCard = panel(v, 2147483647), farCard = panel(v, 41);
    nearCard.position = v.point(0, 0, -2);
    farCard.position = v.point(0, 0, 5);
    nearCard.size = {1, 1, .01f};
    farCard.size = {3, 3, .01f};
    nearCard.material = farCard.material = 8;
    nearCard.color = {1, 0, 0};
    farCard.color = {0, 0, 1};
    s.entities = {nearCard, farCard};
    for (int order = 0; order < 2; ++order) {
        auto f = t.draw(s);
        check(f.mask(w / 2, h / 2) == 1 && f.mask(w / 2 + 32, h / 2) == 4,
              "Incorrect foreground or exposed rim");
        t.pick(s, w / 2, h / 2, nearCard.id);
        t.pick(s, w / 2 + 32, h / 2, farCard.id);
        t.pick(s, w / 2 + 52, h / 2, 0);
        std::reverse(s.entities.begin(), s.entities.end());
    }
}

void clipping(Device& t, const View& v) {
    // Distinct columns put all the probes in one frame. Test submitted coverage as well as IDs.
    auto s = scene(v);
    constexpr double depths[]{-1., .01, .05, 3999.8, 4000.2, 4.};
    constexpr bool visible[]{false, false, true, true, false, true};
    for (int i = 0; i < 6; ++i) {
        auto e = panel(v, 100 + i);
        e.position = v.point(-5 + 2 * i, 0, depths[i] - 4);
        e.size = {.5f, .5f, .01f};
        e.material = 8;
        s.entities.push_back(e);
    }
    const auto f = t.draw(s);
    for (int i = 0; i < 6; ++i) {
        const int x = w / 2 + 32 * (-5 + 2 * i);
        t.pick(s, x, h / 2, visible[i] ? 100 + i : 0);
        check(f.mask(x, h / 2) == (visible[i] ? 7 : 0), "Near or far plane coverage");
    }
}

int code(double linear, Style style) {
    if (style == Style::Realistic)
        linear = linear * (2.51 * linear + .03) / (linear * (2.43 * linear + .59) + .14);
    linear = std::clamp(linear, 0., 1.);
    return int(
        std::lround(255 * (linear <= .0031308 ? linear * 12.92 : 1.055 * std::pow(linear, 1. / 2.4) - .055)));
}

template <class F> void match(const Frame& f, Style style, F irradiance) {
    int peak = 0, px = 0, py = 0, channel = 0, expected = 0, actual = 0;
    for (int j = 0; j < f.height; ++j)
        for (int i = 0; i < f.width; ++i) {
            const Triple rgb = irradiance(i, j);
            for (int k = 0; k < 3; ++k) {
                const int target = code(rgb[k], style), seen = f.at(i, j, k);
                if (std::abs(target - seen) > peak) {
                    peak = std::abs(target - seen);
                    px = i;
                    py = j;
                    channel = k;
                    expected = target;
                    actual = seen;
                }
            }
        }
    std::cout << "  " << f.width << 'x' << f.height << " RGB peak error " << peak;
    if (peak)
        std::cout << " at " << px << ' ' << py << " channel " << channel << " expected " << expected
                  << " got " << actual;
    std::cout << '\n';
    check(peak <= 3, "RGB error exceeds three display codes");
}
void fog(Device& t, const View& v) {
    auto s = scene(v);
    s.entities.push_back(panel(v));
    s.entities[0].material = 8;
    s.environment.fog = .17f;
    s.environment.fogColor = {};
    for (int depth : {4, 7}) {
        s.entities[0].position = v.point(0, 0, depth - 4);
        auto f = t.draw(s);
        match(f, s.style, [&](int i, int j) {
            double distance = depth;
            if (v.mode == CameraView::Free) {
                const double rx = (2 * i + 1 - w) / double(h), ry = (h - 2 * j - 1) / double(h);
                distance *= std::sqrt(1 + rx * rx + ry * ry);
            }
            const double m = std::exp(-.17 * distance);
            return Triple{m, m, m};
        });
    }
}
void reflections(Device& t, const View& v) {
    auto s = scene(v);
    s.style = Style::Realistic;
    s.entities.push_back(panel(v));
    s.environment.intensity = 2;
    // Unit-roughness white metal with N=L=V has D=1/pi, G=1/4 and F=1.
    constexpr double direct = 2 / (4 * std::numbers::pi);
    match(t.draw(s), s.style, [=](int, int) { return Triple{direct, direct, direct}; });
    s.environment.intensity = 0;
    s.environment.ambient = 1;
    // Independently evaluated at R = -forward. These are linear values, before ACES.
    Triple reflected{.6811057817, .7301823351, .8346445037};
    if (v.mode == CameraView::TopDown)
        reflected = {.3360534133, .3976249602, .5214153218};
    else if (v.dimension == Dimension::Layered)
        reflected = {.0947066662, .0878362380, .1057554194};
    for (float distance : {4.f, 30.f}) {
        s.camera.position = {aim.x - distance, aim.y, aim.z};
        match(t.draw(s), s.style, [&](int, int) { return reflected; });
    }
}
void lamp(Device& t, const View& v) {
    // Off-axis light centered on the last tile junction. The reference has no tile grid.
    constexpr int width = 267, height = 169;
    constexpr double x0 = (256. - width * .5) * 8 / height, y0 = (height * .5 - 160.) * 8 / height;
    constexpr double z = .7, power = 1.3, radius = 1.6;
    auto s = scene(v);
    s.entities.push_back(panel(v));
    Entity light;
    light.id = 72;
    light.position = v.point(x0, y0, -z);
    light.light.kind = LightKind::Point;
    light.light.range = float(radius);
    light.light.color = {1, 1, 1};
    light.light.intensity = float(power);
    light.light.shadows = false;
    s.entities.push_back(light);
    for (float distance : {4.f, 25.f}) {
        s.camera.position = {aim.x, aim.y, aim.z - distance};
        auto f = t.draw(s, width, height);
        const auto stats = t.renderer.stats();
        int edge = 0;
        match(f, s.style, [&](int i, int j) {
            const double dx = (i + .5 - 256) * 8 / height, dy = (j + .5 - 160) * 8 / height;
            const double d = std::sqrt(dx * dx + dy * dy + z * z);
            const double falloff = std::max(0., 1 - std::pow(d / radius, 4));
            const double value = .30 * (z / d) * power * falloff * falloff / (d * d);
            if ((i >= 256 || j >= 160) && value > .025)
                ++edge;
            return Triple{value, value, value};
        });
        std::cout << "  Lit partial tile pixels " << edge << ", tile references " << stats.lightTileReferences
                  << '\n';
        check(edge > 100 && stats.localLights == 1 && stats.lightTileReferences > 0 &&
                  stats.lightTileReferences < 17 * 11,
              "Light missing or promoted to full-screen");
    }
}
void shadow(Device& t, const View& v) {
    auto s = scene(v);
    s.environment.intensity = 2;
    s.environment.ambient = .05f;
    s.environment.sun = v.toSun(1);
    s.entities.push_back(panel(v));
    auto blocker = panel(v, 32);
    blocker.shape = Shape::Box;
    blocker.castShadow = true;
    blocker.position = v.point(0, 0, -1);
    blocker.size = {.6f, .6f, .04f};
    s.entities.push_back(blocker);
    auto clear = t.draw(s);
    const int bright = code(.05 + .6 * std::sqrt(.5), s.style);
    s.environment.shadows = true;
    // One world unit above the panel and a 45 degree sun. The shadow moves one unit left.
    for (float distance : {4.f, 24.f}) {
        s.camera.position = {aim.x, aim.y, aim.z - distance};
        s.camera.fov = distance == 4 ? 16.f : 126.f;
        auto f = t.draw(s);
        const auto stats = t.renderer.stats();
        int contrast = 255, outside = 0;
        for (int dy = -3; dy <= 3; ++dy)
            for (int dx = -3; dx <= 3; ++dx) {
                const int x = w / 2 + dx, y = h / 2 + dy;
                contrast = std::min(contrast, clear.at(x - 32, y, 1) - f.at(x - 32, y, 1));
                outside = std::max(outside, std::abs(f.at(x + 32, y, 1) - bright));
            }
        std::cout << "  Minimum shadow contrast " << contrast << ", exposed panel error " << outside << '\n';
        check(stats.shadowDraws > 0 && contrast >= 60 && outside <= 3, "Shadow misplaced or unstable");
        t.pick(s, w / 2 - 32, h / 2, 31);
        t.pick(s, w / 2, h / 2, 32);
    }
}
} // namespace

int main(int argc, char** argv) {
    const std::string_view option = argc > 1 ? argv[1] : "";
    if (argc > 2 || (argc == 2 && option != "--amd" && option != "--hardware" && option != "--warp")) {
        std::cerr << "Usage: test-qa-camera-render [--amd|--hardware|--warp]\n";
        return 2;
    }
    try {
        Device t(option);
        for (const auto& view : {iso, top, diamond}) {
            group(view, "world axes and IDs", [&] { axes(t, view); });
            group(view, "scale and span", [&] { scaleAndFallback(t, view); });
            group(view, "depth and IDs", [&] { overlap(t, view); });
            group(view, "near and far planes", [&] { clipping(t, view); });
            group(view, "fog", [&] { fog(t, view); });
            group(view, "direct and analytic sky", [&] { reflections(t, view); });
            group(view, "edge light", [&] { lamp(t, view); });
            group(view, "cast shadow", [&] { shadow(t, view); });
        }
        group(front, "legacy projections", [&] { scaleAndFallback(t, front); });
        group(front, "radial fog", [&] { fog(t, front); });
        std::cout << "Camera render QA ran " << checks << " checks in " << draws << " draws with " << picks
                  << " ID probes. Failed groups " << failed << '\n';
        return failed ? 1 : 0;
    } catch (const std::exception& e) {
        std::cerr << "Camera render QA unavailable. " << e.what() << '\n';
        return 1;
    }
}
