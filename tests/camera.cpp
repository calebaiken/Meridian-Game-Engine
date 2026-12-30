#include "engine/camera.hpp"
#include "engine/files.hpp"
#include "engine/scene.hpp"
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
using namespace meridian;
using enum CameraView;
constexpr std::array views{Free, Isometric, TopDown};
constexpr std::array dimensions{Dimension::Flat, Dimension::Layered, Dimension::Space};
int checks = 0;

void check(bool pass, const char* reason) {
    ++checks;
    if (!pass)
        throw std::runtime_error(reason);
}
void reject(auto&& operation, const char* reason) {
    try {
        operation();
    } catch (const std::runtime_error&) {
        ++checks;
        return;
    }
    throw std::runtime_error(reason);
}

bool same(const Camera& a, const Camera& b) {
    return a.position == b.position && a.target == b.target && a.fov == b.fov && a.span == b.span &&
           a.view == b.view;
}
double distance(const Camera& c) {
    return std::hypot(double(c.position.x) - c.target.x, double(c.position.y) - c.target.y,
                      double(c.position.z) - c.target.z);
}
Camera pose(CameraView view) {
    // A 3, 4, 12 offset gives an exact radius of 13 about a non-origin target.
    return {{6, 2, -7}, {3, -2, 5}, 53.25f, 17.5f, view};
}

void isometricBasis(Dimension dim, Vec3 horizontal, Vec3 vertical) {
    // Project the positive world axes onto the left-handed screen basis.
    const auto cross = [](Vec3 a, Vec3 b) {
        return Vec3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
    };
    const auto forward = fixedForward(dim, Isometric);
    auto right = cross(fixedUp(dim, Isometric), forward);
    const float length = std::hypot(right.x, right.y, right.z);
    check(length > 0, "isometric up and forward must span a plane");
    for (int i = 0; i < 3; ++i)
        right[i] /= length;
    const auto up = cross(forward, right);
    for (int i = 0; i < 3; ++i) {
        check(std::abs(right[i] - horizontal[i] / std::sqrt(2.)) < 2e-7, "isometric horizontal projection");
        check(std::abs(up[i] - vertical[i] / std::sqrt(6.)) < 2e-7, "isometric vertical projection");
    }
}

void projections() {
    constexpr std::array<std::array<CameraView, 3>, 3> active{{
        {Free, Free, Free},
        {Free, Isometric, Free},
        {Free, Isometric, TopDown},
    }};
    const double a = 1. / std::sqrt(3.);
    const auto iso = fixedForward(Dimension::Space, Isometric);
    check(std::abs(iso.x + a) < 1e-7 && std::abs(iso.y + a) < 1e-7 && std::abs(iso.z - a) < 1e-7,
          "3D isometric forward must follow the -X, -Y, +Z diagonal");
    const auto layered = fixedForward(Dimension::Layered, Isometric);
    check(std::abs(layered.x - a) < 1e-7 && std::abs(layered.y - a) < 1e-7 && std::abs(layered.z - a) < 1e-7,
          "2.5D isometric forward must follow the +X, +Y, +Z diagonal");
    check(fixedForward(Dimension::Space, TopDown) == Vec3{0, -1, 0} &&
              fixedForward(Dimension::Space, Free) == Vec3{},
          "top-down and free directions");
    check(fixedUp(Dimension::Layered, Isometric) == Vec3{0, 0, -1} &&
              fixedUp(Dimension::Space, Isometric) == Vec3{0, 1, 0} &&
              fixedUp(Dimension::Space, TopDown) == Vec3{0, 0, 1},
          "world up axis must follow the active projection");
    // Foreground -Z rises vertically above the XY diamond in 2.5D. In 3D, +Y rises above XZ.
    isometricBasis(Dimension::Layered, {1, -1, 0}, {1, 1, -2});
    isometricBasis(Dimension::Space, {1, 0, 1}, {-1, 2, 1});
    for (std::size_t i = 0; i < dimensions.size(); ++i) {
        const auto dim = dimensions[i];
        check(defaultCamera(dim).view == Free, "default mode changed on legacy scenes");
        for (std::size_t j = 0; j < views.size(); ++j) {
            auto stored = pose(views[j]);
            const auto expected = active[i][j];
            check(supportsView(dim, stored.view) == (expected == stored.view), "wrong view availability");
            check(activeView(dim, stored) == expected, "unsupported view became active");
            check(usesOrthographic(dim, stored) == (dim == Dimension::Flat || expected != Free),
                  "incorrect projection type");
            const auto c = effectiveCamera(dim, stored);
            check(same(stored, pose(views[j])), "view evaluation changed stored pose");
            check(c.target == stored.target && c.fov == stored.fov && c.span == stored.span &&
                      c.view == stored.view,
                  "view evaluation changed lens, target or stored mode");
            check(std::abs(distance(c) - 13) < 4e-6, "view evaluation changed eye distance");
            if (expected == Free)
                check(same(c, stored), "free or ignored view moved the eye");
            else if (expected == TopDown)
                check(c.position == Vec3{3, 11, 5}, "top-down eye was not exactly above target");
            else {
                const double xy = dim == Dimension::Layered ? -13 * a : 13 * a;
                check(std::abs(c.position.x - (3 + xy)) < 3e-6 && std::abs(c.position.y - (-2 + xy)) < 3e-6 &&
                          std::abs(c.position.z - (5 - 13 * a)) < 3e-6,
                      "isometric eye has incorrect offset or handedness");
            }
            stored.view = Free;
            check(same(effectiveCamera(dim, stored), pose(Free)), "return to free lost original eye");
        }
    }
}

void switching() {
    const double edge = double(.1f); // A stored float is slightly later than 0.1 seconds.
    for (auto dim : dimensions)
        for (auto from : views)
            for (auto to : views) {
                Scene s;
                s.dimension = dim;
                const Camera prior = pose(from);
                const Camera next{{-8, 7, 6}, {1, 2, 3}, 68, 24, to};
                // A stored mode change is a discontinuity even in a dimension
                // that currently ignores one or both fixed views.
                setKey(s, float(edge), next, from == to);
                setKey(s, 0, prior);
                const auto original = serializeScene(s);
                for (double t : {-1., 0., .05, .1, std::nextafter(edge, 0.)})
                    check(same(sampleCamera(s, t), prior), "held pose or cut switched early");
                for (double t : {edge, std::nextafter(edge, 1.), 1.})
                    check(same(sampleCamera(s, t), next), "incoming camera did not own its timestamp");
                check(serializeScene(s) == original, "sampling changed the camera track");
            }

    // Even adjacent authored floats can enclose distinct double samples.
    Scene s;
    s.duration = 3600;
    const float a = std::nextafter(s.duration, 0.f);
    s.keys = {{0, pose(Free)}, {a, pose(Isometric)}, {s.duration, pose(TopDown)}};
    check(same(sampleCamera(s, std::nextafter(double(a), 0.)), pose(Free)) &&
              same(sampleCamera(s, a), pose(Isometric)) &&
              same(sampleCamera(s, std::nextafter(double(s.duration), 0.)), pose(Isometric)) &&
              same(sampleCamera(s, s.duration), pose(TopDown)),
          "adjacent end keys lost their distinct double intervals");
}

void interpolation() {
    for (auto mode : views) {
        Scene s;
        s.camera = pose(mode);
        check(same(sampleCamera(s, .5), s.camera), "unkeyed camera lost its mode");
        setKey(s, 0, {{3, 4, -4}, {0, 0, 0}, 40, 8, mode}, true);
        setKey(s, 4, {{11, 12, 4}, {4, 8, 2}, 80, 24, mode});
        // At t=1 the smoothstep weight is 5/32. An outgoing key's cut
        // cannot suppress interpolation toward the following ordinary key.
        const Camera quarter{{4.25f, 5.25f, -2.75f}, {.625f, 1.25f, .3125f}, 46.25f, 10.5f, mode};
        check(same(sampleCamera(s, 1), quarter), "same-view interpolation changed authored pose or lens");
        check(same(sampleCamera(s, 2), {{7, 8, 0}, {2, 4, 1}, 60, 16, mode}),
              "midpoint lost the view or baked the projected eye into storage");
        const auto invalidTime = std::numeric_limits<double>::quiet_NaN();
        reject([&] { (void)sampleCamera(s, invalidTime); }, "non-finite time accepted");

        s.keys[0].camera.position = {1, 0, 0};
        s.keys[1].camera.position = {-1, 0, 0};
        s.keys[1].camera.target = {};
        s.camera = sampleCamera(s, 2);
        check(s.camera.view == mode && distance(s.camera) > .0001, "interpolated eye collapsed onto target");
        validate(s);
    }
}

void validity() {
    Scene s;
    for (auto mode : views) {
        s.camera = {{}, {}, 50, 10, mode};
        reject([&] { validate(s); }, "coincident camera and target accepted");
        s.camera.position.y = .0001f;
        reject([&] { validate(s); }, "camera distance threshold must be exclusive");
        s.camera.position.y = 6;
        if (mode == Free) {
            reject([&] { validate(s); }, "vertical free camera lost the existing direction guard");
            continue;
        }
        for (auto dim : dimensions) {
            s.dimension = dim;
            validate(s);
            check(distance(effectiveCamera(dim, s.camera)) > 5.99999, "valid vertical offset collapsed");
        }
        setKey(s, 0, s.camera);
        s.camera.position.y = 18;
        setKey(s, 2, s.camera);
        check(same(sampleCamera(s, 1), {{0, 12, 0}, {}, 50, 10, mode}),
              "vertical fixed camera acquired an artificial tilt");
        s.keys.clear();
    }
    s.camera = pose(CameraView(99));
    reject([&] { validate(s); }, "invalid native view accepted");
    s.camera = pose(Free);
    s.keys.push_back({1, pose(CameraView(99))});
    reject([&] { validate(s); }, "invalid key view accepted");
}

void overrides() {
    constexpr std::array names{"free", "isometric", "topDown"};
    for (std::size_t i = 0; i < views.size(); ++i)
        check(parseView(names[i]) == views[i] && viewName(views[i]) == names[i], "public mode spelling");
    for (auto bad : {"", "topdown", "Free", " isometric", "topDown "})
        reject([&] { (void)parseView(bad); }, "ambiguous override token accepted");
    reject([] { (void)viewName(CameraView(-1)); }, "invalid view had a public name");

    Scene seed;
    seed.camera = pose(TopDown);
    constexpr std::array modes{Free, Isometric, Isometric, Isometric, TopDown};
    for (std::size_t i = 0; i < modes.size(); ++i) {
        auto c = pose(modes[i]);
        c.position.x += float(i);
        setKey(seed, float(i), c, i == 3);
    }
    for (auto view : views) {
        auto s = seed;
        overrideView(s, view);
        check(same(s.camera, pose(view)), "override changed the base camera pose");
        for (std::size_t i = 0; i < modes.size(); ++i) {
            auto expected = seed.keys[i].camera;
            expected.view = view;
            check(same(s.keys[i].camera, expected) && s.keys[i].cut == (i == 1 || i == 3 || i == 4),
                  "override changed a pose or lost an implicit or explicit cut");
        }
        check(sampleCamera(s, .5).position.x == 6 && sampleCamera(s, 1.5).position.x == 7.5f &&
                  sampleCamera(s, 2.5).position.x == 8 && sampleCamera(s, 3.5).position.x == 9,
              "override changed the timeline's hold and smooth intervals");
    }
    auto rejectUnchanged = [](Scene& s, CameraView view) {
        const auto original = serializeScene(s);
        reject([&] { overrideView(s, view); }, "invalid override succeeded");
        check(serializeScene(s) == original, "rejected override mutated earlier keys");
    };
    seed.dimension = Dimension::Flat;
    rejectUnchanged(seed, Isometric);
    seed.dimension = Dimension::Layered;
    rejectUnchanged(seed, TopDown);
    seed.dimension = Dimension::Space;
    const Camera vertical{{0, 9, 0}, {}, 60, 10, TopDown};
    seed.keys.back().camera = vertical;
    rejectUnchanged(seed, Free);
    seed.keys.back().camera = pose(TopDown);
    seed.camera = vertical;
    rejectUnchanged(seed, Free);
}

struct SavedScene {
    const fs::path file =
        fs::temp_directory_path() / (L"meridian-camera-Δ-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                                     std::to_wstring(GetTickCount64()) + L".meridian");
    explicit SavedScene(const Scene& s) { saveScene(s, utf8(file.native()), false); }
    ~SavedScene() {
        std::error_code ec;
        fs::remove(file, ec);
    }
};

void documents() {
    const auto legacy = parseScene(R"({"version":1,"entities":[],"dimension":"2D"})");
    check(same(legacy.camera, defaultCamera(Dimension::Flat)), "missing camera default changed");
    const auto partial = parseScene(R"({"version":1,"entities":[],"camera":{"span":9},
                                        "keys":[{"time":1,"camera":{"fov":60}}]})");
    check(partial.camera.view == Free && partial.keys.at(0).camera.view == Free,
          "legacy document did not default to free");
    const auto parsed = parseScene(R"({
        "version":1,"entities":[],"camera":{"view":"topDown"},
        "keys":[{"time":0,"camera":{"view":"isometric"}},
                {"time":1,"camera":{"view":"topDown"}},
                {"time":2,"camera":{"view":"free"}}]
    })");
    check(parsed.camera.view == TopDown && parsed.keys.at(0).camera.view == Isometric &&
              parsed.keys.at(1).camera.view == TopDown && parsed.keys.at(2).camera.view == Free,
          "document camera names mapped to the wrong modes");
    for (auto bad : {R"("topdown")", R"("TopDown")", R"("iso")", R"("")", "null", "1", "false", "[]"}) {
        const std::string prefix = R"({"version":1,"entities":[],)";
        reject([&] { (void)parseScene(prefix + R"("camera":{"view":)" + bad + "}}"); },
               "invalid scene view accepted");
        reject([&] { (void)parseScene(prefix + R"("keys":[{"time":1,"camera":{"view":)" + bad + "}}]}"); },
               "invalid key view accepted");
    }
    Scene s;
    s.dimension = Dimension::Layered;
    s.camera = pose(TopDown); // Valid stored mode even though dormant here.
    setKey(s, 0, pose(Free));
    setKey(s, .1f, pose(Isometric));
    setKey(s, 2, pose(TopDown), true);
    const auto full = serializeScene(s);
    check(serializeScene(parseScene(full)) == full, "expanded camera JSON round trip");
    const SavedScene saved(s);
    const auto path = utf8(saved.file.native());
    const auto restored = loadScene(path);
    check(serializeScene(restored) == full && same(restored.camera, s.camera), "disk camera round trip");
    check(restored.keys.size() == s.keys.size(), "disk camera key count");
    for (std::size_t i = 0; i < s.keys.size(); ++i)
        check(restored.keys[i].time == s.keys[i].time && restored.keys[i].cut == s.keys[i].cut &&
                  same(restored.keys[i].camera, s.keys[i].camera),
              "disk camera key altered stored position, lens or mode");
    check(same(sampleCamera(restored, .1), pose(Free)) &&
              same(sampleCamera(restored, double(.1f)), pose(Isometric)),
          "disk round trip lost exact view boundary");
    const auto bytes = readBytes(path, maxSceneBytes);
    auto invalid = s;
    invalid.keys.back().camera.position = invalid.keys.back().camera.target;
    reject([&] { saveScene(invalid, path, true); }, "saved a coincident key camera");
    check(bytes == readBytes(path, maxSceneBytes), "rejected key overwrote the last valid scene");
}
} // namespace

int main() {
    try {
        projections();
        switching();
        interpolation();
        validity();
        overrides();
        documents();
        std::cout << checks << " camera checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Camera test failed. " << e.what() << '\n';
        return 1;
    }
}
