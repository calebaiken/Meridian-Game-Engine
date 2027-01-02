// CPU timing only. All scene clocks are explicit and no model is loaded.
#include "engine/scene.hpp"
#include "engine/shutter.hpp"
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace meridian;
int checks = 0, failures = 0;
constexpr Shutter four{4, 360, 11};

void check(bool ok, const char* name) {
    ++checks;
    if (!ok && ++failures <= 12)
        std::cerr << "FAIL " << name << '\n';
}

template <class F> void rejects(F op, const char* name) {
    try {
        op();
        check(false, name);
    } catch (const std::invalid_argument&) {
        check(true, name);
    }
}

Entity model(uint32_t id, float time) {
    Entity e;
    e.id = id;
    e.shape = Shape::Model;
    e.animation.clip = 2;
    e.animation.nextClip = 0;
    e.animation.transitionStart = time;
    e.animation.transitionDuration = 0;
    e.animation.speed = .5f;
    e.animation.offset = .25f;
    e.animation.nextOffset = .125f;
    e.animation.loop = false;
    return e;
}

Scene shot() {
    Scene s;
    s.duration = 1;
    s.entities = {model(1, .5f)};
    return s;
}

// A 360 degree shutter at 4 fps spans 1/8 s on each side. Each caller
// specifies the surviving interval independently of the plan's cut lookup.
void window(const ShutterPlan& plan, double t, double lo, double hi, int n, const char* name) {
    const auto e = plan.at(t);
    bool ok = e.count == n && e.lensSamples == four.lensSamples;
    for (int i = 0; i < n; ++i) {
        const double u = e.times[i], ref = lo + (hi - lo) * (2 * i + 1) / (2 * n);
        ok &= u >= lo && u < hi && (i == 0 || u > e.times[i - 1]);
        ok &= u >= std::nextafter(ref, lo) && u <= std::nextafter(ref, hi);
    }
    if (!ok && failures < 12)
        std::cerr << "At " << std::hexfloat << t << std::defaultfloat << " expected " << n
                  << " samples and got " << e.count << '\n';
    check(ok, name);
}

void single(const ShutterPlan& plan, double t, const char* name) {
    const auto e = plan.at(t);
    check(e.count == 1 && e.lensSamples == four.lensSamples && e.times[0] == t, name);
}

void boundaries() {
    auto s = shot();
    const double before = std::nextafter(.5, 0.), after = std::nextafter(.5, 1.);
    for (int n = 2; n <= 32; ++n) {
        const ShutterPlan plan(s, 4, {n, 360, 11});
        window(plan, .4375, .3125, .5, n, "partial exposure before a switch");
        window(plan, before, before - .125, .5, n, "outgoing double neighbor");
        window(plan, .5, .5, .625, n, "incoming owns exact switch");
        window(plan, after, .5, after + .125, n, "incoming double neighbor");
        window(plan, .5625, .5, .6875, n, "partial exposure after a switch");
    }
    for (const double t : {before, .5, after}) {
        single(ShutterPlan(s, 4, {1, 360, 11}), t, "single sample keeps the exact clock");
        single(ShutterPlan(s, 4, {32, 0, 11}), t, "zero width keeps the exact clock");
    }
    // Two ULPs of radius just below .5. Several outgoing midpoints round
    // to the switch itself and must be pulled back to the last legal time.
    const ShutterPlan narrow(s, 4, {32, std::ldexp(720. * 4, -53), 11});
    const auto e = narrow.at(before);
    bool outgoing = e.count == 32 && e.times.back() == before;
    for (const double t : e.times)
        outgoing &= t >= before - 0x1p-53 && t < .5;
    check(outgoing, "roundoff cannot move an outgoing tap across the switch");

    const float b = std::nextafter(.5f, 1.f);
    s.entities.insert(s.entities.begin(), model(2, b));
    const ShutterPlan adjacent(s, 4, {32, 360, 11});
    for (const double t : {.5, after, std::nextafter(double(b), 0.)})
        window(adjacent, t, .5, b, 32, "one float interval retains all 32 taps");
    window(adjacent, b, b, double(b) + .125, 32, "second float boundary is distinct");

    // The frame clock at 10 fps is on opposite sides of two rounded authoring times.
    s.entities = {model(1, .6f), model(2, .7f)};
    const ShutterPlan frames(s, 10, four);
    window(frames, 6. / 10, .6 - .05, .6f, 4, "frame six precedes the stored switch");
    window(frames, 7. / 10, .7f, .7 + .05, 4, "frame seven follows the stored switch");
}

void mixed() {
    auto s = shot();
    s.keys = {{0, {}, false}, {.4375f, {}, true}, {.5625f, {}, false}};
    s.keys.back().camera.view = CameraView::Isometric;
    auto& pose = s.entities.front().keys;
    pose.resize(2);
    pose.back().time = .46875f;
    pose.back().cut = true;
    s.entities.push_back(model(2, .53125f));
    s.entities.push_back(model(3, .5f));
    const ShutterPlan plan(s, 4, four);
    s.entities.clear();
    s.keys.clear();
    window(plan, .4375, .4375, .46875, 4, "explicit camera cut to transform cut");
    window(plan, .484375, .46875, .5, 4, "transform cut to clip switch");
    window(plan, .5, .5, .53125, 4, "coincident clip switches to next model switch");
    window(plan, .546875, .53125, .5625, 4, "clip switch to camera view change");
    window(ShutterPlan(s, 4, four), .5, .375, .625, 4, "rebuilding drops removed cuts");
}

void eligibility() {
    auto s = shot();
    auto& e = s.entities.front();
    auto& a = e.animation;
    const auto full = [&](const char* name) { window(ShutterPlan(s, 4, four), .5, .375, .625, 4, name); };
    a.transitionDuration = .25f;
    full("a blend starts inside the exposure");
    a.transitionStart = .25f;
    full("a blend ends inside the exposure");
    a.transitionStart = .5f;
    a.transitionDuration = std::numeric_limits<float>::min();
    full("positive duration smaller than a clock ULP");
    a.transitionDuration = 0;
    a.nextClip = -1;
    full("absent target");
    a.nextClip = 0;
    a.clip = -1;
    full("absent source");
    a.clip = 0;
    a.loop = true;
    a.speed = 2;
    window(ShutterPlan(s, 4, four), .5, .5, .625, 4, "same clip resets phase on the scene clock");
    e.shape = Shape::Box;
    full("non-model object");
    e.shape = Shape::Model;
    e.enabled = false;
    full("disabled object");
    e.enabled = true;
    e.size.z = 0;
    full("render-only mesh with a collapsed axis");
    e.size.z = 1;
    e.light.kind = LightKind::Point;
    e.light.hideMesh = false;
    window(ShutterPlan(s, 4, four), .5, .5, .625, 4, "visible light mesh switches");
    e.light.hideMesh = true;
    full("hidden light mesh");
    e.keys.resize(2);
    e.keys.back().time = .53125f;
    e.keys.back().cut = true;
    window(ShutterPlan(s, 4, four), .5, .375, .53125, 4, "hidden light still changes transform");
    e.enabled = false;
    full("disabled light skips both kinds of cuts");
}

void ends() {
    auto s = shot();
    auto& start = s.entities.front().animation.transitionStart;
    start = 0;
    window(ShutterPlan(s, 4, four), 0, 0, .125, 4, "switch at zero has no outgoing shot");
    start = .0625f;
    window(ShutterPlan(s, 4, four), 0, 0, .0625, 4, "short opening shot");
    start = .9375f;
    window(ShutterPlan(s, 4, four), 1, .9375, 1, 4, "short closing shot");
    start = 1;
    const ShutterPlan last(s, 4, four);
    single(last, 1, "switch at the last instant");
    const double before = std::nextafter(1., 0.);
    window(last, before, before - .125, 1, 4, "all taps precede the switch at the end");
    start = std::nextafter(1.f, 2.f);
    window(ShutterPlan(s, 4, four), 1, .875, 1, 4, "later start cannot extend or collapse the timeline");
    for (const float bad :
         {-1.f, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
        start = bad;
        rejects([&] { (void)ShutterPlan(s, 4, four); }, "invalid instant switch rejected");
    }
    s.entities.front().enabled = false;
    window(ShutterPlan(s, 4, four), .5, .375, .625, 4, "disabled track does not supply a clock");
    check(std::isnan(start), "planning never rewrites dormant input");
    for (const int n : {0, 33})
        rejects([&] { (void)ShutterPlan(s, 4, {n, 0, 11}); }, "zero angle still validates sample count");
    const ShutterPlan dormant(s, 4, four);
    rejects([&] { (void)dormant.at(std::nextafter(1., 2.)); }, "inactive tracks never clamp query time");
}
} // namespace

int main() {
    boundaries();
    mixed();
    eligibility();
    ends();
    std::cout << "Transition shutter QA " << checks << " checks, " << failures << " failures\n";
    return failures ? 1 : 0;
}
