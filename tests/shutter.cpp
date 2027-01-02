#include "engine/shutter.hpp"
#include "engine/camera.hpp"
#include "engine/sprites.hpp"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace meridian;
int checks = 0;
void check(bool pass, const char* reason) {
    ++checks;
    if (!pass)
        throw std::runtime_error(reason);
}
void reject(auto&& operation, const char* reason) {
    try {
        operation();
    } catch (const std::invalid_argument&) {
        ++checks;
        return;
    }
    throw std::runtime_error(reason);
}
void instant(const Exposure& e, double time) {
    check(e.count == 1 && e.times[0] == time, "instantaneous frame shifted");
}
// These examples use exactly representable endpoints and midpoints.
void four(const Exposure& e, double open, double close) {
    check(e.count == 4, "unexpected sample count");
    for (int i = 0; i < 4; ++i)
        check(e.times[i] == open + (2 * i + 1) * (close - open) / 8, "incorrect clipped midpoint");
}
void timing() {
    Scene s;
    s.duration = 2;
    instant(ShutterPlan{}.at(0), 0);
    const double neighbor = std::nextafter(1., 0.);
    instant(ShutterPlan(s, 24, {}).at(neighbor), neighbor);
    instant(ShutterPlan(s, 1, {32, 0}).at(neighbor), neighbor);
    instant(ShutterPlan(s, 1, {32, 0x1p-90}).at(neighbor), neighbor);

    const ShutterPlan plan(s, 2, {4, 360});
    four(plan.at(1), .75, 1.25);
    four(plan.at(0), 0, .25);
    four(plan.at(2), 1.75, 2);
    four(ShutterPlan(s, 1, {4}).at(1), .75, 1.25);
    four(ShutterPlan(s, 2, {4, 90}).at(1), .9375, 1.0625);
    s.duration = .25f;
    four(ShutterPlan(s, 1, {4, 360}).at(.125), 0, .25);
    four(plan.at(2), 1.75, 2); // The plan owns its original timing.

    s.duration = 3600;
    const auto last = ShutterPlan(s, 240, {32, 360}).at(3600);
    check(last.count == 32, "maximum shutter samples");
    for (int i = 0; i < last.count; ++i)
        check(std::abs(last.times[i] - (3600. - (63 - 2 * i) / (64. * 480))) < 1e-12,
              "long timeline lost precision");
}

Camera camera(float x, CameraView view = CameraView::Free) {
    Camera c;
    c.position.x = x;
    c.view = view;
    return c;
}
TransformKey key(float time, float x, bool cut = true) {
    return {time, {x, 0, 0}, {}, {1, 1, 1}, cut};
}
void transitions() {
    Scene s;
    s.dimension = Dimension::Flat;
    s.duration = 2;
    s.keys = {{.125f, camera(1), true},
              {.5f, camera(2), true},
              {1.25f, camera(3, CameraView::TopDown)},
              {2, camera(4, CameraView::TopDown), true}};
    s.entities.resize(3);
    for (uint32_t i = 0; i < 3; ++i) {
        auto& e = s.entities[i];
        e.id = i + 1;
        e.locked = true;
        e.keys = {key(.125f, 10), key(.25f, 10, false), key(.875f, 20)};
    }
    s.entities[2].enabled = false;
    s.entities[2].keys = {key(0, 10), key(.1875f, 20)};
    validate(s);
    const ShutterPlan plan(s, 1, {4, 360});
    four(plan.at(.25), 0, .5); // First flags, continuous keys and disabled tracks do not clip.
    four(plan.at(.5), .5, .875);
    four(plan.at(.875), .875, 1.25); // Two locked objects cut at the same time.
    four(plan.at(1.25), 1.25, 1.75); // A stored view change still cuts in 2D.
    instant(plan.at(2), 2);

    for (double cut : {.5, .875, 1.25, 2.}) {
        for (double t : {std::nextafter(cut, 0.), cut, std::nextafter(cut, 3.)}) {
            if (t > s.duration)
                continue;
            const auto e = plan.at(t);
            for (int i = 0; i < e.count; ++i) {
                const double x = e.times[i];
                check((x < cut) == (t < cut), "a sample changed shot");
                check(sampleCamera(s, x).position.x == sampleCamera(s, t).position.x,
                      "a frame mixes camera poses across a cut");
                sampleTransforms(s, x);
                check(s.sampleTime == x && s.entities[0].position.x == (t < .875 ? 10 : 20),
                      "a frame mixes object poses across a cut");
            }
        }
    }
    overrideView(s, CameraView::Free);
    four(ShutterPlan(s, 1, {4, 360}).at(1.25), 1.25, 1.75);
    s.keys.clear();
    s.entities.clear();
    four(plan.at(.875), .875, 1.25);
}

void animationCuts() {
    // The schedule depends only on authored metadata. No model needs to
    // be loaded to test an instantaneous clip switch.
    Scene s;
    s.duration = 2;
    auto& e = s.entities.emplace_back();
    e.id = 1;
    e.locked = true;
    e.shape = Shape::Model;
    auto& a = e.animation;
    a.clip = 2;
    a.transitionStart = 1;
    a.transitionDuration = 0;
    a.offset = 7;
    a.nextOffset = -3;
    const auto frame = [&] { return ShutterPlan(s, 1, {4, 360}).at(1); };
    four(frame(), .5, 1.5); // nextClip defaults to -1.
    a.nextClip = 2;         // A switch may restart the same clip at a different phase.
    four(frame(), 1, 1.5);
    a.nextClip = 3;
    a.transitionDuration = .25f;
    four(frame(), .5, 1.5);
    a.transitionDuration = 0;
    e.enabled = false;
    four(frame(), .5, 1.5);
    e.enabled = true;
    e.light.kind = LightKind::Point;
    e.light.hideMesh = true;
    four(frame(), .5, 1.5);
    e.keys = {key(0, 1), key(.875f, 2)};
    four(frame(), .875, 1.5); // Hidden mesh, visible moving light.
    e.keys.clear();
    e.light.hideMesh = false;
    four(frame(), 1, 1.5);
    e.light = {};

    // Adjacent doubles around a non-dyadic decimal frame distinguish
    // the exact promoted float cut from rounding the clock to float.
    a.transitionStart = .1f;
    const double cut = a.transitionStart;
    for (float speed : {-3.f, 0.f, 2.f}) {
        a.speed = speed;
        const ShutterPlan plan(s, 1, {32, 360});
        for (double t : {.1, std::nextafter(cut, 0.), cut, std::nextafter(cut, 1.)}) {
            const auto exposure = plan.at(t);
            check(exposure.count == 32, "unexpected animation exposure count");
            for (int i = 0; i < exposure.count; ++i)
                check((exposure.times[i] < cut) == (t < cut), "exposure crossed an animation switch");
        }
    }
    a.transitionStart = std::nextafter(.1f, 1.f);
    e.keys = {key(0, 1), key(.1f, 2)};
    const auto narrow = ShutterPlan(s, 1, {4, 360}).at(cut);
    four(narrow, cut, a.transitionStart);
    e.keys.clear();
    a.transitionStart = s.duration;
    instant(ShutterPlan(s, 1, {4, 360}).at(2), 2);
    a.transitionStart = 3;
    four(ShutterPlan(s, 1, {4, 360}).at(2), 1.5, 2);
    a.transitionStart = 0;
    four(ShutterPlan(s, 1, {4, 360}).at(0), 0, .5);
    for (float start :
         {-1.f, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
        a.transitionStart = start;
        reject(frame, "invalid animation cut time");
    }
}

void precision() {
    Scene s;
    s.duration = 1;
    // The form .02 + (.06 - .02) / 2 rounds one double before 1/25 s.
    const SpriteTimeline strip(SpriteClip{1, "Timing", 2, 1, 25, {}});
    const double edge = 1. / 25;
    for (int n : {3, 31}) {
        const ShutterPlan centered(s, 25, {n, 360});
        for (double t : {std::nextafter(edge, 0.), edge, std::nextafter(edge, 1.)}) {
            const auto e = centered.at(t);
            check(e.count == n && e.times[n / 2] == t, "middle sample shifted");
            check(strip.sample(e.times[n / 2], {}).cell == int(t >= edge), "wrong middle sprite frame");
        }
    }
    const auto clipped = ShutterPlan(s, 25, {3, 360}).at(0);
    check(clipped.count == 3 && clipped.times[1] == .01, "clipped center must shift with the exposure");

    const float a = .1f, b = std::nextafter(a, 1.f);
    s.keys = {{0, {}}, {a, {}, true}, {b, {}, true}, {.5f, {}, true}};
    const ShutterPlan plan(s, 1, {32, 360});
    check(plan.at(.1).times[31] < a, "decimal frame time rounded up to a float cut");
    for (const double t : {double(a), std::nextafter(double(a), 1.), std::nextafter(double(b), 0.)}) {
        const auto e = plan.at(t);
        check(e.count == 32, "adjacent float keys merged");
        for (int i = 0; i < e.count; ++i)
            check(e.times[i] > a && e.times[i] < b && (!i || e.times[i] > e.times[i - 1]),
                  "short shot did not retain double midpoints");
    }
    // Only two double timestamps fit to the left of this cut. Several
    // real-valued midpoints round to the cut itself and must stay on the left.
    const double t = std::nextafter(.5, 0.);
    const auto e = ShutterPlan(s, 1, {32, 720 * (.5 - t)}).at(t);
    check(e.count == 32 && e.times[0] == std::nextafter(t, 0.) && e.times[31] == t,
          "rounded midpoints crossed an exclusive boundary");
}

void invalid() {
    Scene s;
    const double inf = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    reject([] { (void)ShutterPlan{}.at(1); }, "uninitialized plan accepted a positive time");
    for (int fps : {0, -1, 241})
        reject([&] { (void)ShutterPlan(s, fps, {}); }, "bad frame rate");
    for (int count : {0, -1, 33})
        reject([&] { (void)ShutterPlan(s, 24, {count, 0}); }, "bad sample count");
    for (double angle : {-1., std::nextafter(360., 361.), -inf, inf, nan})
        reject([&] { (void)ShutterPlan(s, 24, {1, angle}); }, "bad shutter angle");
    const ShutterPlan plan(s, 24, {});
    for (double t : {-1., std::nextafter(double(s.duration), inf), -inf, inf, nan})
        reject([&] { (void)plan.at(t); }, "bad frame time");
    const auto badTimeline = [&] { (void)ShutterPlan(s, 24, {2, 180}); };
    for (float duration : {0.f, 3601.f, float(inf), float(nan)}) {
        s.duration = duration;
        reject(badTimeline, "bad timeline duration");
    }
    s.duration = 1;
    s.keys = {{.5f, {}}, {.5f, {}, true}};
    reject(badTimeline, "duplicate key");
    s.keys.clear();
    auto& entity = s.entities.emplace_back();
    for (float time : {-.5f, .125f, 2.f, float(nan)}) {
        entity.keys = {key(.25f, 1), key(time, 2)};
        reject(badTimeline, "bad object key time");
    }
}
} // namespace

int main() {
    try {
        timing();
        transitions();
        animationCuts();
        precision();
        invalid();
        std::cout << checks << " shutter checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Shutter test failed. " << e.what() << '\n';
        return 1;
    }
}
