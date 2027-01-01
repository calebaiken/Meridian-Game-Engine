#include "engine/assets.hpp"
#include "engine/camera.hpp"
#include "engine/d3d11/render_device.hpp"
#include <objbase.h>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {
using namespace meridian;
using Pixels = std::vector<uint8_t>;
int checks = 0;
void expect(bool ok, const char* reason) {
    if (!ok)
        throw std::runtime_error(reason);
    ++checks;
}

// Independent orthonormal frames. Each column below is a world-space
// direction of increasing screen X, screen-up and increasing depth.
struct Lens {
    Dimension dimension;
    CameraView view;
    Vec3 right, up, forward;
    const char* label;
};
constexpr float a = .7071067812f, b = .4082482905f, c = .5773502692f;
constexpr Lens lenses[] = {
    {Dimension::Layered, CameraView::Isometric, {a, -a, 0}, {b, b, -2 * b}, {c, c, c}, "Layered ISO"},
    {Dimension::Space, CameraView::Isometric, {a, 0, a}, {-b, 2 * b, b}, {-c, -c, c}, "Space ISO"},
    {Dimension::Space, CameraView::TopDown, {1, 0, 0}, {0, 0, 1}, {0, -1, 0}, "Top down"}};
Vec3 point(const Lens& lens, Vec3 target, float x, float y, float z) {
    for (int i = 0; i < 3; ++i)
        target[i] += x * lens.right[i] + y * lens.up[i] + z * lens.forward[i];
    return target;
}
Scene sceneFor(const Lens& lens) {
    Scene scene;
    scene.dimension = lens.dimension;
    scene.camera.view = lens.view;
    scene.camera.position = {0, 0, -12};
    scene.camera.span = 6;
    scene.style = Style::Clean;
    scene.environment.shadows = false;
    scene.environment.ambient = 1;
    scene.environment.intensity = 0;
    scene.environment.background = {0, 0, 0};
    return scene;
}
Entity& box(Scene& scene, Vec3 p, Vec3 size, Vec3 color = {1, 1, 1}) {
    auto& entity = scene.entities.emplace_back();
    entity.id = uint32_t(scene.entities.size());
    entity.position = p;
    entity.size = size;
    entity.color = color;
    entity.metallic = 0;
    return entity;
}
constexpr int width = 256, height = 192;
Pixels draw(Renderer& renderer, const Scene& scene, bool grid = false, int w = width, int h = height) {
    validate(scene);
    renderer.draw(scene, w, h, grid);
    if (!renderer.warning().empty())
        throw std::runtime_error(renderer.warning());
    auto pixels = renderer.pixels();
    expect(pixels.size() == size_t(w) * h * 4, "Unexpected camera output size");
    return pixels;
}
int channel(const Pixels& pixels, int x, int y, int k = 0) {
    return pixels.at(4 * (y * width + x) + k);
}
int column(float x, float span) {
    return int(width * .5f + x * height / span);
}
int row(float y, float span) {
    return int(height * .5f - y * height / span);
}
uint32_t pick(Renderer& renderer, const Scene& scene, float x, float y) {
    return renderer.pick(scene, (column(x, scene.camera.span) + .5f) / width,
                         (row(y, scene.camera.span) + .5f) / height);
}

void framing(Renderer& renderer, const Lens& lens) {
    auto scene = sceneFor(lens);
    scene.camera.target = {1.5f, -.75f, 1.25f};
    scene.camera.position = {1.5f, -.75f, -10.75f};
    auto mark = [&](float x, float y, float z, Vec3 rgb = {}) {
        box(scene, point(lens, scene.camera.target, x, y, z), {.5f, .5f, .5f}, rgb);
    };
    mark(2.5f, 1.75f, -8, {1, 0, 0});
    mark(-2.5f, -1.75f, 21, {0, 1, 0});
    mark(0, 0, 3900, {0, 0, 1});
    mark(4.1f, 0, 0, {1, 1, 1}); // Intersects the right screen edge.
    mark(-5, 0, 0);
    mark(0, 4, 0);
    mark(0, 0, -14);
    mark(0, 0, 4050);
    for (auto style :
         {Style::Pixel16, Style::Pixel32, Style::Clean, Style::Cartoon, Style::Realistic, Style::Cinematic}) {
        scene.style = style;
        const auto pixels = draw(renderer, scene);
        const auto stats = renderer.stats();
        expect(stats.visible == 4 && stats.culled == 4 && stats.instances == 4, "Orthographic culling");
        expect(pick(renderer, scene, 2.5f, 1.75f) == 1 && pick(renderer, scene, -2.5f, -1.75f) == 2 &&
                   pick(renderer, scene, 0, 0) == 3 && pick(renderer, scene, 3.97f, 0) == 4,
               "Camera axes, far depth or clipped edge ID");
        const int x = column(2.5f, 6), y = row(1.75f, 6);
        expect(channel(pixels, x, y) > channel(pixels, x, y, 1) + 70, "Near marker color or orientation");
    }
    scene.style = Style::Clean;
    auto before = draw(renderer, scene);
    scene.camera.position = {-10.5f, -.75f, 1.25f};
    scene.camera.fov = 145;
    expect(draw(renderer, scene) == before, "Fixed framing changed with free orbit or FOV");
    scene.camera.span = 12;
    draw(renderer, scene);
    expect(pick(renderer, scene, 2.5f, 1.75f) == 1 && pick(renderer, scene, 5, 3.5f) == 0,
           "Doubling span failed to halve screen displacement");
    std::cout << lens.label << " framing and culling across six styles\n";
}

void depthCounters(Renderer& renderer, const Lens& lens) {
    auto scene = sceneFor(lens);
    scene.camera.span = .2f;
    auto mark = [&](float x, float depth) {
        box(scene, point(lens, {}, x, 0, depth - 12), {.008f, .008f, .008f});
    };
    mark(-.09f, .01f);  // Entirely before the 0.025 near plane.
    mark(-.03f, .025f); // Intersects the near plane and must be retained.
    mark(.03f, .05f);
    mark(.09f, 4000.015f); // Just outside the far plane.
    draw(renderer, scene);
    const auto stats = renderer.stats();
    std::cout << lens.label << " depth limits " << stats.visible << " visible, " << stats.culled
              << " culled, " << stats.instances << " instances\n";
    expect(stats.visible == 2 && stats.culled == 2 && stats.instances == 2,
           "Counters retained fully clipped bounds near a depth limit");
    expect(pick(renderer, scene, -.09f, 0) == 0 && pick(renderer, scene, .03f, 0) == 3 &&
               pick(renderer, scene, .09f, 0) == 0,
           "Depth clipping disagreed with object IDs");
}

void transparent(Renderer& renderer, const Lens& lens) {
    auto scene = sceneFor(lens);
    // The stored free camera points against the fixed ray. Wrong sorting
    // loses the blue layer completely because transparent draws write depth.
    scene.camera.position = point(lens, {}, .125f, 0, 12);
    auto& tint = scene.materials.emplace_back();
    tint.id = 9;
    tint.alpha = Alpha::Blend;
    tint.opacity = .5f;
    tint.unlit = true;
    for (int i : {-1, 1}) {
        auto& plane =
            box(scene, point(lens, {}, 0, 0, float(i)), {2, 2, .01f}, i < 0 ? Vec3{1, 0, 0} : Vec3{0, 0, 1});
        plane.shape = Shape::Plane;
        plane.material = tint.id;
        if (lens.view == CameraView::TopDown)
            plane.rotation.x = 90;
    }
    const auto pixels = draw(renderer, scene);
    const int red = channel(pixels, width / 2, height / 2), blue = channel(pixels, width / 2, height / 2, 2);
    expect(std::abs(red - 188) <= 2 && std::abs(blue - 137) <= 2 && pick(renderer, scene, 0, 0) == 1,
           "Blended order or nearest object ID followed the stored perspective eye");
    std::reverse(scene.entities.begin(), scene.entities.end());
    expect(draw(renderer, scene) == pixels && pick(renderer, scene, 0, 0) == 1,
           "Authored order changed fixed depth");
    scene.materials.front().alpha = Alpha::Opaque;
    const auto solid = draw(renderer, scene);
    expect(channel(solid, width / 2, height / 2, 2) == 0 && pick(renderer, scene, 0, 0) == 1,
           "Opaque material ignored nearest depth");
}

void grid(Renderer& renderer, const Lens& lens) {
    auto scene = sceneFor(lens);
    for (float distance : {12.f, 2500.f}) {
        scene.camera.position.z = -distance;
        const auto pixels = draw(renderer, scene, true);
        // X is the red line. On the ground the second axis is Z in blue.
        // In Layered mode it is Y in green, forming an XY diamond.
        const auto axis = [&](int world, int color) {
            const int x = column(1.4f * lens.right[world], 6), y = row(1.4f * lens.up[world], 6);
            return channel(pixels, x, y, color) - channel(pixels, x, y, color == 0 ? 1 : 0);
        };
        expect(axis(0, 0) > 36 && (lens.dimension == Dimension::Layered ? axis(1, 1) : axis(2, 2)) > 36,
               "Grid basis or distance fade in a fixed view");
        expect(pick(renderer, scene, 0, 0) == 0, "Grid wrote an object ID");
    }
}

void sunCoverage(Renderer& renderer, const Lens& lens) {
    auto scene = sceneFor(lens);
    scene.camera.span = 32;
    scene.camera.fov = 5;
    scene.camera.position.z = -32;
    auto& env = scene.environment;
    env.ambient = .06f;
    env.sunColor = {1, 1, 1};
    env.intensity = 3;
    const bool xy = lens.dimension == Dimension::Layered;
    const bool top = lens.view == CameraView::TopDown;
    env.sun = xy ? Vec3{0, 0, -1} : top ? Vec3{1, 1, 0} : Vec3{0, 1, 0};
    auto& plane =
        box(scene, xy ? Vec3{0, 0, .05f} : Vec3{0, -.05f, 0}, xy ? Vec3{90, 90, .1f} : Vec3{90, .1f, 90});
    plane.castShadow = false;
    // Intersect a ray at the viewport corner with the appropriate world plane.
    constexpr float x = 18, y = 12;
    auto blocker = point(lens, {}, x, y, top ? 0 : y * std::sqrt(2.f));
    for (int i = 0; i < 3; ++i)
        blocker[i] += 2 * env.sun[i];
    box(scene, blocker, {1.8f, 1.8f, 1.8f});
    const auto unshadowed = draw(renderer, scene);
    env.shadows = true;
    const auto shaded = draw(renderer, scene);
    const int col = column(x, 32), line = row(y, 32);
    const int difference = channel(unshadowed, col, line) - channel(shaded, col, line);
    std::cout << lens.label << " corner shadow contrast " << difference << '\n';
    expect(pick(renderer, scene, x, y) == 1 && renderer.stats().shadowInstances == 1 && difference > 90,
           "Sun shadow dropped outside the narrow free-camera lens");
    scene.camera.fov = 145;
    expect(draw(renderer, scene) == shaded, "Fixed-view sun footprint depended on stored field of view");
}

void lighting(Renderer& renderer) {
    auto scene = sceneFor(lenses[2]);
    scene.camera.position.z = -3;
    auto& floor = box(scene, {0, -.05f, 0}, {12, .1f, 12});
    auto& env = scene.environment;
    env.fogColor = {};
    env.fog = .4f;
    const auto fogged = draw(renderer, scene);
    // Unit linear white at axial distance 3, attenuated by exp(-1.2).
    const int expected = int(std::lround(255 * (1.055 * std::exp(-1.2 / 2.4) - .055)));
    env.fog = 0;
    env.sunColor = {1, 1, 1};
    env.sun = {0, 1, 0};
    env.intensity = .5f;
    env.ambient = 0;
    floor.roughness = .5f;
    floor.metallic = 1;
    scene.style = Style::Realistic;
    const auto gloss = draw(renderer, scene);
    const int center = channel(gloss, width / 2, height / 2);
    // GGX at normal incidence gives 1/(4*pi*roughness^4) times intensity.
    // For roughness .5 and intensity .5 this is 2/pi, or code 217 after
    // the display curve. A flat black pass must not satisfy uniformity.
    expect(std::abs(center - 217) <= 3, "Unexpected on-axis metallic reflection");
    for (int y = 5; y < height; y += 19)
        for (int x = 5; x < width; x += 23) {
            expect(std::abs(channel(fogged, x, y) - expected) <= 2,
                   "Fog used radial distance for parallel rays");
            expect(std::abs(channel(gloss, x, y) - center) <= 1,
                   "Off-axis PBR varied across an orthographic plane");
        }
    std::cout << "Top down axial fog " << channel(fogged, 5, 5) << ", metal " << center << '\n';
}

void contact(Renderer& renderer) {
    auto scene = sceneFor(lenses[2]);
    scene.camera.span = 4;
    scene.style = Style::Cinematic;
    auto& mat = scene.materials.emplace_back();
    mat.id = 1;
    const Vec3 gray{.5f, .5f, .5f};
    box(scene, {0, -.05f, 0}, {8, .1f, 8}, gray).material = 1;
    box(scene, {0, .08f, 0}, {1.2f, .16f, 1.2f}, gray).material = 1;
    for (auto& e : scene.entities)
        e.roughness = .8f;
    for (bool unlit : {true, false}) {
        mat.unlit = unlit;
        scene.camera.position.z = -12;
        scene.entities[1].enabled = false;
        const auto clear = draw(renderer, scene);
        expect(pick(renderer, scene, 0, 0) == 1, "Missing clear floor");
        scene.entities[1].enabled = true;
        const auto close = draw(renderer, scene);
        expect(pick(renderer, scene, 0, 0) == 2 && pick(renderer, scene, 1, 0) == 1,
               "Missing contact step or receiver");
        scene.camera.position.z = -120;
        const auto distant = draw(renderer, scene);
        expect(pick(renderer, scene, 0, 0) == 2, "Distant step was culled");
        int peak = 0, shaded = 0, worst = 0, change = 0;
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x) {
                const int radius = std::max(std::abs(x - width / 2), std::abs(y - height / 2));
                if (radius >= 31 && radius <= 45) {
                    const int drop = channel(clear, x, y) - channel(close, x, y);
                    peak = std::max(peak, drop);
                    shaded += drop >= 2;
                }
                for (int k = 0; k < 3; ++k) {
                    const int nearCode = channel(close, x, y, k), farCode = channel(distant, x, y, k);
                    const int ref = channel(clear, x, y, k);
                    worst = std::max(worst, std::abs(nearCode - farCode));
                    change = std::max({change, std::abs(nearCode - ref), std::abs(farCode - ref)});
                }
                if (channel(clear, x, y, 3) != 255 || channel(close, x, y, 3) != 255 ||
                    channel(distant, x, y, 3) != 255)
                    throw std::runtime_error("Nonopaque contact chart");
            }
        const int flat = channel(close, 10, 10);
        std::cout << (unlit ? "Unlit" : "Ambient") << " contact, reference " << flat << ", " << shaded
                  << " receiver pixels, peak drop " << peak << ", maximum RGB change " << change
                  << ", moving the eye " << worst << '\n';
        expect(worst <= 2, "Orthographic AO changed scale with camera distance");
        if (unlit) {
            expect(flat >= 125 && flat <= 130 && change <= 1, "Contact shading darkened unlit gray");
        } else {
            // At normal incidence the analytic sky gives red radiance
            // .57 * (linear(.5) + .04 * (1 - .58 * .8)), about 120 display codes.
            expect(flat >= 118 && flat <= 122 && peak >= 12 && shaded > 900,
                   "Missing world-scale cinematic contact shading");
        }
    }
}

void panning(Renderer& renderer) {
    auto scene = sceneFor(lenses[2]);
    auto& env = scene.environment;
    env.shadows = true;
    env.intensity = 3;
    env.ambient = .06f;
    env.sun = {1, 1, 0};
    box(scene, {0, -.05f, 0}, {16, .1f, 16}).castShadow = false;
    box(scene, {0, 2, 0}, {1, 1, 1});
    const auto initial = draw(renderer, scene);
    const float pixel = scene.camera.span / height;
    scene.camera.position.x += pixel;
    scene.camera.target.x += pixel;
    const auto shifted = draw(renderer, scene);
    // Compare the receiver around the cast shadow. Exclude the occluder and
    // compare identical world samples after a one-output-pixel camera move.
    int worst = 0, dark = 0, transition = 0;
    for (int y = height / 2 - 24; y < height / 2 + 24; ++y)
        for (int x = column(-3.25f, 6); x < column(-.75f, 6); ++x) {
            const auto value = channel(initial, x, y);
            dark += value < 100;
            transition += value >= 100 && value < 200;
            worst = std::max(worst, std::abs(value - channel(shifted, x - 1, y)));
        }
    std::cout << "Sun pan " << dark << " dark and " << transition << " filtered samples, worst drift "
              << worst << '\n';
    expect(dark > 1000 && transition > 30 && worst <= 3,
           "A one-pixel pan disturbed world-space shadow edges");
}

void localBudget(Renderer& renderer) {
    auto scene = sceneFor(lenses[2]);
    scene.environment.shadows = true;
    auto lamp = [&](Vec3 p, LightKind kind) {
        auto& e = box(scene, p, {.1f, .1f, .1f});
        e.light.kind = kind;
        e.light.range = 1;
    };
    // The real eye at +Y sees the three point lights first. Two fit,
    // leaving four spot faces. The stored free eye at -Z would spend five
    // faces on spots first and only have room for one point light.
    for (int i = 0; i < 3; ++i)
        lamp({0, 5.f + i, 0}, LightKind::Point);
    for (int i = 0; i < 5; ++i)
        lamp({.2f * i, 0, -2.5f}, LightKind::Spot);
    lamp({8, 0, 0}, LightKind::Point);
    draw(renderer, scene);
    auto stats = renderer.stats();
    expect(stats.localLights == 8 && stats.culledLights == 1 && stats.shadowFaces == 16 &&
               stats.unshadowedByBudget == 2 && stats.lightTileReferences < 8 * 16 * 12,
           "Tiled coverage or shadow allocation used the parked camera");
}

void legacy(Renderer& renderer) {
    for (auto dim : {Dimension::Flat, Dimension::Layered, Dimension::Space}) {
        Scene scene;
        scene.dimension = dim;
        scene.camera = defaultCamera(dim);
        scene.environment.shadows = false;
        box(scene, {1.5f, .5f, -1}, {1.2f, .7f, 1}, {1, .2f, 0});
        box(scene, {-1, .25f, 1}, {1, .9f, .5f}, {0, .2f, 1});
        const auto free = draw(renderer, scene, true);
        const auto bytes = renderer.stats().targetBytes;
        for (auto view : {CameraView::Isometric, CameraView::TopDown}) {
            scene.camera.view = view;
            const auto result = draw(renderer, scene, true);
            const bool supported =
                dim == Dimension::Space || (dim == Dimension::Layered && view == CameraView::Isometric);
            expect((free != result) == supported, "Unsupported camera view changed legacy projection");
            expect(renderer.stats().targetBytes == bytes, "Fixed preset allocated an extra render target");
        }
        scene.camera.view = CameraView::Free;
        expect(draw(renderer, scene, true) == free, "Returning to Free retained fixed camera state");
        scene.camera.fov = 83;
        expect((draw(renderer, scene, true) != free) == (dim != Dimension::Flat),
               "Legacy FOV behavior changed");
    }
}

// Optional visual evidence from actual readbacks. Three lenses see the same
// material calibration fixture, with Layered arranged on its XY work plane.
void capture(Renderer& renderer, const std::string& output) {
    constexpr int w = 400, h = 360, gap = 6, total = 3 * w + 2 * gap;
    Image montage{total, h, Pixels(total * h * 4, 255)};
    int offset = 0;
    for (auto& lens : lenses) {
        auto scene = sceneFor(lens);
        const bool xy = lens.dimension == Dimension::Layered;
        auto orient = [&](Vec3 p) { return xy ? Vec3{p.x, p.z, -p.y} : p; };
        scene.style = Style::Cinematic;
        scene.camera.span = 7.6f;
        scene.camera.target = orient({0, .45f, 0});
        auto& env = scene.environment;
        env.background = {.095f, .09f, .134f};
        env.shadows = true;
        env.intensity = 4;
        env.ambient = .52f;
        env.sun = orient({-.55f, 1, -.36f});
        auto sample = [&](Shape shape, Vec3 p, Vec3 size, Vec3 color, float roughness = .55f,
                          float metallic = 0) {
            auto& e = box(scene, orient(p), size, color);
            e.shape = shape;
            if (xy)
                e.rotation.x = -90;
            e.metallic = metallic;
            e.roughness = roughness;
            e.segments = 64;
        };
        sample(Shape::Box, {0, -.25f, 0}, {5.3f, .22f, 5.3f}, {.23f, .21f, .3f});
        sample(Shape::Box, {0, -.075f, 0}, {5, .15f, 5}, {.62f, .59f, .65f});
        sample(Shape::Cylinder, {-1, .22f, .68f}, {2.08f, .44f, 2.08f}, {.31f, .23f, .3f});
        sample(Shape::Sphere, {-1, 1.29f, .68f}, {1.7f, 1.7f, 1.7f}, {.92f, .32f, .42f}, .25f, .18f);
        sample(Shape::Box, {1.05f, .68f, .74f}, {1.3f, 1.36f, 1.35f}, {.14f, .6f, .62f});
        sample(Shape::Cylinder, {.18f, .44f, -1.22f}, {1.28f, .88f, 1.28f}, {1, .68f, .28f}, .24f, .68f);
        sample(Shape::Sphere, {1.46f, .32f, -1.39f}, {.64f, .64f, .64f}, {.83f, .76f, .88f}, .21f, .88f);
        const auto pixels = draw(renderer, scene, false, w, h);
        expect(renderer.stats().visible == 7 && renderer.stats().shadowInstances == 7,
               "Camera proof lost a calibration sample");
        for (int y = 0; y < h; ++y)
            std::copy_n(pixels.begin() + y * w * 4, w * 4, montage.rgba.begin() + (y * total + offset) * 4);
        offset += w + gap;
    }
    savePNG(montage, output);
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    using namespace meridian;
    bool warp = true;
    std::string output;
    for (int i = 1; i < argc; ++i) {
        const std::wstring_view arg = argv[i];
        if (arg == L"--hardware")
            warp = false;
        else if (arg == L"--warp")
            warp = true;
        else if (arg == L"--capture" && i + 1 < argc)
            output = utf8(argv[++i]);
        else
            return 2;
    }
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
        return 2;
    int code = 0;
    try {
        d3d::RenderDevice device(warp);
        expect(device.software == warp, "Requested graphics device unavailable");
        std::cout << "Camera rendering on " << device.adapter << '\n';
        auto& renderer = device.renderer;
        for (auto& lens : lenses) {
            framing(renderer, lens);
            depthCounters(renderer, lens);
            transparent(renderer, lens);
            grid(renderer, lens);
            sunCoverage(renderer, lens);
        }
        lighting(renderer);
        contact(renderer);
        panning(renderer);
        localBudget(renderer);
        legacy(renderer);
        if (!output.empty())
            capture(renderer, output);
        std::cout << checks << " camera rendering checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << "After " << checks << " checks, " << e.what() << '\n';
        code = 1;
    }
    CoUninitialize();
    return code;
}
