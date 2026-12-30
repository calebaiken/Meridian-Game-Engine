#include "engine/sprites.hpp" // Intentionally before scene.hpp.
#include "engine/scene.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <new>
#include <stdexcept>

// Count ordinary C++ allocations on this CPU test's thread. The engine uses
// ordinary, non-overaligned storage for clips, strings, indices and steps.
namespace {
thread_local std::size_t calls, bytes;
}
void* operator new(std::size_t n) {
    if (void* p = std::malloc(n ? n : 1)) {
        ++calls;
        bytes += n;
        return p;
    }
    throw std::bad_alloc();
}
void* operator new[](std::size_t n) {
    return ::operator new(n);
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
int checks = 0;
void expect(bool ok, const char* what) {
    ++checks;
    if (!ok)
        throw std::runtime_error(what);
}
void rejected(auto&& run, const char* what) {
    try {
        run();
    } catch (const std::runtime_error&) {
        expect(true, what);
        return;
    }
    expect(false, what);
}
SpriteClip strip() {
    return {47, "Variable timing", 4, 3, 8, {{5, 2}, {9, 1}, {5, 3}, {7, 2}}};
}
Entity sprite() {
    Entity e;
    e.shape = Shape::Sprite;
    e.spriteClip = 47;
    return e;
}
int wrapped(int64_t tick, int count) {
    return int((tick % count + count) % count);
}

void playback() {
    const SpriteTimeline timeline(strip());
    expect(timeline.frameCount() == 4 && timeline.totalTicks() == 8 && timeline.duration() == 1,
           "Repeated cells and unequal holds");
    Animation a;
    a.clip = 321;
    const int frames[]{0, 0, 1, 2, 2, 2, 3, 3};
    const int cells[]{5, 9, 5, 7};
    for (int tick = -24; tick < 32; ++tick) {
        const auto s = timeline.sample(tick / 8., a);
        expect(s.frame == frames[wrapped(tick, 8)] && s.cell == cells[s.frame], "Frame order");
    }
    for (bool x : {false, true})
        for (bool y : {false, true}) {
            auto s = timeline.sample(0, a, x, y);
            expect(s.columns == 4 && s.rows == 3 && s.flipX == x && s.flipY == y, "Grid or flags");
            expect(s.u0 == (x ? .5f : .25f) && s.u1 == (x ? .25f : .5f) && s.v0 == (y ? 2.f : 1.f) / 3 &&
                       s.v1 == (y ? 1.f : 2.f) / 3,
                   "Top-left UV endpoints with both flip axes");
        }
    a.speed = -1;
    expect(timeline.sample(0, a).frame == 0 && timeline.sample(.125, a).frame == 3 &&
               timeline.sample(.375, a).frame == 2,
           "Reverse has no implicit phase shift");
    a.speed = 0;
    a.offset = -.375f;
    expect(timeline.sample(1e19, a).frame == 2, "Paused at a negative offset");
    a.loop = false;
    expect(timeline.sample(0, a).frame == 0, "Before first frame");
    a.speed = -2;
    a.offset = 1;
    expect(timeline.sample(0, a).frame == 3 && timeline.sample(.375, a).frame == 1 &&
               timeline.sample(1e19, a).frame == 0 && timeline.sample(-1e19, a).frame == 3,
           "Reverse from end with both holds");
}

void boundaries() {
    const SpriteTimeline hundred({1, "Hundred", 29, 1, 100});
    const double boundary = 29. / 100;
    expect(hundred.sample(std::nextafter(boundary, 0.), {}).frame == 28 &&
               hundred.sample(boundary, {}).frame == 0,
           "29/100 must wrap and its predecessor must not");
    // Both neighboring instants can map to the same rounded local time.
    const Animation shifted{-1, 1, -.28125f, true};
    const double inverse = (-29 + 28.125) / 100;
    expect(hundred.sample(inverse, shifted).frame == 0 &&
               hundred.sample(std::nextafter(inverse, -1.), shifted).frame == 28,
           "Cancellation near a negative wrap");
    int probes = 0, exported = 0;
    constexpr double inf = std::numeric_limits<double>::infinity();
    for (int fps : {1, 3, 7, 12, 24, 29, 60, 100, 239, 997, 1000}) {
        const SpriteTimeline t({1, "Implicit", 256, 256, fps});
        expect(t.frameCount() == 65536 && t.totalTicks() == 65536, "Implicit sheet size");
        for (int64_t origin :
             {int64_t(0), int64_t(65536), int64_t(-65536), int64_t(1) << 40, -(int64_t(1) << 40)}) {
            for (int k = -33; k <= 33; ++k) {
                const int64_t tick = origin * fps + k;
                const double time = double(tick) / fps;
                int which = wrapped(tick, 65536);
                expect(t.sample(std::nextafter(time, -inf), {}).cell == wrapped(tick - 1, 65536) &&
                           t.sample(time, {}).cell == which &&
                           t.sample(std::nextafter(time, inf), {}).cell == which,
                       "Canonical tick and neighboring instants");
                probes += 3;
            }
        }
        for (int output : {24, 25, 30, 60, 120})
            for (int i = 0; i < output * 4; ++i) {
                expect(t.sample(double(i) / output, {}).frame == i * fps / output,
                       "Integer export schedule disagrees with sampling");
                ++exported;
            }
    }
    const SpriteTimeline rate24({1, "Reverse", 24, 1, 24});
    for (int speed : {-2, -1, 1, 2}) {
        const Animation a{-1, float(speed), 1, true};
        for (int tick = -48; tick <= 48; ++tick) {
            const double at = double(tick - 24) / (speed * 24);
            const double earlier = std::nextafter(at, speed > 0 ? -inf : inf);
            const double later = std::nextafter(at, speed > 0 ? inf : -inf);
            expect(rate24.sample(earlier, a).cell == wrapped(tick - 1, 24) &&
                       rate24.sample(at, a).cell == wrapped(tick, 24) &&
                       rate24.sample(later, a).cell == wrapped(tick, 24),
                   "Inverse scene-clock boundary or inclusive side");
            probes += 3;
        }
    }
    std::cout << "Checked " << probes << " boundary samples and " << exported << " output frames\n";
}

void longClocks() {
    const SpriteTimeline timeline({1, "Long", 17, 1, 997});
    Animation a;
    constexpr double biggest = std::numeric_limits<double>::max();
    a.speed = 100;
    a.offset = .5f;
    // DBL_MAX = (2^53-1) * 2^971, congruent to 10 modulo 17.
    for (int sign : {-1, 1}) {
        int expected = wrapped(sign * 10 * 100 * 997 + 498, 17);
        expect(timeline.sample(sign * biggest, a).cell == expected, "Finite overflow-safe modular clock");
    }
    a.loop = false;
    expect(timeline.sample(biggest, a).frame == 16 && timeline.sample(-biggest, a).frame == 0,
           "Overflow-safe hold");

    a.loop = true;
    a.speed = 1 + 0x1p-23f;
    constexpr double seconds = 0x1p58 + 128;
    // seconds * speed = 2^58 + 2^35 + 128 + 2^-16.
    constexpr int64_t whole = (int64_t(1) << 58) + (int64_t(1) << 35) + 128;
    a.offset = -0x1p-17f;
    expect(timeline.sample(seconds, a).cell == wrapped((whole % 17) * 997, 17),
           "Low product compensates negative offset");
    a.offset = -0x1p-15f;
    expect(timeline.sample(seconds, a).cell == wrapped((whole % 17) * 997 - 1, 17),
           "Sub-tick offset survives enormous clock");
    a = {};
    a.speed = -3.5f;
    a.offset = .125f;
    for (int sign : {-1, 1}) {
        constexpr int64_t quarter = (int64_t(1) << 42) + 1;
        int64_t eighthTicks = (-7 * sign * quarter + 1) * 997;
        int64_t expected = eighthTicks / 8 - (eighthTicks % 8 < 0);
        expect(timeline.sample(sign * double(quarter) / 4, a).cell == wrapped(expected, 17),
               "Signed long-running clock with playback controls");
    }
}

void validation() {
    auto rejectClip = [](auto change) {
        auto clip = strip();
        change(clip);
        rejected([&] { SpriteTimeline t(clip); }, "Invalid clip accepted");
    };
    rejectClip([](auto& c) { c.id = 0; });
    rejectClip([](auto& c) { c.id = 0x80000000u; });
    for (int n : {0, 257}) {
        rejectClip([&](auto& c) { c.columns = n; });
        rejectClip([&](auto& c) { c.rows = n; });
    }
    for (int n : {0, 1001})
        rejectClip([&](auto& c) { c.fps = n; });
    for (int n : {-1, 12})
        rejectClip([&](auto& c) { c.frames[0].cell = n; });
    for (int n : {-1, 0, 1000001})
        rejectClip([&](auto& c) { c.frames[1].ticks = n; });
    rejectClip([](auto& c) { c.frames.resize(4097); });
    for (auto name :
         {"", "a\nb", "\x7f", "\xc2\x80", "\xc2\x9f", "\x80", "\xc0\x80", "\xe0\x80\xa0", "\xed\xa0\x80",
          "\xf0\x80\x80\x80", "\xf4\x90\x80\x80", "\xf5\x80\x80\x80", "\xe1\x80", "\xe1\x80x"})
        rejectClip([&](auto& c) { c.name = name; });
    rejectClip([](auto& c) { c.name = std::string("a\0b", 3); });
    rejectClip([](auto& c) { c.name.assign(129, 'x'); });
    auto clip = strip();
    clip.name = std::string(124, 'x') + "\xf0\x9f\x8c\x8d";
    clip.id = 0x7fffffff;
    const SpriteTimeline t(clip);
    expect(t.frameCount() == 4, "Max ID and exactly 128 UTF-8 bytes");
    constexpr float inf = std::numeric_limits<float>::infinity();
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    for (float n : {inf, -inf, nan}) {
        rejected([&] { (void)t.sample(n, {}); }, "Nonfinite timestamp accepted");
        rejected([&] { (void)t.sample(0, {-1, n, 0}); }, "Nonfinite speed accepted");
        rejected([&] { (void)t.sample(0, {-1, 0, n}); }, "Nonfinite offset accepted");
    }
    rejected([&] { (void)t.sample(0, {-1, 101, 0}); }, "Excess speed accepted");
    rejected([&] { (void)t.sample(0, {-1, 0, -86401}); }, "Excess phase accepted");

    Scene scene;
    scene.spriteClips.push_back(strip());
    scene.entities.push_back(sprite());
    auto& e = scene.entities.front();
    validateSprites(scene);
    e.enabled = false;
    e.spriteClip = 100;
    rejected([&] { validateSprites(scene); }, "Missing disabled reference accepted");
    e.spriteClip = 47;
    e.shape = Shape::Model;
    rejected([&] { validateSprites(scene); }, "Model accepted grid clip");
    e.spriteClip = 0;
    e.flipX = true;
    rejected([&] { validateSprites(scene); }, "Model accepted horizontal flip");
    e.flipX = false;
    e.flipY = true;
    rejected([&] { validateSprites(scene); }, "Model accepted vertical flip");
    e.shape = Shape::Sprite;
    e.flipX = true;
    validateSprites(scene);
    auto s = SpriteLibrary{}.sample(e, 8);
    expect(s.u0 == 1 && s.v0 == 1 && s.u1 == 0 && s.v1 == 0, "Unclipped mirror");
}

void cache() {
    Scene scene;
    SpriteLibrary library;
    const auto before = calls;
    for (int i = 0; i < 32; ++i)
        library.sync(scene.spriteClips);
    expect(before == calls, "Empty sync allocated");
    auto& clips = scene.spriteClips;
    clips = {strip(), {33, "Ordered", 2, 3, 8}};
    library.sync(clips);
    auto e = sprite();
    const auto* old = library.find(47);
    expect(old && library.find(33) && !library.find(0) && !library.find(34), "Sorted ID lookup");
    scene.renderScale = .5f;
    library.sync(clips);
    expect(old == library.find(47), "Unrelated change invalidated cache");
    clips.front().frames[0].ticks = 1;
    expect(library.sample(e, .125).cell == 5, "Source edit mutated snapshot");
    library.sync(clips);
    expect(library.sample(e, .125).cell == 9, "In-place hold edit missed");
    clips.front().frames[1].cell = 4;
    library.sync(clips);
    expect(library.sample(e, .125).cell == 4, "In-place cell edit missed");
    clips.front().fps = 4;
    library.sync(clips);
    expect(library.sample(e, .125).cell == 5, "In-place fps edit missed");
    std::reverse(clips.begin(), clips.end());
    library.sync(clips);
    expect(library.sample(e, .125).cell == 5, "Reordered clip references");
    old = library.find(47);
    clips[1].name.clear();
    rejected([&] { library.sync(clips); }, "Invalid rename missed");
    clips[1] = strip();
    clips[0].id = 47;
    rejected([&] { library.sync(clips); }, "Duplicate IDs accepted");
    expect(library.find(47) == old && old->duration() == 1.75, "Failed sync damaged old library");
    library.clear();
    expect(!library.find(47), "Cleared clip still present");
    rejected([&] { (void)library.sample(e, 0); }, "Missing playback reference accepted");
}

void budgets() {
    SpriteClip big{1, "Longest", 256, 256, 1};
    for (int i = 0; i < 4096; ++i)
        big.frames.push_back({i, 1000000});
    const SpriteTimeline t(big);
    expect(t.totalTicks() == 4096000000ull && t.duration() == 4096000000. && t.frameCount() == 4096,
           "More than INT32_MAX ticks");
    expect(t.sample(t.duration(), {}).frame == 0 &&
               t.sample(std::nextafter(t.duration(), 0.), {}).frame == 4095 &&
               t.sample(2148000000., {}).frame == 2148,
           "Wide prefix search and wrap");
    SpriteLibrary library;
    std::vector<SpriteClip> clips(4096);
    for (std::size_t i = 0; i < clips.size(); ++i) {
        auto& clip = clips[i];
        if (i < 16)
            clip = big;
        else
            clip.rows = clip.columns = 256;
        clip.id = uint32_t(i + 1);
    }
    const auto before = bytes;
    library.sync(clips);
    auto used = bytes - before;
    const auto* implicit = library.find(4096);
    expect(implicit && implicit->frameCount() == 65536 && used < (4u << 20), "Expanded implicit sheets");
    auto e = sprite();
    unsigned long long sum = 0;
    constexpr int count = 262144;
    const auto start = std::chrono::steady_clock::now();
    auto n = calls;
    for (int i = 0; i < 8; ++i)
        library.sync(clips);
    for (int i = 0; i < count; ++i) {
        e.spriteClip = 1 + (i % 4096);
        sum += library.sample(e, (i - count / 2) * 65536.25).cell;
    }
    const auto allocated = calls - n;
    const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start);
    expect(allocated == 0 && sum != 0, "Repeated sync or sampling allocated");
    std::cout << "Max library requested " << used << " bytes, eight cached syncs and " << count
              << " samples in " << ms.count() << " ms, " << allocated << " ordinary new calls\n";
    clips.back().frames.push_back({0, 1});
    rejected([&] { library.sync(clips); }, "Scene accepted 65537 explicit frames");
    clips.back().frames.clear();
    clips.push_back({4097});
    rejected([&] { library.sync(clips); }, "Scene accepted 4097 clips");
    library.sync({});
    expect(!library.find(1), "Empty sync retained old clips");
}
} // namespace

int main() {
    try {
        playback();
        boundaries();
        longClocks();
        validation();
        cache();
        budgets();
        std::cout << checks << " sprite checks passed\n";
    } catch (const std::exception& error) {
        std::cerr << "After " << checks << " checks, " << error.what() << '\n';
        return 1;
    }
}
