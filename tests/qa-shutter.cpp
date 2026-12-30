// Independent CPU exposure references. No device, pixels, audio decoder or movie writer.
#include "engine/camera.hpp"
#include "engine/shutter.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <new>
#include <stdexcept>
#include <string_view>

// Intercept ordinary C++ allocations in this executable, on this thread.
namespace {
thread_local std::size_t allocations = 0;
}
void* operator new(std::size_t size) {
    ++allocations;
    if (auto* memory = std::malloc(size ? size : 1))
        return memory;
    throw std::bad_alloc{};
}
void* operator new[](std::size_t size) {
    return ::operator new(size);
}
void operator delete(void* p) noexcept {
    std::free(p);
}
void operator delete[](void* p) noexcept {
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}
void operator delete[](void* p, std::size_t) noexcept {
    std::free(p);
}

namespace {
using namespace meridian;
using enum CameraView;
int checks = 0, failures = 0;
constexpr double infinity = std::numeric_limits<double>::infinity();
constexpr double invalid = std::numeric_limits<double>::quiet_NaN();
void check(bool ok, std::string_view name) {
    ++checks;
    if (!ok && ++failures <= 15)
        std::cerr << "FAIL " << name << '\n';
}
template <class F> void rejects(F operation, std::string_view name) {
    try {
        operation();
        check(false, name);
    } catch (const std::invalid_argument&) {
        check(true, name);
    }
}
bool nominal(const Exposure& e, double t) {
    return e.count == 1 && std::bit_cast<uint64_t>(e.times[0]) == std::bit_cast<uint64_t>(t);
}
template <std::size_t N> bool exact(const Exposure& e, const std::array<double, N>& times) {
    return e.count == int(N) && std::equal(times.begin(), times.end(), e.times.begin());
}
Scene second() {
    Scene s;
    s.duration = 1;
    return s;
}
Camera lens(float x, CameraView view) {
    return {{x, 0, -10}, {x, 0, 0}, 45, 8, view};
}

void endpoints() {
    const Scene s = second();
    const ShutterPlan plan(s, 4, {4, 360});
    // Quarter-second exposure. Clip before dividing into four equal cells.
    check(exact(plan.at(0), std::array{1. / 64, 3. / 64, 5. / 64, 7. / 64}), "opening half exposure");
    check(exact(plan.at(1. / 16), std::array{3. / 128, 9. / 128, 15. / 128, 21. / 128}),
          "opening three-quarter exposure");
    check(exact(plan.at(.5), std::array{13. / 32, 15. / 32, 17. / 32, 19. / 32}), "full exposure");
    check(exact(plan.at(15. / 16), std::array{107. / 128, 113. / 128, 119. / 128, 125. / 128}),
          "closing three-quarter exposure");
    check(exact(plan.at(1), std::array{57. / 64, 59. / 64, 61. / 64, 63. / 64}), "closing half exposure");
    check(nominal(ShutterPlan(s, 1, {32, 0x1p-90}).at(.5), .5), "positive width lost to rounding");
    check(nominal(ShutterPlan(s, 240, {32, std::numeric_limits<double>::denorm_min()}).at(0), 0),
          "underflowed half-width");
}

void frameGrid() {
    const Scene s = second();
    int frames = 0, schedules = 0, samples = 0;
    double peak = 0;
    struct Setting {
        int count, halfDegrees;
    };
    for (int fps : {1, 23, 24, 29, 59, 120, 239, 240}) {
        const ShutterPlan single(s, fps, {1, 360}), closed(s, fps, {32, 0});
        // Also probe the endpoint. This does not request an additional movie frame.
        for (int n = 0; n <= fps; ++n) {
            const double time = double(n) / fps;
            check(nominal(single.at(time), time) && nominal(closed.at(time), time),
                  "one sample and zero angle keep the exact frame clock");
            ++frames;
        }
        for (auto [count, halfDegrees] :
             {Setting{3, 1}, Setting{7, 360}, Setting{31, 719}, Setting{32, 720}}) {
            const ShutterPlan plan(s, fps, {count, halfDegrees / 2.});
            for (int n = 0; n <= fps; ++n) {
                // Units of 1/(1440 fps) s keep endpoints and the midpoint numerator integral.
                const int left = std::max(0, 1440 * n - halfDegrees);
                const int right = std::min(1440 * fps, 1440 * n + halfDegrees);
                const auto e = plan.at(double(n) / fps);
                bool valid = e.count == count;
                for (int i = 0; i < count; ++i) {
                    const int j = 2 * i + 1;
                    const double want = ((2 * count - j) * left + j * right) / double(2 * count * 1440 * fps);
                    const double ulps = std::abs(e.times[i] - want) / (std::nextafter(want, infinity) - want);
                    peak = std::max(peak, ulps);
                    valid &= ulps <= 3 && (i == 0 || e.times[i] > e.times[i - 1]);
                    ++samples;
                }
                check(valid, "integer reference for every midpoint in a frame");
                ++schedules;
            }
        }
    }
    std::cout << frames << " nominal instants, " << schedules << " schedules, " << samples
              << " midpoint comparisons, maximum error " << peak << " ULP\n";
}

void trajectory() {
    Scene s = second();
    s.keys = {{0, lens(0, Free)}, {1, lens(1, Free)}};
    auto& e = s.entities.emplace_back();
    e.id = 1;
    e.keys = {{0, {}}, {1, {16, 0, 0}}};
    validate(s);
    for (int n : {1, 2, 4, 8, 16, 32}) {
        const ShutterPlan plan(s, 2, {n, 360});
        for (double t : {.25, .75}) {
            // The authored motion is 3t^2 - 2t^3. On the first half its exact
            // mean is 3/16 and composite midpoint bias is -1/(32 N^2).
            const double first = 3. / 16 - 1. / (32 * n * n);
            const double want = t == .25 ? first : 1 - first;
            const auto exposure = plan.at(t);
            double camera = 0, object = 0;
            for (int i = 0; i < n; ++i) {
                camera += sampleCamera(s, exposure.times[i]).target.x;
                sampleTransforms(s, exposure.times[i]);
                object += e.position.x;
            }
            check(exposure.count == n && camera / n == want && object / n == 16 * want,
                  "exact cubic exposure and quadratic convergence of the midpoint rule");
        }
    }
}

Scene cuts(Dimension dimension) {
    Scene s = second();
    s.dimension = dimension;
    s.sampleTime = .8125;
    // Only 3/8, 5/8 and 3/4 are camera cuts. The first flag and a smooth key are decoys.
    s.keys = {{.125f, lens(1, TopDown), true},
              {.25f, lens(1, TopDown)},
              {.375f, lens(2, TopDown), true},
              {.625f, lens(3, Isometric)},
              {.75f, lens(4, Isometric), true}};
    Entity visible, hidden;
    visible.id = 1;
    visible.keys = {{.0625f, {-3, 0, 0}, {}, {1, 1, 1}, true},
                    {.25f, {-3, 0, 0}},
                    {.5f, {-5, 0, 0}, {}, {1, 1, 1}, true},
                    {.75f, {-7, 0, 0}, {}, {1, 1, 1}, true},
                    {1, {-9, 0, 0}, {}, {1, 1, 1}, true}};
    hidden.id = 2;
    hidden.enabled = false;
    hidden.keys = {{0, {}}, {.3125f, {9, 0, 0}, {}, {1, 1, 1}, true}};
    s.entities = {visible, hidden};
    validate(s);
    return s;
}

void shotBoundaries() {
    struct Shot {
        double open, close;
        float eye, object;
        CameraView view;
    };
    constexpr Shot shots[] = {{0, .375, 1, -3, TopDown},
                              {.375, .5, 2, -3, TopDown},
                              {.5, .625, 2, -5, TopDown},
                              {.625, .75, 3, -5, Isometric},
                              {.75, 1, 4, -7, Isometric}};
    for (auto dim : {Dimension::Flat, Dimension::Layered, Dimension::Space})
        for (bool forceFree : {false, true}) {
            auto s = cuts(dim);
            if (forceFree)
                overrideView(s, Free);
            const auto source = serializeScene(s);
            const ShutterPlan plan(s, 1, {8, 360});
            const ShutterPlan single(s, 1, {1, 360}), closed(s, 1, {8, 0});
            auto working = s;
            // A half-second on either side covers the entire current shot.
            for (const auto& shot : shots) {
                for (double t : {shot.open, std::nextafter(shot.open, shot.close),
                                 (shot.open + shot.close) / 2, std::nextafter(shot.close, shot.open)}) {
                    const auto exposure = plan.at(t);
                    bool valid = exposure.count == 8;
                    for (int i = 0; i < 8; ++i) {
                        const double sample = exposure.times[i];
                        const double want = shot.open + (2 * i + 1) * (shot.close - shot.open) / 16;
                        const auto camera = sampleCamera(s, sample);
                        sampleTransforms(working, sample);
                        valid &= sample == want && camera.position.x == shot.eye &&
                                 camera.view == (forceFree ? Free : shot.view) &&
                                 working.entities.front().position.x == shot.object &&
                                 working.sampleTime == sample;
                    }
                    check(valid, "all samples stay inside one independently labeled shot");
                    check(nominal(single.at(t), t) && nominal(closed.at(t), t),
                          "zero and single exposures preserve adjacent double times");
                }
            }
            const auto last = plan.at(1);
            sampleTransforms(working, last.times[0]);
            check(nominal(last, 1) && working.entities.front().position.x == -9,
                  "cut at duration exposes the new endpoint only");
            check(serializeScene(s) == source && s.sampleTime == .8125, "planner leaves the scene untouched");
        }
    auto scene = cuts(Dimension::Space);
    const ShutterPlan partial(scene, 4, {4, 360});
    check(exact(partial.at(.3125), std::array{27. / 128, 33. / 128, 39. / 128, 45. / 128}),
          "only the trailing edge is clipped by the camera cut");
    check(exact(partial.at(.8125), std::array{99. / 128, 105. / 128, 111. / 128, 117. / 128}),
          "only the leading edge is clipped by the coincident cuts");
    const ShutterPlan prior(scene, 1, {2, 360});
    scene.entities[1].enabled = true;
    const ShutterPlan updated(scene, 1, {2, 360});
    scene = {};
    check(exact(prior.at(.3125), std::array{3. / 32, 9. / 32}) &&
              exact(updated.at(.3125), std::array{21. / 64, 23. / 64}),
          "visible object cut appears only in the rebuilt plan");
}

void precision() {
    auto s = second();
    const float a = .1f, b = std::nextafter(a, 1.f), c = std::nextafter(b, 1.f);
    s.keys = {{0, lens(1, Free)}, {a, lens(2, Free), true}, {c, lens(3, TopDown)}};
    auto& entity = s.entities.emplace_back();
    entity.id = 1;
    entity.keys = {{0, {}}, {b, {4, 0, 0}, {}, {1, 1, 1}, true}};
    validate(s);
    const ShutterPlan plan(s, 1, {32, 360});
    check(plan.at(.1).times[31] < a, "decimal double precedes the float key");
    for (double left : {double(a), double(b)}) {
        const double right = left == a ? b : c;
        for (double t : {left, std::nextafter(left, right), std::nextafter(right, left)}) {
            const auto exposure = plan.at(t);
            bool valid = exposure.count == 32;
            for (int i = 0; i < 32; ++i) {
                const double sample = exposure.times[i];
                sampleTransforms(s, sample);
                valid &= sample == left + (right - left) * (2 * i + 1) / 64 &&
                         sampleCamera(s, sample).target.x == 2 && entity.position.x == (left == a ? 0 : 4);
            }
            check(valid, "resolve all midpoints between adjacent float camera and object keys");
        }
    }
    check(plan.at(c).times[0] >= c, "third neighboring key owns its exact time");
    const auto narrow = cuts(Dimension::Space);
    const double before = std::nextafter(.5, 0.);
    const ShutterPlan tiny(narrow, 1, {32, 720 * 0x1p-54});
    const auto e = tiny.at(before);
    bool prior = e.count == 32;
    for (int i = 0; i < 32; ++i)
        prior &= e.times[i] == (i < 8 ? std::nextafter(before, 0.) : before);
    check(prior, "midpoint rounding at an exclusive cut cannot admit the next pose");
}

void invalidInputs() {
    const auto s = second();
    const ShutterPlan zero;
    check(nominal(zero.at(0), 0), "default plan at zero");
    rejects([&] { (void)zero.at(.01); }, "default plan rejects positive time");
    for (int fps : {-1, 0, 241})
        rejects([&] { (void)ShutterPlan(s, fps, {}); }, "invalid frame rate");
    for (int count : {-1, 0, 33})
        rejects([&] { (void)ShutterPlan(s, 24, {count, 180}); }, "invalid sample count");
    for (double angle :
         {std::nextafter(0., -1.), std::nextafter(360., infinity), infinity, -infinity, invalid})
        rejects([&] { (void)ShutterPlan(s, 24, {1, angle}); }, "invalid angle even for a single sample");
    const ShutterPlan plan(s, 240, {32, 360});
    for (double t : {std::nextafter(0., -1.), std::nextafter(1., infinity), infinity, -infinity, invalid})
        rejects([&] { (void)plan.at(t); }, "nominal time out of range");
    check(plan.at(.5).count == 32, "valid read after invalid requests");
    for (float duration : {std::nextafter(.25f, 0.f), std::nextafter(3600.f, 4000.f), float(invalid)}) {
        auto bad = s;
        bad.duration = duration;
        rejects([&] { (void)ShutterPlan(bad, 24, {}); }, "invalid sequence duration");
    }
    for (float t : {-.125f, .25f, .125f, 1.25f, float(invalid), float(infinity)}) {
        auto bad = cuts(Dimension::Space);
        bad.keys[2].time = t;
        rejects([&] { (void)ShutterPlan(bad, 24, {8, 180}); }, "invalid camera key order or range");
        bad = cuts(Dimension::Space);
        bad.entities.front().keys[2].time = t;
        rejects([&] { (void)ShutterPlan(bad, 24, {8, 180}); }, "invalid visible object key order or range");
    }
}

constexpr int intervals = 16384;
ShutterPlan largePlan() {
    Scene s;
    s.duration = 3600;
    s.keys = {{0, lens(0, Free)}};
    for (unsigned i = 1; i <= 4; ++i) {
        auto& e = s.entities.emplace_back();
        e.id = i;
        e.keys = {{0, {}}};
    }
    // Four interleaved tracks plus a fifth repeating every seventh cut.
    for (int i = 0; i <= intervals; ++i) {
        const float t = 2048 + i / 256.f;
        if (i % 4 == 0)
            s.keys.push_back({t, lens(float(i), Free), true});
        else
            s.entities[i % 4 - 1].keys.push_back({t, {}, {}, {1, 1, 1}, true});
        if (i % 7 == 0)
            s.entities.back().keys.push_back({t, {}, {}, {1, 1, 1}, true});
    }
    validate(s);
    return ShutterPlan(s, 1, {32, 360});
}
void repeatedReads() {
    using Clock = std::chrono::steady_clock;
    const auto plan = largePlan(); // Original scene and all key arrays have been destroyed.
    int matches = 0;
    const auto begin = Clock::now();
    const auto start = allocations;
    for (int i = 0; i < intervals; ++i) {
        const int index = (7919 * i) % intervals;
        const double first = 2048 + index / 256.;
        const auto at = plan.at(first);
        const auto before = plan.at(std::nextafter(first + 1. / 256, first));
        const auto repeat = plan.at(first);
        bool ok = at.count == 32 && before.count == 32 && repeat.count == 32;
        for (int j = 0; j < 32; ++j) {
            const double want = first + (2 * j + 1) / 16384.;
            ok &= at.times[j] == want && before.times[j] == want && repeat.times[j] == want;
        }
        matches += int(ok);
    }
    const auto delta = allocations - start;
    const auto elapsed = std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
    check(matches == intervals, "interleaved cuts and repeated random access after scene destruction");
    check(delta == 0, "no ordinary C++ allocations during lookups");
    std::cout << matches << "/" << intervals << " exact lookup triples, " << delta
              << " ordinary allocations, " << elapsed << " ms including verification\n";
}
} // namespace

int main() {
    try {
        endpoints();
        frameGrid();
        trajectory();
        shotBoundaries();
        precision();
        invalidInputs();
        repeatedReads();
        std::cout << checks << " shutter QA checks and " << failures << " failures\n";
        return failures ? 1 : 0;
    } catch (const std::exception& e) {
        std::cerr << "Unexpected shutter QA error " << e.what() << '\n';
        return 1;
    }
}
