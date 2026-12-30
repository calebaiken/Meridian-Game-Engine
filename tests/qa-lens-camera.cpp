// CPU acceptance for the recorded lens and its exposure schedule. The
// per-tap calculation below is a reference consumer, not a rendered image.
#include "engine/camera.hpp"
#include "engine/lens.hpp"
#include "engine/shutter.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
using namespace meridian;
using enum CameraView;
using enum Dimension;
constexpr std::array dimensions{Flat, Layered, Space};
constexpr std::array views{Free, Isometric, TopDown};
int checks = 0, failures = 0;
std::string_view section;

void check(bool condition, std::string_view message) {
    ++checks;
    if (!condition && ++failures <= 16)
        std::cerr << "FAIL " << section << ", " << message << '\n';
}
template <class Error = std::runtime_error, class F> void rejects(F operation, std::string_view message) {
    try {
        operation();
        check(false, message);
    } catch (const Error&) {
        check(true, message);
    }
}
Camera pose(float aperture, float focus, CameraView view = Free) {
    Camera c;
    c.apertureMm = aperture;
    c.focusMeters = focus;
    c.view = view;
    return c;
}
bool lens(const Camera& c, float aperture, float focus) {
    return c.apertureMm == aperture && c.focusMeters == focus;
}
// In a camera-only fixture these literal names occur only as object keys.
int occurrences(std::string_view text, std::string_view name) {
    int count = 0;
    for (auto i = text.find(name); i != text.npos; i = text.find(name, i + name.size()))
        ++count;
    return count;
}
void storage() {
    section = "lens documents";
    for (auto d : dimensions)
        check(lens(defaultCamera(d), 0, 5), "default camera is sharp");
    const auto legacy = parseScene(R"({"version":1,"entities":[],"dimension":"2.5D",
        "keys":[{"time":0},{"time":1,"camera":{"fov":64,"span":21,"view":"isometric"}}]})");
    check(lens(legacy.camera, 0, 5) && lens(legacy.keys.at(0).camera, 0, 5) &&
              lens(legacy.keys.at(1).camera, 0, 5) && !hasAperture(legacy),
          "old root and keys default independently");
    const auto oldDisk = sceneDocument(Scene(legacy));
    check(oldDisk.find("apertureMm") == std::string::npos && oldDisk.find("focusMeters") == std::string::npos,
          "old sharp scenes acquire no new disk fields");

    auto s = parseScene(R"({"version":1,"entities":[],"camera":{"apertureMm":42.25,"focusMeters":2.5},
        "keys":[{"time":0,"camera":{}},{"time":1,"camera":{"apertureMm":80}},
                {"time":2,"camera":{"focusMeters":0.05}},
                {"time":3,"camera":{"apertureMm":250,"focusMeters":3500,"view":"isometric"},"cut":true}]})");
    check(lens(s.camera, 42.25f, 2.5f) && lens(s.keys.at(0).camera, 0, 5) &&
              lens(s.keys.at(1).camera, 80, 5) && lens(s.keys.at(2).camera, 0, .05f) &&
              lens(s.keys.at(3).camera, 250, 3500),
          "missing fields do not inherit root lens");
    s.sampleTime = 1.25;
    const auto full = serializeScene(s);
    const auto disk = sceneDocument(Scene(s));
    for (auto name : {R"("apertureMm")", R"("focusMeters")"}) {
        check(occurrences(full, name) == 5, "expanded documents retain every patch path");
        check(occurrences(disk, name) == 3, "compact documents independently omit only default controls");
    }
    for (const auto text : {&disk, &full}) {
        auto copy = parseScene(*text);
        check(copy.sampleTime == 0 && serializeScene(copy) == full && sceneDocument(Scene(copy)) == disk,
              "full and compact documents preserve values, cut flags and dormant settings");
    }
    check(sceneDocument(Scene(s), disk.size()) == disk, "exact compact byte limit");
    rejects([&] { (void)sceneDocument(Scene(s), disk.size() - 1); }, "short compact byte budget");
    check(serializeScene(s) == full && s.sampleTime == 1.25,
          "storage probes preserve authored scene and transient clock");
}

void validation() {
    section = "lens bounds";
    constexpr auto inf = std::numeric_limits<float>::infinity();
    constexpr auto nan = std::numeric_limits<float>::quiet_NaN();
    for (bool keyed : {false, true}) {
        Scene s;
        s.dimension = Flat;
        s.keys = {{0, pose(0, 5)}, {2, pose(0, 5, Isometric)}};
        Camera& edited = keyed ? s.keys.back().camera : s.camera;
        for (float d : {0.f, 250.f})
            for (float f : {.05f, 3500.f}) {
                edited = pose(d, f, TopDown);
                validate(s);
                const auto copy = parseScene(sceneDocument(Scene(s)));
                check(lens(keyed ? copy.keys.back().camera : copy.camera, d, f),
                      "dormant limits survive compact storage");
            }
        for (float d : {std::nextafter(0.f, -1.f), std::nextafter(250.f, inf), inf, -inf, nan}) {
            edited = pose(d, 1, TopDown);
            rejects([&] { validate(s); }, "invalid aperture even in a dormant pose");
        }
        for (float f : {0.f, std::nextafter(.05f, 0.f), std::nextafter(3500.f, inf), inf, -inf, nan}) {
            edited = pose(0, f, TopDown);
            rejects([&] { validate(s); }, "invalid focus even at zero aperture");
        }
        const auto document = [&](std::string field) {
            const std::string camera = R"("camera":{)" + field + "}";
            return R"({"version":1,"entities":[],)" + (keyed ? R"("keys":[{)" + camera + "}]" : camera) + "}";
        };
        const auto valid = parseScene(document(R"("apertureMm":2,"focusMeters":3)"));
        check(lens(keyed ? valid.keys.at(0).camera : valid.camera, 2, 3),
              "valid control for each JSON location");
        // These near-boundary decimals round to valid floats. The input
        // document still lies outside the permitted physical interval.
        for (const auto bad :
             {R"("apertureMm":-1e-50)", R"("apertureMm":250.00000001)", R"("apertureMm":"20")",
              R"("apertureMm":true)", R"("apertureMm":null)", R"("apertureMM":0)",
              R"("focusMeters":0.04999999999)", R"("focusMeters":3500.000001)", R"("focusMeters":false)",
              R"("focusMeters":[])", R"("focusMeters":"2")", R"("lensSamples":8)"})
            rejects([&] { (void)parseScene(document(bad)); }, "invalid JSON camera field");
    }
}

void interpolation() {
    section = "recorded controls";
    for (auto dim : dimensions)
        for (auto view : views) {
            Scene s;
            s.dimension = dim;
            s.camera = pose(87, 15);
            setKey(s, 6, pose(12, 25, view), true);
            setKey(s, 2, pose(0, 1, view));
            setKey(s, 6, pose(128, 33, view));
            validate(s);
            check(s.keys.size() == 2 && !s.keys.back().cut, "replacing a key updates controls and its cut");
            const auto before = serializeScene(s);
            // A quarter-step on this four-second interval has weight 5/32.
            // The physical controls interpolate in mm and m, including at D=0.
            for (auto [time, diameter, focus] :
                 {std::array{0, 0, 1}, std::array{2, 0, 1}, std::array{3, 20, 6}, std::array{4, 64, 17},
                  std::array{5, 108, 28}, std::array{6, 128, 33}, std::array{8, 128, 33}}) {
                const auto c = sampleCamera(s, time);
                check(c.view == view && lens(c, float(diameter), float(focus)),
                      "smoothstep in physical units");
                check(lens(effectiveCamera(dim, c), float(diameter), float(focus)),
                      "projection preserves latent values");
            }
            check(serializeScene(s) == before,
                  "camera sampling leaves both keyframes and scene camera intact");
            s.keys.front().camera.position = {-1, 0, 0};
            s.keys.back().camera.position = {1, 0, 0};
            const auto guarded = sampleCamera(s, 4);
            check(validCameraDirection(guarded) && lens(guarded, 64, 17),
                  "guarding a zero orbit preserves the lens");
        }
}

bool admits(const Scene& s, Shutter config) {
    try {
        (void)ShutterPlan(s, 24, config);
        return true;
    } catch (const std::invalid_argument&) {
        return false;
    }
}

void projection() {
    section = "projection and overrides";
    for (auto dim : dimensions)
        for (auto view : views) {
            Scene s;
            s.dimension = dim;
            s.camera = pose(84, 8, view);
            // A stored top-down view is dormant in 2.5D. Its actual camera
            // uses free perspective, while 2D uses orthographic in all cases.
            const bool active = (dim == Space && view == Free) || (dim == Layered && view != Isometric);
            check(usesAperture(dim, s.camera) == active && hasAperture(s) == active,
                  "unkeyed aperture follows active projection");
            check(admits(s, {32, 180, 64}) == !active, "orthographic unkeyed budget");
            s.keys = {{1, pose(0, 5, view)}};
            check(!hasAperture(s) && admits(s, {32, 180, 64}),
                  "a recorded sharp track replaces the active scene camera");
            s.camera = pose(0, 5);
            s.keys.push_back({s.duration, pose(15, 1, view), true});
            check(hasAperture(s) == active && admits(s, {32, 180, 64}) == !active,
                  "even a final incoming cut counts for the whole shot");
        }

    Scene s;
    s.camera = pose(55, 6);
    s.keys = {{0, pose(0, 10)},
              {1, pose(18, 3, Isometric)},
              {2, pose(34, 11, Isometric)},
              {3, pose(4, 2, TopDown), true}};
    // A positive diameter and perspective must occur on the same key.
    check(!hasAperture(s) && admits(s, {32, 180, 64}), "positive diameter exclusively on orthographic keys");
    const auto original = serializeScene(s);
    overrideView(s, Free);
    check(hasAperture(s) && !admits(s, {32, 180, 64}), "free override activates recorded diameters");
    check(lens(s.camera, 55, 6) && !s.keys[0].cut && s.keys[1].cut && !s.keys[2].cut && s.keys[3].cut,
          "view override retains former and explicit cuts");
    check(lens(sampleCamera(s, std::nextafter(1., 0.)), 0, 10) && lens(sampleCamera(s, 1), 18, 3) &&
              lens(sampleCamera(s, 1.5), 26, 7) && lens(sampleCamera(s, 3), 4, 2),
          "override preserves lens values across cuts and smooth spans");
    overrideView(s, TopDown);
    check(!hasAperture(s) && admits(s, {32, 180, 64}) && lens(sampleCamera(s, 1.5), 26, 7),
          "fixed view suppresses the cost and keeps the controls");

    s = parseScene(original);
    s.keys.back().camera.position = {0, 4, 0};
    validate(s);
    const auto before = serializeScene(s);
    rejects([&] { overrideView(s, Free); }, "a vertical last orbit prevents a free override");
    check(serializeScene(s) == before, "failed override does not partially update earlier keys or cut flags");
}

void budget() {
    section = "effective view budget";
    check(maxExposureViews == 256 && Shutter{}.lensSamples == 8 && Exposure{}.lensSamples == 8 &&
              ShutterPlan{}.at(0).lensSamples == 8,
          "default exposure controls");
    Scene sharp, fixed, active;
    fixed.camera = pose(250, 1, Isometric);
    active.camera = pose(250, 1);
    const auto before = serializeScene(active);
    int accepted = 0, rejected = 0;
    for (int temporal = 1; temporal <= 32; ++temporal)
        for (int pupil = 2; pupil <= 64; ++pupil) {
            const Shutter shutter{temporal, 360, pupil};
            const bool allowed = admits(active, shutter);
            check(allowed == (temporal * pupil <= 256), "product of independent sample counts");
            if (allowed) {
                ++accepted;
                const auto exposure = ShutterPlan(active, 24, shutter).at(1);
                check(exposure.count == temporal && exposure.lensSamples == pupil,
                      "accepted counts not truncated");
            } else
                ++rejected;
            const auto closed = ShutterPlan(active, 24, {temporal, 0, pupil}).at(1. / 24);
            check(closed.count == 1 && closed.times[0] == 1. / 24 && closed.lensSamples == pupil,
                  "zero angle removes temporal repeats and retains pupil samples");
            for (auto scene : {&sharp, &fixed}) {
                const auto e = ShutterPlan(*scene, 24, shutter).at(1);
                check(e.count == temporal && e.lensSamples == pupil,
                      "sharp or orthographic retains exact requested metadata");
            }
        }
    for (const auto scene : {&sharp, &fixed, &active})
        for (auto angle : {0., 360.})
            for (int invalid : {-1, 0, 1, 65, std::numeric_limits<int>::max()})
                check(!admits(*scene, {32, angle, invalid}), "invalid pupil count rejected even when unused");
    // If the computed half width underflows, every exposure is a single
    // instant. Otherwise the plan must allow for a full frame somewhere.
    const double tiny = std::numeric_limits<double>::denorm_min();
    const auto collapsed = ShutterPlan(active, 240, {32, tiny, 64}).at(0);
    check(collapsed.count == 1 && collapsed.times[0] == 0 && collapsed.lensSamples == 64,
          "underflowed angle is closed");
    check(!admits(active, {32, 0x1p-90, 64}),
          "local rounding of the exposure interval cannot waive the shot budget");
    const auto rounded = ShutterPlan(active, 24, {32, 0x1p-90, 8}).at(1);
    check(rounded.count == 1 && rounded.times[0] == 1 && rounded.lensSamples == 8,
          "metadata at a locally collapsed interval");
    check(serializeScene(active) == before, "valid and rejected plans leave the authored camera untouched");
    std::cout << accepted << " active products within 256 views and " << rejected << " over budget\n";
}

void boundaries() {
    section = "sub-frame camera cuts";
    // The second shot lasts exactly one binary32 ULP at 1 second. The
    // opening is an explicit lens cut, the closing is a change of view.
    Scene s;
    s.duration = 2;
    s.sampleTime = 17;
    const float edge = std::nextafter(1.f, 2.f);
    s.keys = {{0, pose(0, 1)},
              {1, pose(128, 4), true},
              {edge, pose(160, 6, Isometric)},
              {1.5f, pose(0, 8)},
              {2, pose(250, .05f), true}};
    validate(s);
    const auto original = serializeScene(s);
    const ShutterPlan plan(s, 2, {4, 360, 64});
    const ShutterPlan closed(s, 2, {32, 0, 51});
    const std::array<double, 7> times{
        std::nextafter(1., 0.), 1., std::nextafter(double(edge), 0.), edge, std::nextafter(1.5, 0.), 1.5, 2.};
    constexpr std::array owner{0, 1, 1, 2, 2, 3, 4};
    for (std::size_t j = 0; j < times.size(); ++j) {
        const auto& shot = s.keys[owner[j]];
        const auto held = [&](double t) {
            const auto c = sampleCamera(s, t);
            return lens(c, shot.camera.apertureMm, shot.camera.focusMeters) && c.view == shot.camera.view;
        };
        const auto e = plan.at(times[j]);
        const int count = times[j] == 2 ? 1 : 4;
        check(e.count == count && e.lensSamples == 64, "correct time count and pupil metadata at a cut");
        check(held(times[j]), "incoming lens owns its exact cut");
        for (int i = 0; i < count; ++i)
            check(held(e.times[i]), "no temporal view crosses a lens or projection cut");
        const auto instant = closed.at(times[j]);
        check(instant.count == 1 && instant.times[0] == times[j] && instant.lensSamples == 51,
              "closed shutter preserves exact nominal time at either cut neighbor");
    }
    const auto narrow = plan.at(1);
    for (int i = 0; i < 4; ++i)
        check(narrow.times[i] == 1 + (2 * i + 1) * 0x1p-26, "renormalized midpoints in a one-ULP-wide shot");
    check(serializeScene(s) == original && s.sampleTime == 17,
          "nonmonotone schedule reads leave author data unchanged");
    s.keys.clear();
    s.duration = .25f;
    const auto repeat = plan.at(1);
    check(repeat.count == 4 && repeat.lensSamples == 64 &&
              std::equal(narrow.times.begin(), narrow.times.begin() + 4, repeat.times.begin()),
          "plan retains its own cuts and duration after an edit");
    const ShutterPlan rebuilt(s, 2, {4, 360, 64});
    rejects<std::invalid_argument>([&] { (void)rebuilt.at(1); }, "new plan adopts edited duration");
}

void mixedExposure() {
    section = "mixed exposure";
    Scene s;
    s.duration = 1;
    s.keys = {{0, pose(0, 1)}, {.5f, pose(0, 1)}, {1, pose(128, 33)}};
    auto& object = s.entities.emplace_back();
    object.id = 1;
    object.enabled = false;
    object.keys = {{0, {}}, {.5f, {3, 0, 0}, {}, {1, 1, 1}, true}};
    validate(s);
    // Without the transform cut, a full shutter has midpoints at odd
    // eighths. Both halves carry equal time despite unequal pupil costs.
    constexpr Shutter shutter{4, 360, 64};
    const auto e = ShutterPlan(s, 1, shutter).at(.5);
    check(e.count == 4 && e.lensSamples == 64, "four times at the exact view budget");
    constexpr std::array diameter{0.f, 0.f, 20.f, 108.f};
    constexpr std::array focus{1.f, 1.f, 6.f, 28.f};
    // With a 1000 px focal length and an axial point at 2 m the
    // continuous blur in pixels is diameter_mm * |1/2 - 1/focus_m|.
    constexpr std::array pixels{0., 0., 20. / 3, 351. / 7};
    int viewsUsed = 0;
    double sharpWeight = 0, openWeight = 0, meanDiameter = 0;
    for (int j = 0; j < 4; ++j) {
        const double t = e.times[j];
        const auto c = sampleCamera(s, t);
        check(t == (2 * j + 1) / 8. && lens(c, diameter[j], focus[j]),
              "pupil and focus evaluated at each midpoint");
        const Lens pupil{e.lensSamples, c.apertureMm, c.focusMeters};
        const auto pattern = sampleLens(pupil, 1, 1, j, 4);
        check(pattern.count == (j < 2 ? 1 : 64) && usesAperture(s.dimension, c) == (j >= 2),
              "sharp times reduce to one view");
        check(std::abs(blurDiameter(pupil, 2, 1, 2000) - pixels[j]) < 1e-12,
              "physical blur support at scheduled time");
        viewsUsed += pattern.count;
        // Reference weights for a consumer. This does not exercise the
        // renderer's color accumulation, normalization or occlusion.
        const double weight = 1. / (e.count * pattern.count);
        for (int i = 0; i < pattern.count; ++i) {
            (j < 2 ? sharpWeight : openWeight) += weight;
            meanDiameter += weight * c.apertureMm;
        }
    }
    check(viewsUsed == 130 && sharpWeight == .5 && openWeight == .5 && meanDiameter == 32,
          "130 reference views preserve equal time on sharp and open halves");
    std::cout << viewsUsed << " reference views and " << sharpWeight << " sharp exposure weight\n";

    object.enabled = true;
    const ShutterPlan split(s, 1, shutter);
    for (bool incoming : {false, true}) {
        const auto exposure = split.at(incoming ? .5 : std::nextafter(.5, 0.));
        check(exposure.count == 4 && exposure.lensSamples == 64, "object cut keeps planned quadrature");
        for (int i = 0; i < 4; ++i) {
            const auto t = exposure.times[i];
            check((incoming ? t > .5 : t < .5) && usesAperture(s.dimension, sampleCamera(s, t)) == incoming,
                  "visible transform cut keeps sharp and open halves separate");
        }
    }
}
} // namespace

int main() {
    try {
        storage();
        validation();
        interpolation();
        projection();
        budget();
        boundaries();
        mixedExposure();
    } catch (const std::exception& e) {
        ++failures;
        std::cerr << "FAIL " << section << " raised " << e.what() << '\n';
    }
    std::cout << checks << " lens camera QA checks and " << failures << " failures\n";
    return failures != 0;
}
