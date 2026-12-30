#include "engine/d3d11/render_device.hpp"
#include "engine/shutter.hpp"
#include "rig-fixtures.hpp"
#include <numbers>
#include <string_view>
#ifdef _WIN32
#include <objbase.h>
#elif defined(__linux__)
#include "linux-video.hpp"
#endif

using namespace meridian;
namespace {
using rigchecks::expect;
using rigchecks::Json;
constexpr int width = 320, height = 192, mixed = 0, tint = 1;
constexpr float fov = 35, side = .2f, separation = .31f;
const double focal = .5 * height / std::tan(fov * std::numbers::pi / 360);
constexpr uint64_t streamBytes = 3 * 48; // Three packed GPU vertices in the only primitive.
constexpr uint64_t surfaceBytes = uint64_t(width) * height * 16;

// Keep the Child translation from the two-joint fixture. At local time u it
// raises vertex 1 by u and vertex 2 by 191u/255 in normalized model space.
// A sparse morph also moves vertex 1 to the right by u/4. Both clips have
// identical animated linear RGB (u, 1-u, .25), only the first deforms.
rigchecks::Builder triangle() {
    auto b = rigchecks::skin(false);
    const Json child = b.doc.at("animations").at(0);
    b.doc["animations"] = Json::array({child, Json{{"name", "Tint"}}});
    const int delta = b.sparse(1, {.5f, 0, 0});
    b.prim()["targets"] = Json::array({{{"POSITION", delta}}});
    b.doc["meshes"][0]["weights"] = {0};
    b.track("", 0, "weights", {0, 1}, {0, 1}, "LINEAR", mixed);
    b.doc["extensionsUsed"] = {"KHR_materials_unlit", "KHR_animation_pointer"};
    Json mat = {{"doubleSided", true}, {"extensions", {{"KHR_materials_unlit", Json::object()}}}};
    mat["pbrMetallicRoughness"]["baseColorFactor"] = {0, 0, 0, 1};
    b.doc["materials"] = Json::array({mat});
    b.prim()["material"] = 0;
    const int colors = b.floats({0, 1, .25f, 1, 1, 0, .25f, 1}, 4);
    Json target = {{"path", "pointer"}};
    target["extensions"]["KHR_animation_pointer"]["pointer"] =
        "/materials/0/pbrMetallicRoughness/baseColorFactor";
    for (auto& clip : b.doc["animations"]) {
        auto& samplers = clip["samplers"];
        clip["channels"].push_back({{"sampler", samplers.size()}, {"target", target}});
        samplers.push_back({{"input", child.at("samplers").at(0).at("input")}, {"output", colors}});
    }
    return b;
}

Scene setup(const std::string& path) {
    Scene s;
    s.dimension = Dimension::Space;
    s.style = Style::Clean;
    s.camera.position = {0, 0, -1};
    s.camera.fov = fov;
    s.camera.focusMeters = 5;
    s.environment.background = {};
    s.environment.shadows = false;
    // A, B, A puts a different deformation between the two shared phases.
    for (int i = 0; i < 3; ++i) {
        auto& e = s.entities.emplace_back();
        e.id = 101 + i;
        e.shape = Shape::Model;
        e.path = path;
        e.position.x = (i - 1) * separation;
        e.size = {side, side, .001f};
        e.color = {1, 1, 1};
        e.animation = {mixed, 1, i == 1 ? .5f : 0.f, false};
    }
    return s;
}

struct Capture {
    RenderStats stats;
    std::vector<uint8_t> pixels;
    int code(int x, int y, int channel) const { return pixels.at(4 * (y * width + x) + channel); }
};
int column(double x) { return int(width * .5 + x * focal); }
int row(double y) { return int(height * .5 - y * focal); }

Capture render(Renderer& renderer, Scene s, int times, int lenses, bool cold = true) {
    if (cold)
        renderer.clearAssets();
    validate(s);
    // At 1 fps the 90 degree shutter integrates [.125,.375]. Both phases
    // stay between their keys and their exact mean times are .25 and .75.
    const auto exposure = ShutterPlan(s, 1, {times, 90, lenses}).at(.25);
    expect(exposure.count == times && exposure.lensSamples == lenses, "Lost shutter or pupil setting");
    renderer.drawExposure(s, width, height, exposure);
    if (!renderer.warning().empty())
        throw std::runtime_error(renderer.warning());
    Capture result{renderer.stats(), renderer.pixels()};
    const auto& st = result.stats;
    const unsigned pupil = s.camera.apertureMm > 0 ? unsigned(lenses) : 1u;
    const unsigned views = unsigned(times) * pupil;
    expect(st.exposureSamples == unsigned(times) && st.lensSamples == pupil && st.exposureViews == views,
           "Wrong number of time samples, lens samples or raster views");
    expect(s.sampleTime == exposure.times[times - 1], "Clock drifted during lens draws");
    expect(result.pixels.size() == width * height * 4, "Missing exposure readback");
    expect(st.accumulationBytes == (views > 1 ? surfaceBytes : 0), "Unexpected accumulation allocation");
    const float x = float((column(-.25 * side) + .5) / width);
    expect(renderer.pick(s, x, .5f) == (views == 1 ? 102u : 0u), "Single or combined view pick mismatch");
    // All rays hit these interior points. Linear red/green .25 and .75
    // become sRGB 137 and 225. Check the offset phase independently.
    for (int i = 0; i < 3; ++i) {
        const auto& actor = s.entities[i];
        const int px = column(actor.position.x - .25 * side);
        if (px < 0 || px >= width)
            continue;
        const int y = height / 2;
        rigchecks::close(result.code(px, y, 0), i == 1 ? 225 : 137, "Animated red", 2);
        rigchecks::close(result.code(px, y, 1), i == 1 ? 137 : 225, "Animated green", 2);
        rigchecks::close(result.code(px, y, 2), 137, "Constant blue", 2);
        expect(result.code(px, y, 3) == 255, "Opacity changed during accumulation");
    }
    std::cout << "T=" << times << " L=" << pupil << " views=" << views << " poses=" << st.exposurePoses
              << " animatedBytes=" << st.exposureAnimatedBytes << " targets=" << st.targetBytes << '\n';
    return result;
}

void compare(const Capture& sharp, const Capture& blurred) {
    const auto& a = sharp.stats;
    const auto& b = blurred.stats;
    expect(a.exposurePoses == b.exposurePoses && a.exposureAnimatedBytes == b.exposureAnimatedBytes,
           "Pupil samples repeated pose work or animation uploads");
    expect(a.posesEvaluated == b.posesEvaluated && a.animatedBytes == b.animatedBytes,
           "Last temporal sample counters changed with the lens");
    expect(a.visible == b.visible && a.culled == b.culled && a.instances == b.instances &&
               a.uploadBytes == b.uploadBytes && a.assetBytes == b.assetBytes,
           "Stable visibility changed instance or asset cost");
    expect(a.targetBytes == b.targetBytes, "Additional targets allocated for lens samples");
    expect(sharp.pixels != blurred.pixels, "No optical effect on out-of-focus triangles");
}

void moving(Renderer& renderer, Scene scene) {
    for (int clip : {mixed, tint}) {
        for (auto& e : scene.entities)
            e.animation.clip = clip;
        const uint64_t perTime = clip == mixed ? 2 * streamBytes : 0;
        scene.camera.apertureMm = 0;
        const auto sharp = render(renderer, scene, 4, 8);
        const auto& st = sharp.stats;
        expect(st.visible == 3 && st.instances == 3 && !st.culled, "Expected three visible instances");
        expect(st.exposurePoses == 8 && st.exposureAnimatedBytes == 4 * perTime,
               "Four instants must evaluate two distinct phases each");
        expect(st.posesEvaluated == 2 && st.animatedBytes == perTime, "Last instant counters are totals");
        scene.camera.apertureMm = 50;
        for (int lenses : {4, 8}) {
            const auto blur = render(renderer, scene, 4, lenses);
            compare(sharp, blur);
            // Only the moving child can lift the middle triangle above its
            // bind bounds here, even accounting for the entire pupil.
            const auto red = blur.code(column(-.30 * side), row(.61 * side), 0);
            expect(clip == mixed ? red >= 220 : red < 10, "Wrong skinned silhouette or stale geometry");
        }
    }
}

void stillAndHeld(Renderer& renderer, Scene s) {
    const auto sharp = render(renderer, s, 1, 8);
    expect(sharp.stats.exposurePoses == 2 && sharp.stats.exposureAnimatedBytes == 2 * streamBytes,
           "Single instant lost phase accounting");
    // At u=.75 the morph widens the triangle past local x=.5 and the
    // child lifts its new tip. This point requires both transformations.
    expect(sharp.code(column(.56 * side), row(.24 * side), 0) >= 220, "Missing morph before skinning");
    s.camera.apertureMm = 50;
    const auto lens = render(renderer, s, 1, 8);
    expect(lens.stats.exposurePoses == 2 && lens.stats.exposureAnimatedBytes == 2 * streamBytes,
           "Aperture-only exposure repeated animation");
    expect(lens.stats.targetBytes == sharp.stats.targetBytes + surfaceBytes,
           "Aperture-only exposure needs exactly one additional surface");
    const auto cached = render(renderer, s, 1, 8, false);
    expect(!cached.stats.exposurePoses && !cached.stats.exposureAnimatedBytes && !cached.stats.assetLoads,
           "A repeated still invalidated the GPU phase cache");
    expect(cached.pixels == lens.pixels, "Cached poses changed lens output");
    for (auto& e : s.entities) {
        e.animation.speed = 0;
        e.animation.offset += .25f;
    }
    const auto held = render(renderer, s, 4, 8);
    expect(held.stats.exposurePoses == 2 && held.stats.exposureAnimatedBytes == 2 * streamBytes &&
               !held.stats.posesEvaluated && !held.stats.animatedBytes,
           "Frozen GLB clocks should require only the first pair of streams");
    expect(held.stats.targetBytes == lens.stats.targetBytes, "Temporal and lens targets did not share storage");
}

void culling(Renderer& renderer, Scene s) {
    // A hidden first occurrence may require a second CPU evaluation when
    // the later duplicate needs the stream. Compare to the renderer's own
    // temporal baseline and require a single upload per visible phase.
    s.entities.front().position.x = -4;
    const auto sharp = render(renderer, s, 4, 8);
    expect(sharp.stats.culled == 1 && sharp.stats.visible == 2 && sharp.stats.exposurePoses >= 8 &&
               sharp.stats.exposurePoses <= 12 && sharp.stats.exposureAnimatedBytes == 8 * streamBytes,
           "Unexpected hidden-first duplicate work");
    s.camera.apertureMm = 50;
    compare(sharp, render(renderer, s, 4, 8));

    // The left edge of A is one pixel beyond the right border. At Z=1
    // the 50 mm pupil focused at Z=5 shifts it by up to 6.09 pixels.
    s.entities.front().position.x = float((width * .5 + 1) / focal + side * .5);
    s.camera.apertureMm = 0;
    const auto outside = render(renderer, s, 1, 8);
    expect(outside.stats.culled == 1 && outside.code(width - 1, height / 2, 1) < 10,
           "Pinhole unexpectedly saw the edge duplicate");
    s.camera.apertureMm = 50;
    const auto edge = render(renderer, s, 1, 8);
    expect(edge.stats.visible == 3 && !edge.stats.culled && edge.code(width - 1, height / 2, 1) > 60,
           "An off-axis-only duplicate disappeared from the pupil union");
    expect(edge.stats.exposurePoses == 2 && edge.stats.exposureAnimatedBytes == 2 * streamBytes,
           "The edge duplicate did not share its interior twin's pose");
}
} // namespace

int main(int argc, char** argv) {
    bool software = true;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--hardware")
            software = false;
        else if (arg != "--software" && arg != "--warp")
            return 2;
    }
#ifdef _WIN32
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
        return 2;
#endif
    int status = 0;
    try {
        rigchecks::Temp files;
#ifdef __linux__
        qa::VideoSession video(software);
#endif
        d3d::RenderDevice gpu(software);
        expect(gpu.software == software, "Requested rendering adapter unavailable");
        std::cout << "Lens pose reuse on " << gpu.adapter << '\n';
        const Scene scene = setup(files.write(triangle()));
        moving(gpu.renderer, scene);
        stillAndHeld(gpu.renderer, scene);
        culling(gpu.renderer, scene);
        std::cout << rigchecks::checks << " aperture pose checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << "After " << rigchecks::checks << " aperture pose checks, " << e.what() << '\n';
        status = 1;
    }
#ifdef _WIN32
    CoUninitialize();
#endif
    return status;
}
