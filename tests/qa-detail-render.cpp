#include "engine/renderer.hpp"
#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>
#include <initializer_list>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

using namespace meridian;
namespace {
using Microsoft::WRL::ComPtr;
using Image = std::vector<uint8_t>;
constexpr int width = 320, height = 224;
constexpr int cx = width / 2, cy = height / 2;
constexpr Vec3 white{1, 1, 1};
int checks = 0, failures = 0, draws = 0, picks = 0, matches = 0;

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
        std::cout << "Curve detail QA on " << (warp ? "WARP" : "hardware") << " vendor 0x" << std::hex
                  << desc.VendorId << " device 0x" << desc.DeviceId << std::dec << '\n';
        check(option != "--amd" || desc.VendorId == 0x1002, "Unexpected adapter substitution");
        renderer.init(gpu.Get(), context.Get());
    }

    RenderStats draw(const Scene& s, uint32_t id = 0) {
        validate(s);
        // Force primary selection through the renderer's temporary group-ID mapping.
        const std::unordered_set<uint32_t> group{id};
        renderer.draw(s, width, height, false, id, id ? &group : nullptr);
        ++draws;
        if (!renderer.warning().empty())
            throw std::runtime_error(renderer.warning());
        check(renderer.view() != nullptr, "Missing output target");
        return renderer.stats();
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

Scene calibration() {
    Scene s;
    s.dimension = Dimension::Space;
    s.style = Style::Clean;
    s.camera = {{0, 0, -8}, {}, 90, 7, CameraView::TopDown};
    s.environment.background = {};
    s.environment.ambient = 1;
    s.environment.intensity = 0;
    s.environment.sunColor = white;
    s.environment.shadows = false;
    return s;
}
Entity curve(uint32_t id, Shape shape, Vec3 p = {}, float diameter = 2) {
    Entity e;
    e.id = id;
    e.shape = shape;
    e.position = p;
    e.size = {diameter, diameter, diameter};
    e.color = white;
    e.segments = 7; // Deliberately outside every automatic bucket.
    e.detailPixels = 1;
    return e;
}
enum class Limit { None, Clipped, Saturated };
void detail(const RenderStats& stats, uint32_t count = 0, int low = 0, int high = 0, uint32_t id = 0,
            int chosen = 0, Limit limit = Limit::None) {
    const auto& c = stats.curves;
    const bool clipped = limit == Limit::Clipped, saturated = limit == Limit::Saturated;
    const bool ok = c.meshes == count && c.minSegments == low && c.maxSegments == high &&
                    c.selectedId == id && c.selectedSegments == chosen && c.clipped == uint32_t(clipped) &&
                    c.saturated == uint32_t(saturated) && c.selectedClipped == (id && clipped) &&
                    c.selectedSaturated == (id && saturated);
    if (!ok)
        std::cout << "  Frame " << draws << " got " << c.meshes << " range " << c.minSegments << '-'
                  << c.maxSegments << " selected " << c.selectedId << '/' << c.selectedSegments << " clipped "
                  << c.clipped << '/' << c.selectedClipped << " saturated " << c.saturated << '/'
                  << c.selectedSaturated << ". Expected " << count << " range " << low << '-' << high
                  << " selected " << id << '/' << chosen << " clipped " << clipped << " saturated "
                  << saturated << '\n';
    check(ok, "Curve accounting");
}
// The fixed controls never call curveDetail or inspect its results. Require both
// identical RGBA and cache reuse. The negative control keeps the manual 7.
Image fixed(Device& d, Scene s, uint32_t id, std::initializer_list<std::pair<size_t, int>> levels,
            bool contrast = false) {
    auto image = d.read();
    for (auto& e : s.entities)
        e.detailPixels = 0;
    if (contrast) {
        detail(d.draw(s, id));
        check(image != d.read(), "Seven-segment control did not distinguish the mesh");
    }
    for (auto [i, n] : levels)
        s.entities.at(i).segments = n;
    auto stats = d.draw(s, id);
    detail(stats);
    check(!stats.assetLoads, "Fixed control reloaded the same shape and level");
    check(image == d.read(), "Output differs from the fixed mesh");
    ++matches;
    return image;
}

// Independent levels for the 32 px radius. For cylinders the chord loss is
// 32*(1-cos(pi/n)). For spheres intersect each facet with the meridian bisecting
// its longitudes, then measure the minimum distance to the origin across those
// chords. Levels 16/20/24/32 lose 1.196/.774/.541/.306 px on the sphere.
void batches(Device& d) {
    auto s = calibration();
    s.entities = {curve(101, Shape::Sphere, {-3.75f, 0, 0}), curve(102, Shape::Cylinder, {-1.25f, 0, 0}),
                  curve(103, Shape::Sphere, {1.25f, 0, 0}),  curve(104, Shape::Sphere, {3.75f, 0, 0}),
                  curve(105, Shape::Sphere, {15, 0, 0}),     curve(106, Shape::Cylinder)};
    auto& edited = s.entities[2];
    edited.detailPixels = .9f;
    edited.segments = 113;
    s.entities[3].detailPixels = 0;
    s.entities[3].segments = 20;
    s.entities[5].enabled = false;
    auto stats = d.draw(s, 103);
    detail(stats, 3, 16, 20, 103, 20);
    check(stats.visible == 4 && stats.culled == 1 && stats.instances == 4 && stats.draws == 2 &&
              stats.assetLoads == 2 && stats.uploadBytes == 4 * 96,
          "Mismatched shared batches");
    // The sphere omits one degenerate triangle per pole and sector.
    check(stats.triangles == 3 * 20 * 18 + 4 * 16, "Unexpected sphere and cap triangle counts");
    for (int i = 0; i < 4; ++i)
        d.pick(s, 40 + i * 80, cy, 101 + i);
    d.pick(s, cx, cy, 0);
    fixed(d, s, 103, {{0, 20}, {1, 16}, {2, 20}});
    edited.detailPixels = .5f;
    stats = d.draw(s, 103);
    detail(stats, 3, 16, 32, 103, 32);
    check(stats.assetLoads == 1 && stats.draws == 3 && stats.triangles == 2 * 20 * 18 + 4 * 16 + 32 * 30,
          "Different levels did not split batches");
    fixed(d, s, 103, {{0, 20}, {1, 16}, {2, 32}});
    edited.detailPixels = 1;
    for (uint32_t id : {104u, 105u, 106u}) {
        stats = d.draw(s, id);
        detail(stats, 3, 16, 20);
        check(stats.draws == 2 && !stats.assetLoads, "Selection or edit invalidated shared meshes");
    }
    check(edited.segments == 113, "Automatic selection overwrote manual detail");
    edited.detailPixels = 0;
    stats = d.draw(s, 103);
    detail(stats, 2, 16, 20);
    check(stats.triangles == 2 * 20 * 18 + 4 * 16 + 113 * 112, "Manual odd detail was not restored");
}
void resolution(Device& d) {
    for (Shape shape : {Shape::Sphere, Shape::Cylinder}) {
        auto s = calibration();
        s.entities = {curve(401, shape)};
        const int n = shape == Shape::Sphere ? 20 : 16;
        for (float scale : {.25f, 1.f, 2.f}) {
            s.renderScale = scale;
            const auto stats = d.draw(s, 401);
            detail(stats, 1, n, n, 401, n);
            check(stats.width == int(width * scale) && stats.height == int(height * scale),
                  "Fixture did not change the internal resolution");
            d.pick(s, cx + 26, cy, 401);
            d.pick(s, cx + 36, cy, 0);
            fixed(d, s, 401, {{0, n}}, scale == 1);
        }
    }
}
void movement(Device& d) {
    auto s = calibration();
    s.camera.view = CameraView::Free;
    s.entities = {curve(501, Shape::Sphere)};
    // Unit sphere, focal length 112 px. The centered perspective coefficient
    // multiplying each meridian gap is 112*d/(d-1)^2. Vary both eye and object.
    struct Step {
        float eye, z;
        int n;
    };
    constexpr Step steps[] = {{-12, 20, 6}, {-12, 0, 12},   {-8, 0, 16}, {-8, -4, 24},
                              {-3, 0, 32},  {-2.5f, 0, 40}, {-8, 0, 16}};
    for (Step step : steps) {
        s.camera.position.z = step.eye;
        s.entities[0].position.z = step.z;
        auto stats = d.draw(s, 501);
        detail(stats, 1, step.n, step.n, 501, step.n);
        check(stats.triangles == uint64_t(step.n * (step.n - 2)), "Perspective level did not reach the mesh");
        d.pick(s, cx, cy, 501);
        fixed(d, s, 501, {{0, step.n}});
    }
}

void limits(Device& d) {
    auto s = calibration();
    s.entities = {curve(510, Shape::Sphere, {}, 10)};
    auto& e = s.entities[0];
    e.detailPixels = .125f;
    // A radius of 160 px actually meets the budget at 128. No warning.
    detail(d.draw(s, 510), 1, 128, 128, 510, 128);
    e.size = {4, 4, 4};
    s.camera.view = CameraView::Free;
    s.environment.shadows = true;
    s.environment.sun = {0, 1, 0};
    // A 2 m radius covers >230 sun texels, above the 128-level .125 px
    // limit. The camera nears the same sphere then clips it at z=.025.
    for (float distance : {2.04f, 2.01f, 2.04f}) {
        s.camera.position.z = -distance;
        auto stats = d.draw(s, 510);
        check(stats.shadowInstances == 1 && stats.instances == 1, "Missing dual-pass coverage");
        detail(stats, 1, 128, 128, 510, 128, distance < 2.025f ? Limit::Clipped : Limit::Saturated);
        fixed(d, s, 510, {{0, 128}});
    }
    detail(d.draw(s), 1, 128, 128, 0, 0, Limit::Saturated);
    e.enabled = false;
    detail(d.draw(s, 510));
}
Scene receiver() {
    auto s = calibration();
    s.environment.shadows = true;
    s.environment.ambient = .02f;
    s.environment.sun = {0, 1, 0};
    Entity floor;
    floor.id = 600;
    floor.color = white;
    floor.size = {10, .1f, 7};
    floor.position = {0, -.05f, 0};
    floor.castShadow = false;
    s.entities = {floor};
    return s;
}
void shadowContrast(Device& d, Scene s, const Image& dark, int x) {
    s.entities[1].castShadow = false;
    detail(d.draw(s, s.entities[1].id));
    d.pick(s, x, cy, 600);
    auto clear = d.read();
    const size_t pixel = 4 * (cy * width + x);
    const int drop = int(clear.at(pixel)) - int(dark.at(pixel));
    std::cout << "  Receiver red drop " << drop << " at " << x << ',' << cy << '\n';
    check(drop > 40, "Adaptive offscreen caster did not darken the expected receiver");
}
void sunlight(Device& d) {
    auto s = receiver();
    s.environment.sun = {1, 1, 0};
    s.environment.intensity = 2;
    s.entities.push_back(curve(601, Shape::Cylinder, {6.5f, 6, 0}));
    // Camera radius 32 px would pick 16. The sun covers .6*sqrt(10^2+7^2)
    // metres per half-map, hence 69.91 texels radius and 20 segments.
    auto stats = d.draw(s, 601);
    detail(stats, 1, 20, 20, 601, 20);
    check(stats.shadowSize == 1024 && stats.shadowInstances == 1 && stats.culled == 1 && stats.visible == 1,
          "Sun-only cylinder was not isolated");
    d.pick(s, cx + 16, cy, 600);
    auto dark = fixed(d, s, 601, {{1, 20}}, true);
    shadowContrast(d, s, dark, cx + 16);
    s.entities[1].position = {2.5f, 2, 0};
    stats = d.draw(s, 601);
    detail(stats, 1, 20, 20, 601, 20);
    check(stats.shadowInstances == 1 && stats.triangles == 12 + 4 * 20,
          "Camera ignored the stricter sun level");
    d.pick(s, cx + 80, cy, 601);
    fixed(d, s, 601, {{1, 20}});
    s.entities[1].castShadow = false;
    detail(d.draw(s, 601), 1, 16, 16, 601, 16);
    fixed(d, s, 601, {{1, 16}});
}
Entity lamp(uint32_t id, Vec3 position, float range) {
    Entity e;
    e.id = id;
    e.position = position;
    e.light.kind = LightKind::Point;
    e.light.range = range;
    e.light.intensity = 1500;
    e.light.hideMesh = true;
    return e;
}
void local(Device& d) {
    auto s = receiver();
    // X >= 8.375 places every point outside camera and vertical sun map.
    // Only the -X tile sees the sphere. Its axis distance is 4 and the
    // transverse offset is 2, hence 128*.625*sqrt(20)/(4-.625)^2 = 31.41.
    s.entities.push_back(curve(701, Shape::Sphere, {9, 4, 0}, 1.25f));
    s.entities.push_back(lamp(702, {13, 6, 0}, 24));
    auto stats = d.draw(s, 701);
    detail(stats, 1, 20, 20, 701, 20);
    check(stats.visible == 1 && stats.culled == 1 && !stats.shadowInstances && stats.shadowFaces == 6 &&
              stats.shadowFaceDraws == 1,
          "Expected exactly one point-light face");
    d.pick(s, cx + 32, cy, 600);
    auto dark = fixed(d, s, 701, {{1, 20}}, true);
    shadowContrast(d, s, dark, cx + 32);
    // Realistic doubles each face to 512. It should still use one face's
    // resolution, independent of the number of tiles in the atlas.
    s.style = Style::Realistic;
    stats = d.draw(s, 701);
    detail(stats, 1, 32, 32, 701, 32);
    check(stats.shadowFaceDraws == 1 && stats.shadowAtlasBytes == 6 * 512 * 512 * 4,
          "Incorrect Realistic tile size");
    fixed(d, s, 701, {{1, 32}});
    s.style = Style::Clean;
    // Two closer, short-range lights consume 12 faces. The third cannot fit.
    s.entities.push_back(lamp(703, {0, 4, 0}, .5f));
    s.entities.push_back(lamp(704, {0, 6, 0}, .5f));
    stats = d.draw(s, 701);
    detail(stats);
    check(stats.localLights == 3 && stats.unshadowedByBudget == 1 && stats.shadowFaces == 12 &&
              !stats.shadowFaceDraws && !stats.shadowAtlasBytes,
          "Rejected faces retained a shadow caster");
    s.entities.resize(3);
    // Equal X/Y depth 2, radius .5. The sphere straddles two tile faces.
    s.entities[1].position.y = 5;
    s.entities[1].size = {1, 1, 1};
    s.entities[2].position = {11, 7, 0};
    stats = d.draw(s, 701);
    detail(stats, 1, 32, 32, 701, 32);
    check(stats.shadowFaceDraws == 2 && !stats.shadowInstances, "Point seam must cover two faces");
    fixed(d, s, 701, {{1, 32}});
    // In view, force two different levels across the seam in both face orders.
    // Depth 2 and 1.625 yield 73.30 and 130.31 texels of projection gain,
    // selecting 32 and 40. Sun and camera request only 20 and 16.
    s.entities[1].position = {0, 2, 0};
    for (Vec3 light : {Vec3{2, 3.625f, 0}, Vec3{1.625f, 4, 0}}) {
        s.entities[2].position = light;
        stats = d.draw(s, 701);
        detail(stats, 1, 40, 40, 701, 40);
        check(stats.shadowFaceDraws == 2 && stats.shadowInstances == 1 && stats.triangles == 12 + 40 * 38,
              "Wrong level shared across camera, sun and unequal point faces");
        fixed(d, s, 701, {{1, 40}});
    }
    // A sphere carrying its own point light must ignore all six self views.
    // They would all trigger near-plane fallback. Only the sun and camera count.
    s.entities.resize(2);
    auto& owner = s.entities[1];
    owner.light.kind = LightKind::Point;
    owner.light.hideMesh = false;
    stats = d.draw(s, 701);
    detail(stats, 1, 20, 20, 701, 20);
    check(stats.shadowFaces == 6 && !stats.shadowFaceDraws && stats.shadowInstances == 1 &&
              stats.triangles == 12 + 20 * 18,
          "Owner contributed to its own shadow level");
    d.pick(s, cx, cy, 701);
    fixed(d, s, 701, {{1, 20}});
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
        std::cerr << "Usage: test-qa-detail-render [--amd|--hardware|--warp]\n";
        return 2;
    }
    try {
        Device d(option);
        group(d, "Mixed adaptive and authored batches", [&] { batches(d); });
        group(d, "Output scale and visible coverage", [&] { resolution(d); });
        group(d, "Perspective approach and reverse seek", [&] { movement(d); });
        group(d, "Clipping and finite limits", [&] { limits(d); });
        group(d, "Sun map and camera participants", [&] { sunlight(d); });
        group(d, "Offscreen point shadows and atlas budget", [&] { local(d); });
        std::cout << "Curve detail render QA ran " << checks << " checks in " << draws << " frames with "
                  << picks << " ID probes and " << matches
                  << " exact fixed-mesh frame matches. Failed groups " << failures << '\n';
        return failures ? 1 : 0;
    } catch (const std::exception& error) {
        std::cerr << "Curve detail render QA unavailable. " << error.what() << '\n';
        return 1;
    }
}
