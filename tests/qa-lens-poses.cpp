#include "engine/d3d11/render_device.hpp"
#include "engine/shutter.hpp"
#include "rig-fixtures.hpp"
#include <algorithm>
#include <cmath>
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
int column(double x) {
    return int(width * .5 + x * focal);
}
int row(double y) {
    return int(height * .5 - y * focal);
}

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

// The unlit triangle moves over an ambient-only floor. Its projected edges
// follow the analytic joint weights and morph, independent of the CPU sampler.
// A material key then removes the same geometry from both depth and color.
void maskedContact(Renderer& renderer, rigchecks::Temp& files) {
    auto b = triangle();
    b.doc["materials"][0]["alphaMode"] = "MASK";
    const int clock = b.floats({0, .875f}, 1);
    const int red = b.floats({1, 0, 0, 1, 1, 0, 0, 0}, 4);
    b.doc["animations"][mixed]["samplers"].back() = {
        {"input", clock}, {"output", red}, {"interpolation", "STEP"}};
    auto s = setup(files.write(std::move(b)));
    s.style = Style::Cinematic;
    s.renderScale = 2.f / 3;
    s.camera.view = CameraView::TopDown;
    s.camera.span = 4;
    s.environment.intensity = 0;
    s.environment.ambient = 1;
    s.entities.resize(2);
    auto& model = s.entities[0];
    model.position = {0, .16f, 0};
    model.rotation.x = 90;
    model.size = {1.5f, 1.5f, 1};
    auto& floor = s.entities[1];
    floor = Entity{};
    floor.id = 1;
    floor.position.y = -.05f;
    floor.size = {8, .1f, 8};
    floor.color = {.5f, .5f, .5f};
    floor.metallic = 0;
    floor.roughness = .8f;
    auto frame = [&](double t) {
        s.sampleTime = t;
        validate(s);
        renderer.draw(s, width, height, false);
        expect(renderer.warning().empty(), "Failed to render animated contact");
        return Capture{renderer.stats(), renderer.pixels()};
    };
    model.enabled = false;
    const auto clear = frame(0);
    model.enabled = true;
    auto visible = [&](double u) {
        const auto view = frame(u);
        expect(view.stats.width == width && view.stats.height == height && !view.stats.shadowDraws,
               "Unexpected shadow or resolution in the skinned contact check");
        constexpr double scale = 1.5 * height / 4;
        const double x1 = 1 + u / 4, y1 = u, y2 = 1 + 191 * u / 255;
        int painted = 0, marked = 0, wrong = 0, distant = 0;
        for (int j = 0; j < height; ++j)
            for (int i = 0; i < width; ++i) {
                // Coordinates in model units from vertex zero. The other two
                // vertices are (x1,y1) and (0,y2) after deformation.
                const double x = .5 + (i + .5 - .5 * width) / scale;
                const double y = .5 - (j + .5 - .5 * height) / scale;
                const double d =
                    scale * std::min({x, (x1 * y - y1 * x) / std::hypot(x1, y1),
                                      (x1 * (y2 - y) - (y2 - y1) * x) / std::hypot(x1, y2 - y1)});
                const bool litRed = view.code(i, j, 0) > 240 && view.code(i, j, 1) < 8;
                if (std::abs(d) > 1 && litRed != (d > 0))
                    ++wrong;
                painted += litRed;
                const int drop = clear.code(i, j, 1) - view.code(i, j, 1);
                if (d <= -2 && d >= -8 && drop >= 4)
                    ++marked;
                if (d < -24 && std::abs(drop) > 1)
                    ++distant;
            }
        std::cout << "Animated mask at " << u << " visible " << painted << " contact " << marked
                  << " wrong coverage " << wrong << " distant changes " << distant << '\n';
        expect(!wrong && painted > 2000, "Coverage does not match the skinned and morphed triangle");
        expect(marked > 200 && !distant, "Ambient contact missed or outlived the deformed silhouette");
        return view;
    };
    const auto rest = visible(0);
    const auto moved = visible(.75);
    expect(rest.pixels != moved.pixels, "Skinned silhouette did not move");
    const auto hidden = frame(.875);
    expect(hidden.pixels == clear.pixels && renderer.pick(s, .5f, .5f) == floor.id,
           "A discarded animated mask left color, contact or an ID behind");
    expect(frame(.75).pixels == moved.pixels, "Reverse seek did not restore the contact image");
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
    expect(held.stats.targetBytes == lens.stats.targetBytes,
           "Temporal and lens targets did not share storage");
}

// The one GLB primitive always uploads exactly three packed vertices.
void work(const RenderStats& st, uint64_t poses, uint64_t uploads, unsigned visible, unsigned culled) {
    expect(st.exposurePoses == poses && st.exposureAnimatedBytes == uploads * streamBytes,
           "Wrong total evaluations or animated uploads");
    expect(st.visible == visible && st.culled == culled && st.instances == visible,
           "Unexpected camera visibility or instance count");
}

void wrapped(Scene& s) {
    // The three phases still reduce to A, B, A at every dyadic shutter
    // time. Their raw clocks and offsets differ, including a negative wrap.
    s.entities[1].animation = {mixed, 1, -.5f, true};
    s.entities[2].animation = {mixed, 1, 1, true};
}

void culling(Renderer& renderer, Scene s) {
    // The first A only needs bounds. B must not overwrite the mixed A
    // geometry or force a second evaluation before its visible duplicate.
    s.entities.front().position.x = -4;
    const auto sharp = render(renderer, s, 4, 8);
    work(sharp.stats, 8, 8, 2, 1);
    expect(sharp.stats.posesEvaluated == 2 && sharp.stats.animatedBytes == 2 * streamBytes,
           "Hidden-first duplicate repeated work in the last instant");
    wrapped(s);
    const auto equivalent = render(renderer, s, 4, 8);
    work(equivalent.stats, 8, 8, 2, 1);
    expect(equivalent.pixels == sharp.pixels, "Equivalent wrapped clocks changed the temporal image");
    s.camera.apertureMm = 50;
    const auto blurred = render(renderer, s, 4, 8);
    work(blurred.stats, 8, 8, 2, 1);
    compare(sharp, blurred);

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

void nonDyadic(Renderer& renderer, rigchecks::Temp& files) {
    // At 60 Hz, adding one whole loop and wrapping back changes the double
    // clock but rounds to the same glTF input. B is exactly one float later.
    constexpr double t = 1. / 60;
    constexpr double loop = (1. + t) - 1.;
    expect(t != loop && float(t) == float(loop), "Expected distinct clocks with one sampled time");
    const float next = std::nextafter(float(t), 1.f);
    auto b = triangle();
    const int times = b.floats({0, next, 1}, 1);
    b.doc["accessors"][times]["min"] = {0};
    b.doc["accessors"][times]["max"] = {1};
    const int colors = b.floats({0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1}, 4);
    b.doc["animations"][mixed]["samplers"].back() = {
        {"input", times}, {"output", colors}, {"interpolation", "STEP"}};
    Scene s = setup(files.write(std::move(b)));
    s.sampleTime = t;
    s.entities[0].position.x = -4;
    s.entities[1].animation = {mixed, 0, next, true};
    renderer.clearAssets();
    for (bool warm : {false, true}) {
        // First A is culled, then visible B, then visible A. Change the
        // raw times on the repeat to exercise the retained phase key too.
        s.entities[0].animation = {mixed, 1, warm ? -1.f : 0.f, true};
        s.entities[2].animation = {mixed, 1, warm ? 0.f : 1.f, true};
        validate(s);
        renderer.draw(s, width, height, false);
        if (!renderer.warning().empty())
            throw std::runtime_error(renderer.warning());
        const Capture frame{renderer.stats(), renderer.pixels()};
        const auto& st = frame.stats;
        std::cout << "60 Hz hidden A, adjacent B, wrapped A. Warm " << warm << " poses " << st.posesEvaluated
                  << " animatedBytes " << st.animatedBytes << '\n';
        work(st, warm ? 0 : 2, warm ? 0 : 2, 2, 1);
        const int red = column(-.25 * side), green = column(separation - .25 * side);
        expect(frame.code(red, height / 2, 0) > 250 && frame.code(red, height / 2, 1) < 5 &&
                   frame.code(green, height / 2, 0) < 5 && frame.code(green, height / 2, 1) > 250,
               "Adjacent sampled floats crossed the material STEP key");
    }
}

void dormantStreams(Renderer& renderer, Scene s) {
    // Keep both slots occupied at unchanged local times. Hide A one draw
    // before B so that the two streams reach their own age limits in turn.
    s.sampleTime = .25;
    validate(s);
    renderer.clearAssets();
    auto draw = [&]() {
        renderer.draw(s, 80, 48, false);
        if (!renderer.warning().empty())
            throw std::runtime_error(renderer.warning());
        return renderer.stats();
    };
    const auto initial = draw();
    work(initial, 2, 2, 3, 0);
    const auto image = renderer.pixels();
    expect(image.size() == 80 * 48 * 4, "Missing small pose image");
    s.entities[0].position.x = -4;
    s.entities[2].position.x = 4;
    for (int age = 1; age <= 122; ++age) {
        if (age == 2)
            s.entities[1].position.x = 5;
        const auto st = draw();
        work(st, 0, 0, age == 1 ? 1 : 0, age == 1 ? 2 : 3);
        const uint64_t released = (age > 120 ? age - 120 : 0) * streamBytes;
        if (age >= 120)
            std::cout << "Dormant A age " << age << " assetBytes " << st.assetBytes << '\n';
        expect(!st.assetLoads && st.rigBytes == initial.rigBytes &&
                   st.assetBytes + released == initial.assetBytes,
               "Dormant stream expiry changed active storage or missed its 120-draw grace");
    }
    for (int i = 0; i < 3; ++i)
        s.entities[i].position.x = (i - 1) * separation;
    for (bool warm : {false, true}) {
        const auto st = draw();
        work(st, warm ? 0 : 2, warm ? 0 : 2, 3, 0);
        expect(!st.assetLoads && st.assetBytes == initial.assetBytes && renderer.pixels() == image,
               "Revealing expired streams changed the image or reloaded the asset");
    }
}

void reveal(Renderer& renderer, Scene s) {
    wrapped(s);
    s.camera.apertureMm = 50;
    s.entities[0].position.x = -4;
    s.entities[1].position.x = 4;
    s.entities[2].position.x = 5;
    const auto hidden = render(renderer, s, 4, 8);
    work(hidden.stats, 8, 0, 0, 3);
    expect(hidden.stats.posesEvaluated == 2 && !hidden.stats.animatedBytes && !hidden.stats.uploadBytes &&
               !hidden.stats.shadowInstances,
           "Hidden phases must evaluate bounds without submitting geometry");
    const auto outside = render(renderer, s, 1, 8);
    work(outside.stats, 2, 0, 0, 3);
    work(render(renderer, s, 1, 8, false).stats, 0, 0, 0, 3);

    // A bounds-only slot has no retained vertex stream. Its first visible
    // consumer repopulates that slot once, leaving B untouched.
    s.entities[2].position.x = separation;
    const auto a = render(renderer, s, 1, 8, false);
    work(a.stats, 1, 1, 1, 2);
    expect(!a.stats.assetLoads && a.pixels != outside.pixels, "First reveal lost the cached asset or A");
    const auto again = render(renderer, s, 1, 8, false);
    work(again.stats, 0, 0, 1, 2);
    expect(again.pixels == a.pixels, "Cached A differs from the first reveal");
    s.entities[1].position.x = 0;
    const auto both = render(renderer, s, 1, 8, false);
    work(both.stats, 1, 1, 2, 1);
    expect(!both.stats.assetLoads && both.pixels != a.pixels, "Revealing B invalidated A or lost B");
    const auto cold = render(renderer, s, 1, 8);
    work(cold.stats, 2, 2, 2, 1);
    expect(cold.pixels == both.pixels, "A warm reveal disagrees with a fresh render");
}

void inactive(Renderer& renderer, Scene s) {
    wrapped(s);
    s.entities[0].position.x = -4;
    // The third actor would consume A. The fourth would introduce a new
    // phase. Neither may influence phase planning when inactive.
    auto extra = s.entities[2];
    extra.id = 104;
    extra.position.x = -separation;
    extra.animation = {mixed, 1, .25f, false};
    s.entities.push_back(extra);
    s.sampleTime = .25;
    validate(s);
    std::vector<uint8_t> reference;
    for (bool disabled : {true, false}) {
        renderer.clearAssets();
        for (int i : {2, 3}) {
            auto& e = s.entities[i];
            e.enabled = !disabled;
            // Zero scale is a transient renderer input, invalid in a file.
            // Z leaves the XY triangle nondegenerate if the guard is lost.
            if (!disabled)
                e.size.z = 0;
        }
        renderer.draw(s, width, height, false);
        if (!renderer.warning().empty())
            throw std::runtime_error(renderer.warning());
        const auto st = renderer.stats();
        work(st, 2, 1, 1, 1);
        expect(st.posesEvaluated == 2 && st.animatedBytes == streamBytes && !st.shadowInstances,
               "Inactive occurrence triggered pose work");
        const auto pixels = renderer.pixels();
        expect(pixels.size() == width * height * 4, "Missing inactive-scene image");
        for (int i : {1, 2, 3}) {
            const float x = float((column(s.entities[i].position.x - .25 * side) + .5) / width);
            expect(renderer.pick(s, x, .5f) == (i == 1 ? 102u : 0u), "Inactive actor affected picking");
        }
        if (disabled)
            reference = pixels;
        else
            expect(pixels == reference, "Disabled and zero-scale occurrences produced different pixels");
    }
}

void shadowOnly(Renderer& renderer, Scene s) {
    wrapped(s);
    s.camera.apertureMm = 50;
    s.environment.shadows = true;
    s.environment.ambient = .04f;
    s.environment.intensity = 2.5f;
    s.environment.sunColor = {1, 1, 1};
    s.environment.sun = {1, 0, -1};
    s.entities[0].position.x = -20; // Outside the light and camera frusta.
    s.entities[1].castShadow = false;
    s.entities[2].position.x = .74f; // Left edge x=.64 projects beyond every pupil.
    s.entities[2].castShadow = false;
    Entity receiver;
    receiver.id = 104;
    receiver.shape = Shape::Plane;
    receiver.color = {1, 1, 1};
    receiver.castShadow = false;
    receiver.size = {4, 2, .001f};
    receiver.position.z = 1.36f;
    s.entities.push_back(receiver);
    const auto lit = render(renderer, s, 4, 8);
    work(lit.stats, 8, 4, 2, 2);
    expect(!lit.stats.shadowInstances && !lit.stats.shadowDraws, "Unexpected reference caster");
    s.entities[2].castShadow = true;
    const auto shaded = render(renderer, s, 4, 8);
    work(shaded.stats, 8, 8, 2, 2);
    expect(shaded.stats.shadowInstances == 1 && shaded.stats.shadowDraws == 1 &&
               shaded.stats.posesEvaluated == 2 && shaded.stats.animatedBytes == 2 * streamBytes,
           "The offscreen caster did not consume A exactly once");
    // The 45-degree sun moves the shadow left by the receiver's Z. Project
    // an interior point of A at that plane's own depth from the central eye.
    const double z = receiver.position.z;
    const int x = column((s.entities[2].position.x - .25 * side - z) / (1 + z));
    const int clear = lit.code(x, height / 2, 1), dark = shaded.code(x, height / 2, 1);
    std::cout << "Offscreen shadow at " << x << ',' << height / 2 << " green " << clear << " to " << dark
              << '\n';
    expect(clear > 175 && clear - dark > 90, "The displaced shadow missed the receiver");
    expect(std::abs(lit.code(x - 32, height / 2, 1) - shaded.code(x - 32, height / 2, 1)) <= 1,
           "Distant receiver changed without a caster");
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
        reveal(gpu.renderer, scene);
        inactive(gpu.renderer, scene);
        shadowOnly(gpu.renderer, scene);
        nonDyadic(gpu.renderer, files);
        dormantStreams(gpu.renderer, scene);
        maskedContact(gpu.renderer, files);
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
