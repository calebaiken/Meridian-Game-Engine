// Independent camera geometry, storage and simulation checks. No graphics device.
#include "engine/camera.hpp"
#include "engine/playback.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace {
using namespace meridian;
using enum CameraView;
using enum Dimension;
constexpr std::array dimensions{Flat, Layered, Space};
constexpr std::array modes{Free, Isometric, TopDown};
int checks = 0, failures = 0;
std::string_view context;

void check(bool ok, std::string_view why) {
    ++checks;
    if (!ok && ++failures <= 20)
        std::cerr << "FAIL " << context << " " << why << '\n';
}
template <class Function> void rejects(Function f, std::string_view why) {
    try {
        f();
        check(false, why);
    } catch (const std::runtime_error&) {
        check(true, why);
    }
}

Camera lens(CameraView view) {
    return {{4, 2, -9}, {1, -2, 3}, 37, 12, view}; // offset (3,4,-12), length 13
}
bool same(const Camera& a, const Camera& b) {
    return a.view == b.view && a.target == b.target && a.position == b.position && a.fov == b.fov &&
           a.span == b.span;
}

using V = std::array<double, 3>;
V xyz(Vec3 a) {
    return {a.x, a.y, a.z};
}
V cross(V a, V b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
double dot(V a, V b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
V unit(V v) {
    const double length = std::sqrt(dot(v, v));
    return {v[0] / length, v[1] / length, v[2] / length};
}
double distance(Vec3 a, Vec3 b) {
    return std::hypot(double(a.x) - b.x, double(a.y) - b.y, double(a.z) - b.z);
}
bool close(V a, V b) {
    for (int i = 0; i < 3; ++i)
        if (!(std::abs(a[i] - b[i]) <= 2e-7))
            return false;
    return true;
}

void checkEye(Dimension dim, const Camera& source, V referenceForward) {
    const auto before = source;
    const auto eye = effectiveCamera(dim, source);
    const double radius = distance(before.position, before.target);
    check(same(before, source) && eye.target == before.target && eye.fov == before.fov &&
              eye.span == before.span,
          "stored offset, target and lens untouched");
    for (int i = 0; i < 3; ++i) {
        const double t = before.target[i];
        const double want = t - referenceForward[i] * radius;
        const double bound = 4 * std::numeric_limits<float>::epsilon() * std::max(std::abs(t), radius);
        check(std::abs(eye.position[i] - want) <= bound, "oriented eye within float storage error");
    }
}

void geometry() {
    context = "projection geometry";
    const double a = 1 / std::sqrt(2.), b = 1 / std::sqrt(6.), c = 1 / std::sqrt(3.);
    const V spaceIso{-c, -c, c}, layeredIso{c, c, c}, overhead{0, -1, 0};
    // Closed-form left-handed bases. Project a world-space displacement
    // (2,-1,3) into the 1920 by 1080 image at 12 m vertical span.
    struct Reference {
        Dimension dim;
        CameraView view;
        Vec3 up;
        V right, screenUp, forward;
        double dx, dy;
    };
    const std::array<Reference, 3> refs{
        {{Space, Isometric, {0, 1, 0}, {a, 0, a}, {-b, 2 * b, b}, spaceIso, 450 * a, 90 * b},
         {Layered, Isometric, {0, 0, -1}, {a, -a, 0}, {b, b, -2 * b}, layeredIso, 270 * a, 450 * b},
         {Space, TopDown, {0, 0, 1}, {1, 0, 0}, {0, 0, 1}, overhead, 180, -270}}};
    // The same threshold must guard a dormant named orbit and Free validity.
    // Only the horizontal offset changes. Elevation alone never switches axes.
    for (float dy : {-2.f, 2.f}) {
        for (float dx : {0.f, .000003f, .0001f, std::nextafter(.0001f, 1.f), .044f, .045f}) {
            Camera orbit{{dx, dy, 0}, {}, 60, 10, TopDown};
            const auto up = cameraUp(Layered, orbit);
            check(cameraUp(Space, orbit) == Vec3{0, 0, 1}, "top-down reference changed");
            orbit.view = Free;
            check(up == (validCameraDirection(orbit) ? Vec3{0, 1, 0} : Vec3{0, 0, 1}),
                  "dormant reference disagrees with the Free orbit boundary");
            if (validCameraDirection(orbit))
                check(cameraUp(Space, orbit) == Vec3{0, 1, 0}, "steep camera rolls");
        }
    }
    for (auto dim : dimensions)
        check(fixedForward(dim, Free) == Vec3{}, "free camera uses stored look direction");
    for (auto dim : dimensions)
        for (auto view : modes) {
            const Camera source = lens(view);
            const auto supported = view == Free || dim == Space || (dim == Layered && view == Isometric);
            const auto active = supported ? view : Free;
            check(supportsView(dim, view) == supported && activeView(dim, source) == active,
                  "dimension-specific view support");
            check(usesOrthographic(dim, source) == (dim == Flat || active != Free), "projection type");
            if (active == Free)
                check(effectiveCamera(dim, source).position == source.position && same(source, lens(view)),
                      "unused override preserves stored position");
        }
    for (const auto& ref : refs) {
        auto camera = lens(ref.view);
        const auto forward = xyz(fixedForward(ref.dim, ref.view));
        const auto axis = fixedUp(ref.dim, ref.view);
        const auto right = unit(cross(xyz(axis), forward));
        const auto up = unit(cross(forward, right));
        check(axis == ref.up && close(forward, ref.forward) && close(right, ref.right) &&
                  close(up, ref.screenUp),
              "signed left-handed projection axes");
        if (ref.view == Isometric)
            for (int i = 0; i < 3; ++i)
                check(std::abs(std::hypot(right[i], up[i]) - std::sqrt(2. / 3)) < 2e-7,
                      "equal foreshortening for every unit axis");
        const V point{2, -1, 3};
        const double scale = 1080. / effectiveCamera(ref.dim, camera).span;
        if (ref.dim == Layered) {
            // Keep the XY diamond fixed while bringing negative Z upward
            // and toward the eye. Test both diagonals and each basis axis.
            for (const V tile : {V{1, 0, 0}, V{0, 1, 0}, V{1, 1, 0}, V{1, -1, 0}}) {
                check(std::abs(dot(tile, right) - (tile[0] - tile[1]) * a) < 2e-7 &&
                          std::abs(dot(tile, up) - (tile[0] + tile[1]) * b) < 2e-7,
                      "XY diamond preserves the original signed displacements");
            }
            const V toward{0, 0, -1};
            const double rise = scale * dot(toward, up);
            const double approach = -dot(toward, forward);
            check(dot(toward, right) == 0 && std::abs(rise - 180 * b) < .0001 &&
                      std::abs(approach - c) < 2e-7,
                  "one metre toward negative Z rises on screen and reduces axial depth");
            std::cout << "Layered foreground rise " << rise << " px, depth decrease " << approach << " m\n";
        }
        const double dx = scale * dot(right, point), dy = -scale * dot(up, point);
        check(std::abs(dx - ref.dx) < .0001 && std::abs(dy - ref.dy) < .0001, "signed screen displacement");
        std::cout << "Reference projection offset " << dx << " " << dy << " px\n";
        checkEye(ref.dim, camera, ref.forward);
        for (auto position :
             {Vec3{1, 11, 3}, Vec3{1, -15, 3}, Vec3{1, -2, 3.001f}, Vec3{75123, -23067, 19382}}) {
            camera.position = position;
            camera.fov = 145;
            checkEye(ref.dim, camera, ref.forward);
        }
    }
    // A 1 mm horizontal free offset disappears if redirected onto a Y
    // component with 62.5 mm float spacing. Keep a distinguishable eye.
    Scene s;
    s.camera = {{.001f, 1000000, 0}, {0, 1000000, 0}, 40, 12, TopDown};
    validate(s);
    const auto view = effectiveCamera(Space, s.camera);
    check(view.position == Vec3{0, std::nextafter(1000000.f, 2000000.f), 0} &&
              view.target == s.camera.target && fixedForward(Space, TopDown) == Vec3{0, -1, 0},
          "outward representable eye when normal rounding collapses the view");
    check(s.camera.position.x == .001f && s.camera.position.y == 1000000,
          "authored millimetre offset survives");
}

void smooth() {
    context = "continuous camera tracks";
    for (auto view : modes) {
        Scene s;
        const Camera a = lens(view);
        const Camera b{{4, 66, 55}, {33, 30, 35}, 69, 44, view};
        s.keys = {{1, a}, {3, b}};
        validate(s);
        // One quarter of the interval gives the cubic weight 5/32.
        const Camera want{{4, 12, 1}, {6, 3, 8}, 42, 17, view};
        const auto at = sampleCamera(s, 1.5);
        check(same(at, want), "interpolate authored offsets, target and both lens controls");
        check(same(sampleCamera(s, 0), a) && same(sampleCamera(s, 4), b), "hold outside track");
        if (view != Free) {
            const auto eye = effectiveCamera(Space, at);
            check(std::abs(distance(eye.position, eye.target) - std::sqrt(134.)) < 2e-6,
                  "project the interpolated offset at its own radius");
        }
        s.keys[1].cut = true;
        check(same(sampleCamera(s, std::nextafter(3., 0.)), a) && same(sampleCamera(s, 3.), b),
              "explicit cut between equal views");
        Scene forced = s;
        forced.keys.push_back({5, a});
        overrideView(forced, Isometric);
        auto expected = want;
        expected.view = Isometric;
        check(forced.keys[1].cut && !forced.keys[2].cut && same(sampleCamera(forced, 4.5), expected),
              "an override keeps explicit cuts and smooth spans distinct");

        // Opposing offsets meet at zero. The stored keys must survive the
        // interpolation guard and the sampled camera must remain usable.
        s.keys = {{0, {{-3, 0, 0}, {}, 45, 9, view}}, {2, {{3, 0, 0}, {}, 45, 9, view}}};
        s.camera = sampleCamera(s, 1);
        validate(s);
        check(distance(s.camera.position, s.camera.target) > .0001 &&
                  s.keys.front().camera.position.x == -3 && s.keys.back().camera.position.x == 3,
              "zero-radius crossing guarded without rewriting authored poses");
        if (view != Free) {
            s.keys[0].camera.position.y = s.keys[1].camera.position.y = 7;
            const auto vertical = sampleCamera(s, 1.);
            check(vertical.position == Vec3{0, 7, 0} && vertical.view == view,
                  "valid fixed vertical offset remains unperturbed");
            // Both endpoints are valid. Multiplication by powers of two is
            // exact, so the midpoint lands on the rejected distance itself.
            constexpr float limit = .0001f;
            s.keys[0].camera.position = {4 * limit, 0, 0};
            s.keys[1].camera.position = {-2 * limit, 0, 0};
            validate(s);
            s.camera = sampleCamera(s, 1.);
            check(distance(s.camera.position, s.camera.target) > limit && s.camera.view == view,
                  "sample at exact separation threshold remains valid");
            validate(s);
        }
    }
}

Scene cuts(Dimension dim) {
    Scene s;
    s.dimension = dim;
    s.duration = 1;
    s.sampleTime = 55;
    const float first = .1f, second = std::nextafter(first, 1.f);
    auto a = lens(Free), b = lens(Isometric), c = lens(TopDown);
    b.position.x = 52;
    b.target.y = 7;
    b.fov = 72;
    c.position.y = -44;
    c.target.z = 6;
    c.span = 36;
    s.keys = {{0, a}, {first, b}, {second, c}, {1, a}};
    Entity e;
    e.id = 1;
    e.position.x = -1;
    e.keys = {{0, {1, 0, 0}}, {second, {41, 0, 0}, {}, {1, 1, 1}, true}};
    s.entities.push_back(e);
    return s;
}

void transitions() {
    context = "adjacent view changes";
    for (auto dim : dimensions) {
        const Scene s = cuts(dim);
        validate(s);
        const double a = s.keys[1].time, b = s.keys[2].time;
        const std::array<double, 11> times{b,
                                           std::nextafter(a, 0.),
                                           a,
                                           std::nextafter(b, a),
                                           .1,
                                           std::nextafter(b, 1.),
                                           1,
                                           std::nextafter(1., 0.),
                                           std::nextafter(a, b),
                                           0,
                                           (a + b) / 2};
        const std::array<int, 11> owner{2, 0, 1, 1, 0, 2, 3, 2, 1, 0, 1};
        Playback p(s, PlaybackMode::Sequence);
        for (std::size_t i = 0; i < times.size(); ++i) {
            const auto& want = s.keys[owner[i]].camera;
            const auto t = times[i];
            p.seek(t);
            check(same(sampleCamera(s, t), want) && same(p.scene().camera, want),
                  "earlier stored pose until the exact incoming key");
            check(p.time() == t && p.scene().entities[0].position.x == (t < b ? 1.f : 41.f) &&
                      p.runtime().ticks() == 0,
                  "transform cut and sequence clock remain independent");
        }
        check(s.sampleTime == 55 && s.entities.front().position.x == -1, "authored state remains untouched");
        Scene copy = s;
        const auto old = serializeScene(copy);
        if (dim != Space) {
            rejects([&] { overrideView(copy, TopDown); }, "unsupported override");
            check(serializeScene(copy) == old, "unsupported override leaves every key intact");
        }
        const auto forced = dim == Flat ? Free : Isometric;
        overrideView(copy, forced);
        validate(copy);
        check(copy.camera.view == forced && !copy.keys[0].cut && copy.keys[1].cut && copy.keys[2].cut &&
                  copy.keys[3].cut,
              "override preserves all former view boundaries");
        for (std::size_t i = 0; i < times.size(); ++i) {
            auto want = s.keys[owner[i]].camera;
            want.view = forced;
            check(same(sampleCamera(copy, times[i]), want),
                  "override retains stored lens and offset at cuts");
        }
    }
}

void validation() {
    context = "camera records";
    const auto literal = parseScene(R"({
      "version":1,"dimension":"2D","camera":{"view":"topDown","position":[0,5,0]},
      "keys":[{"time":0,"camera":{"view":"isometric","position":[0,-3,0]}},
              {"time":0.5,"camera":{"view":"free"}},{"time":1,"camera":{}}],
      "entities":[]
    })");
    check(literal.camera.view == TopDown && literal.keys[0].camera.view == Isometric &&
              literal.keys[1].camera.view == Free && literal.keys[2].camera.view == Free,
          "stored views survive a dimension that ignores them");
    const auto legacy = parseScene(R"({"version":1,"entities":[]})");
    check(legacy.camera.view == Free && same(legacy.camera, defaultCamera(Space)), "legacy camera defaults");
    constexpr std::array<std::string_view, 3> names{"free", "isometric", "topDown"};
    for (std::size_t i = 0; i < names.size(); ++i)
        check(parseView(names[i]) == modes[i] && viewName(modes[i]) == names[i], "canonical override name");
    rejects([] { (void)parseView("topdown"); }, "case-sensitive override name");
    rejects([] { (void)viewName(CameraView(-1)); }, "unknown view name");
    for (auto dim : dimensions) {
        auto s = cuts(dim);
        s.camera = literal.camera;
        const auto full = serializeScene(s);
        const auto compact = sceneDocument(Scene(s));
        for (const auto& text : {&full, &compact}) {
            const auto result = parseScene(*text);
            check(serializeScene(result) == full && result.keys.size() == s.keys.size(),
                  "full and compact round trips preserve adjacent key times and stored cameras");
        }
        s.camera.view = CameraView(91);
        rejects([&] { validate(s); }, "unknown native root view");
        s.camera = lens(Isometric);
        s.keys.back().camera.view = CameraView(-1);
        rejects([&] { validate(s); }, "unknown native key view");
    }
    for (const std::string token : {R"("iso")", R"("topdown")", R"("TopDown")", R"("free ")",
                                    R"("isometric\u0000")", R"("")", "1", "true", "null", "[]", "{}"}) {
        const std::string prefix = R"({"version":1,"entities":[],)";
        const std::string value = R"("camera":{"view":)" + token + "}";
        rejects([&] { (void)parseScene(prefix + value + "}"); }, "invalid root view");
        rejects([&] { (void)parseScene(prefix + R"("keys":[{)" + value + "}]}"); }, "invalid key view");
    }
    for (auto view : modes) {
        Scene s;
        s.camera = {{0, 3, 0}, {}, 45, 9, view};
        if (view == Free)
            rejects([&] { validate(s); }, "vertical free camera");
        else
            validate(s);
        s.camera.position = {};
        rejects([&] { validate(s); }, "coincident camera");
        s.camera.position.x = .0001f;
        rejects([&] { validate(s); }, "exact separation threshold");
        s.camera.position.x = std::nextafter(.0001f, 1.f);
        validate(s);
    }

    for (bool root : {false, true}) {
        Scene s = cuts(Space);
        s.camera.view = Isometric;
        auto& bad = root ? s.camera : s.keys.back().camera;
        bad.view = TopDown;
        bad.position = {bad.target.x, bad.target.y + 2, bad.target.z};
        const auto original = serializeScene(s);
        rejects([&] { overrideView(s, Free); }, "cannot restore a vertical free orbit");
        check(serializeScene(s) == original,
              "rejected root or last key leaves all poses, views and cuts intact");
    }
}

void indexOrder() {
    context = "large camera track";
    Scene s;
    s.duration = 2048;
    constexpr unsigned count = 16384;
    s.keys.reserve(count);
    for (unsigned i = 0; i < count; ++i) {
        Camera c = lens(modes[i % 3]);
        c.position.x = float(i);
        s.keys.push_back({float(i) / 8, c});
    }
    validate(s);
    unsigned matches = 0;
    for (unsigned j = 0; j < count; ++j) {
        const auto i = (j * 5051u) % count;
        const double t = i / 8.;
        const auto at = sampleCamera(s, t);
        const auto prior = sampleCamera(s, std::nextafter(t, -1.));
        const auto again = sampleCamera(s, t);
        matches += same(at, s.keys[i].camera) && same(prior, s.keys[i ? i - 1 : 0].camera) && same(at, again);
    }
    check(matches == count, "scrambled repeat and predecessor reads across an entire large track");
    std::cout << "Exact lookup triples " << matches << "/" << count << '\n';
}

void simulation() {
    context = "view-independent simulation";
    unsigned matched = 0;
    for (auto dim : dimensions) {
        Scene source;
        source.dimension = dim;
        source.camera = lens(Free);
        source.physics.gravity = {0, -2, 0};
        source.physics.damping = 0;
        source.physics.hz = 8;
        Entity body;
        body.id = 1;
        body.body = Body::Dynamic;
        body.size = {2, 2, 2};
        body.position.z = 7;
        body.velocity = {2, 1, .5f};
        Entity sensor;
        sensor.id = 2;
        sensor.sensor = true;
        sensor.body = Body::Static;
        sensor.position = {2.125f, 0, 7};
        sensor.size = {1, 20, 8};
        source.entities = {body, sensor};
        for (auto view : {Isometric, TopDown}) {
            Scene keyed = source;
            keyed.camera.view = view;
            keyed.keys = cuts(dim).keys;
            Playback baseline(source, PlaybackMode::Simulation);
            Playback trial(keyed, PlaybackMode::Simulation);
            for (int n = 1; n <= 16; ++n) {
                baseline.advance(.125);
                trial.advance(.125);
                const auto& control = baseline.scene().entities[0];
                const auto& observed = trial.scene().entities[0];
                const Vec3 pos{n / 4.f, n / 8.f - n * (n + 1) / 64.f, 7 + (dim == Space ? n / 16.f : 0.f)};
                const Vec3 velocity{2, 1 - n / 4.f, .5f};
                const std::size_t pairs = (n >= 3 && n <= 14) ? 1 : 0;
                const bool agrees =
                    control.position == pos && observed.position == pos && observed.velocity == velocity &&
                    control.velocity == velocity && baseline.runtime().sensorCount() == pairs &&
                    trial.runtime().sensorCount() == pairs && trial.time() == n / 8. &&
                    trial.scene().sampleTime == trial.time() && same(trial.scene().camera, keyed.camera);
                check(agrees, "analytic trajectory, sensor passage, clock and unkeyed simulation pose");
                matched += agrees;
            }
        }
    }
    std::cout << "Matched simulation ticks " << matched << "/96\n";
}
} // namespace

int main() {
    try {
        geometry();
        smooth();
        transitions();
        validation();
        indexOrder();
        simulation();
    } catch (const std::exception& e) {
        ++failures;
        std::cerr << "FAIL " << context << " raised " << e.what() << '\n';
    }
    std::cout << checks << " camera QA checks and " << failures << " failures\n";
    return failures != 0;
}
