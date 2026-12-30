#include "engine/renderer.hpp"
#include "engine/assets.hpp"
#include "engine/files.hpp"
#include <d3d11.h>
#include <wrl/client.h>
#include <cmath>
#include <iostream>

using namespace meridian;
namespace {
using Microsoft::WRL::ComPtr;
unsigned checks = 0;
void check(bool test, const char* why) {
    if (!test)
        throw std::runtime_error(why);
    ++checks;
}
struct TestContext {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> dc;
    Renderer r;
    static constexpr int width = 192, height = 128;
    bool software;
    TestContext(bool warp) {
        auto init = [&](D3D_DRIVER_TYPE type) {
            return D3D11CreateDevice(nullptr, type, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                     device.ReleaseAndGetAddressOf(), nullptr, dc.ReleaseAndGetAddressOf());
        };
        software = warp || FAILED(init(D3D_DRIVER_TYPE_HARDWARE));
        if (software && FAILED(init(D3D_DRIVER_TYPE_WARP)))
            throw std::runtime_error("D3D unavailable");
        r.init(device.Get(), dc.Get());
    }
    using Pixels = std::vector<uint8_t>;
    Pixels render(const Scene& s, bool warn = false) {
        r.draw(s, width, height, false);
        if (!warn && !r.warning().empty())
            throw std::runtime_error(r.warning());
        return r.pixels();
    }
    static int value(const Pixels& p, int x, int y, int channel = 0) {
        return p[(size_t(y) * width + x) * 4 + channel];
    }
};
Entity box(uint32_t id, float x = 0) {
    Entity e;
    e.id = id;
    e.position.x = x;
    e.size = {1.5f, 1.5f, 1.5f};
    e.metallic = 0;
    e.roughness = 1;
    e.color = {1, 1, 1};
    return e;
}
void library(TestContext& t, const fs::path& dir) {
    auto& r = t.r;
    Scene s;
    s.dimension = Dimension::Flat;
    s.camera = defaultCamera(s.dimension);
    s.camera.span = 4;
    s.environment.background = {};
    s.entities = {box(1, -1.5f), box(2, 1.5f)};
    auto png = utf8((dir / L"microscope Δ.png").wstring());
    savePNG({1, 1, {52, 197, 86, 80}}, png);
    SurfaceMaterial a{1, "Covered"};
    a.albedo = png;
    a.unlit = true;
    auto b = a;
    b.id = 2;
    b.name = "Threshold";
    b.alpha = Alpha::Mask;
    b.cutoff = .5f;
    s.materials = {a, b};
    s.entities[0].material = 1;
    s.entities[1].material = 2;
    auto first = t.render(s);
    check(r.stats().assetLoads == 1 && r.stats().draws == 2, "A/B must share geometry and separate bindings");
    check(r.stats().materialUpdates == 2 && r.stats().mapLoads == 1, "Map was uploaded twice");
    check(r.pick(s, .25f, .5f) == 1 && r.pick(s, .75f, .5f) == 0, "Surface mask entered ID pass");
    check(std::abs(t.value(first, 48, 64, 1) - 197) <= 1 && t.value(first, 144, 64, 1) < 10,
          "Map color or threshold");
    s.materials[1].cutoff = .1f;
    auto second = t.render(s);
    check(r.stats().assetLoads == 0 && r.stats().materialUpdates == 1 && r.stats().mapLoads == 0,
          "Editing a threshold must not reload assets or unrelated bindings");
    check(r.pick(s, .75f, .5f) == 2 && t.value(second, 144, 64, 1) == t.value(second, 48, 64, 1),
          "Mask edit not applied");
    s.entities[1].material = 1;
    t.render(s);
    check(r.stats().draws == 1 && r.stats().materialUpdates == 0, "Shared material broke instancing");
    s.entities[1].material = 2;
    s.dimension = Dimension::Space;
    s.camera.position = {0, 0, -5};
    s.camera.target = {};
    s.style = Style::Clean;
    t.render(s);
    check(r.stats().draws == 2 && r.stats().shadowDraws == 2, "Shadow batches must distinguish materials");
    s.entities[1].castShadow = false;
    t.render(s);
    check(r.stats().shadowDraws == 1 && r.stats().shadowInstances == 1, "Excluded caster submitted to light");
    s.materials[0].orm = png;
    t.render(s);
    check(r.stats().mapLoads == 1, "Linear ORM must be separate from sRGB and shared across RG/B channels");
    s.materials[0].orm.clear();
    s.materials[1].albedo = utf8((dir / L"missing.png").wstring());
    t.render(s, true);
    check(!r.warning().empty(), "Unresolved library map lost its diagnostic");
    s.materials[1].albedo = png;
    t.render(s);
    check(r.warning().empty(), "Corrected asset remained in error");
    savePNG({1, 1, {240, 2, 5, 255}}, png, true);
    r.reloadAsset(png);
    auto after = t.render(s);
    check(r.stats().assetLoads == 0 && r.stats().mapLoads == 1, "Targeted reload cleared unrelated assets");
    check(t.value(after, 48, 64) > 230 && t.value(after, 48, 64, 1) < 10, "Targeted reload left stale image");
}
void compositing(TestContext& t) {
    Scene s;
    s.dimension = Dimension::Flat;
    s.camera = defaultCamera(s.dimension);
    s.camera.span = 4;
    s.style = Style::Clean;
    SurfaceMaterial alpha{1, "Half white"};
    alpha.alpha = Alpha::Blend;
    alpha.opacity = .5f;
    alpha.unlit = true;
    s.materials.push_back(alpha);
    auto dark = box(10), white = box(11);
    dark.color = {};
    white.material = 1;
    s.entities = {dark, white};
    auto out = t.render(s);
    std::cout << "Flat half-white over black, center RGB " << t.value(out, 96, 64) << ' '
              << t.value(out, 96, 64, 1) << ' ' << t.value(out, 96, 64, 2) << '\n';
    for (int c = 0; c < 3; c++)
        check(std::abs(t.value(out, 96, 64, c) - 188) <= 2,
              "Half coverage must blend linear white and black");
    check(t.r.pick(s, .5f, .5f) == 11, "Transparent foreground not selected");
    // A translucent layer represents one coverage value even when its
    // ordered entity is a convex solid with a rear surface. Hidden Z must not
    // block a later layer. A reversed plane must remain visible from the back.
    s.entities[0].size = {6, 4, .1f};
    s.entities[0].position.z = -1.25f;
    s.entities[1].position.z = 2.25f;
    for (auto shape : {Shape::Box, Shape::Sphere, Shape::Cylinder, Shape::Plane}) {
        auto& layer = s.entities[1];
        layer.shape = shape;
        layer.rotation = shape == Shape::Plane ? Vec3{0, 180, 0} : Vec3{24, 51, 34};
        int covered = 0, wrong = 0;
        const auto image = t.render(s);
        for (int y = 0; y < 128; ++y)
            for (int x = 0; x < 192; ++x) {
                const int code = t.value(image, x, y);
                if (code < 3)
                    continue;
                ++covered;
                if (std::abs(code - 188) > 2)
                    ++wrong;
            }
        check(covered > 1000 && wrong == 0, "A flat solid blended multiple times at one pixel");
        check(t.r.pick(s, .5f, .5f) == 11, "Hidden depth blocked the foreground solid");
        check(t.r.stats().targetBytes == 12ull * 192 * 128,
              "Flat primitives allocated an unused depth target");
        auto later = layer;
        later.id = 12;
        later.position.z = 4;
        s.entities.push_back(later);
        const auto pair = t.render(s);
        check(std::abs(t.value(pair, 96, 64) - 225) <= 2 && t.r.pick(s, .5f, .5f) == 12,
              "Adjacent transparent layers must each contribute once");
        s.entities.pop_back();
    }
    s.entities[1] = white;
    s.materials[0].opacity = 0;
    auto clear = t.render(s);
    check(t.value(clear, 96, 64) < 3 && t.r.pick(s, .5f, .5f) == 10, "Invisible overlay changed coverage");
}

Scene controlled() {
    Scene s;
    s.dimension = Dimension::Space;
    s.camera.position = {0, 0, -5};
    s.camera.target = {};
    s.style = Style::Realistic;
    s.environment.intensity = 0;
    s.environment.ambient = 0;
    s.environment.shadows = false;
    s.environment.background = {};
    s.entities = {box(1)};
    s.entities.front().size = {7, 4, .1f};
    return s;
}
Entity source(uint32_t id, LightKind kind = LightKind::Point) {
    Entity light;
    light.id = id;
    light.position = {0, 0, -2.05f};
    light.light.kind = kind;
    light.light.color = {1, 1, 1};
    light.light.range = 5;
    light.light.intensity = 4;
    light.light.radius = .06f;
    return light;
}
void lighting(TestContext& t) {
    auto s = controlled();
    auto& env = s.environment;
    const auto dark = t.render(s);
    check(t.value(dark, 96, 64) < 2, "Unexpected light with all light sources disabled");
    env.sun = {0, 0, -1};
    env.intensity = 3;
    env.sunColor = {1, 0, 0};
    auto sun = t.render(s);
    check(t.value(sun, 96, 64) > 200 && t.value(sun, 96, 64, 1) < 2,
          "Directional light ignores chosen color");
    env.intensity = 0;
    s.entities.push_back(source(2));
    auto& light = s.entities.back();
    light.light.color = {.01f, .03f, 1};
    auto pt = t.render(s);
    check(t.r.stats().localLights == 1 && !t.r.stats().shadowFaces &&
              t.r.stats().lightGridBytes == 12 * 8 * 16,
          "Local light grid size or shadow switch");
    check(t.value(pt, 96, 64, 2) > 145 && t.value(pt, 96, 64, 0) < 10, "Point light chromaticity");
    check(t.r.pick(s, .5f, .5f) == 1 && t.r.stats().visible == 1, "Hidden lamp occludes geometry");
    light.light.color = {1, 1, 1};
    auto mid = t.render(s);
    light.position.z = -1.05f;
    auto nearPoint = t.render(s);
    check(t.value(nearPoint, 96, 64) > t.value(mid, 96, 64) + 25, "Point intensity does not fall off");
    light.light.radius = 4;
    auto finite = t.render(s);
    check(t.value(finite, 96, 64) < t.value(mid, 96, 64) - 20, "Finite source radius had no effect");
    light.light.radius = .01f;
    light.light.range = .35f;
    check(t.render(s) == dark, "Point light reaches beyond authored range");
    light = source(2, LightKind::Spot);
    light.light.outer = 18;
    light.light.inner = 9;
    auto spot = t.render(s);
    check(t.value(spot, 96, 64) > 145 && t.value(spot, 132, 64) < 3, "Spot cone shape");
    light.rotation.y = 180;
    check(t.render(s) == dark, "Reversed spot still lights receiver");
    light.rotation.y = 25;
    spot = t.render(s);
    check(t.value(spot, 96, 64) < 3 && t.value(spot, 123, 64) > 60, "Local +Z spot rotation");
    light.position.x = 400;
    check(t.render(s) == dark && !t.r.stats().localLights && t.r.stats().culledLights == 1,
          "Invisible local light was not culled");
    light = source(2);
    light.enabled = false;
    check(t.render(s) == dark && !t.r.stats().lightGridBytes, "Disabled light left stale grid");
    env.fogColor = {0, 1, 0};
    env.fog = .7f;
    auto fog = t.render(s);
    check(t.value(fog, 96, 64, 1) > 220 && t.value(fog, 96, 64) < 4, "Colored fog did not reach geometry");
    env.fog = 0;
    light = source(2);
    s.dimension = Dimension::Layered;
    check(t.value(t.render(s), 96, 64) > 145, "Layered lighting is absent");
    s.dimension = Dimension::Flat;
    auto flat = t.render(s);
    light.enabled = false;
    check(t.render(s) == flat && !t.r.stats().localLights, "Flat output changed with a local light");
}
void localShadows(TestContext& t) {
    for (auto kind : {LightKind::Point, LightKind::Spot}) {
        auto s = controlled();
        auto lamp = source(2, kind);
        lamp.position = {2, 0, -2.05f};
        lamp.rotation.y = -45;
        lamp.light.intensity = 12;
        auto blocker = box(3);
        blocker.position = {1, 0, -1.05f};
        blocker.size = {.49f, .54f, .44f};
        s.entities.push_back(lamp);
        s.entities.push_back(blocker);
        const auto lit = t.render(s);
        s.environment.shadows = true;
        const auto occluded = t.render(s);
        auto stats = t.r.stats();
        check(stats.shadowFaces == (kind == LightKind::Point ? 6 : 1) && stats.shadowFaceDraws &&
                  stats.shadowAtlasBytes >= 512 * 512 * 4,
              "Local shadow views were not submitted");
        check(t.value(lit, 96, 64) > 140 && t.value(occluded, 96, 64) < 25, "Local shadow not on receiver");
        s.entities[2].castShadow = false;
        check(t.value(t.render(s), 96, 64) > 140, "Excluded caster still occludes local light");
        s.entities[2].castShadow = true;
        s.entities[1].light.shadows = false;
        check(t.render(s) == lit && !t.r.stats().shadowAtlasBytes, "Per-light shadow state not released");
    }
}
} // namespace
int main(int argc, char** argv) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
        return 1;
    int result = 0;
    auto folder = fs::temp_directory_path() / (L"meridian-lights-" + std::to_wstring(GetCurrentProcessId()));
    if (!fs::create_directory(folder))
        return 1;
    try {
        TestContext t(argc > 1 && std::string_view(argv[1]) == "--warp");
        library(t, folder);
        compositing(t);
        lighting(t);
        localShadows(t);
        std::cout << checks << " lighting and surface checks passed (" << (t.software ? "WARP" : "hardware")
                  << ")\n";
    } catch (const std::exception& e) {
        std::cerr << "After " << checks << " checks: " << e.what() << '\n';
        result = 1;
    }
    fs::remove(folder / L"microscope Δ.png");
    fs::remove(folder);
    CoUninitialize();
    return result;
}
