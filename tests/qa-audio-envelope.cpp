// CPU-only reference. Interleaved PCM probes use raw signed 16-bit amplitudes.
#include "engine/scene.hpp"
#include "engine/audio_envelope.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <span>
#include <stdexcept>

namespace {
using namespace meridian;
using Frame = std::int64_t;
using Pcm = std::span<const std::int16_t>;
using Sum = std::span<float>;
static_assert(AudioEnvelope::rate == 48000);
int checks = 0, failures = 0;

void check(bool ok, const char* label, Frame frame = -1) {
    ++checks;
    if (!ok && ++failures <= 12) {
        std::cerr << "FAIL " << label;
        if (frame >= 0)
            std::cerr << " at stereo frame " << frame;
        std::cerr << '\n';
    }
}

template <class F> void rejects(F op, const char* label) {
    try {
        op();
        check(false, label);
    } catch (const std::invalid_argument&) {
        check(true, label);
    }
}

AudioClip clip(float seconds, float in = 0, float out = 0, float balance = 0, float gain = 1) {
    AudioClip c;
    c.duration = seconds;
    c.fadeIn = in;
    c.fadeOut = out;
    c.balance = balance;
    c.gain = gain;
    return c;
}

// All legal clocks are nonnegative. The binary32 significand times 48000
// fits exactly in binary64, including half-frame ties.
Frame frames(float seconds) {
    return static_cast<Frame>(std::floor(48000. * seconds + .5));
}

struct Reference {
    Frame length, attack, release;
    double left, right;

    explicit Reference(const AudioClip& c)
        : length(frames(c.duration)), attack(frames(c.fadeIn)), release(frames(c.fadeOut)),
          left(c.gain * (c.balance > 0 ? 1. - c.balance : 1.)),
          right(c.gain * (c.balance < 0 ? 1. + c.balance : 1.)) {}

    double contribution(Frame n, int channel, std::int16_t pcm) const {
        // Select the smaller fraction with integer cross-products. Both
        // factors are below 2^32, but their product can exceed INT64_MAX.
        std::uint64_t p = 1, q = 1;
        if (n < attack) {
            p = n;
            q = attack;
        }
        const std::uint64_t remaining = length - n - 1;
        if (remaining * q < p * std::uint64_t(release)) {
            p = remaining;
            q = release;
        }
        return (channel ? right : left) * pcm * double(p) / double(q);
    }
};

bool accurate(float result, double term, float seed = 0) {
    // No absolute tolerance. In particular the last positive long-fade tap
    // must survive even with the channel one float step short of full mute.
    return std::abs(result - (term + seed)) <=
           3 * std::numeric_limits<float>::epsilon() * (std::abs(term) + std::abs(double(seed)));
}

void anchors() {
    const AudioClip original;
    check(original.fadeIn == 0 && original.fadeOut == 0 && original.balance == 0, "neutral defaults");
    const AudioEnvelope overlap(clip(.001f, .001f, .001f, .5f, 2));
    constexpr std::array<std::int16_t, 2> pulse{96, -192};
    for (int i = 0; i < 48; ++i) {
        std::array<float, 2> sum{};
        overlap.mix(i, pulse, sum);
        const int steps = std::min(i, 47 - i);
        check(sum[0] == 2 * steps && sum[1] == -8 * steps, "overlap follows the lower ramp", i);
    }
    // Both tracks are well above the final PCM ceiling. A limiter on an
    // individual contribution would destroy this nearly cancelling pair.
    const AudioEnvelope hot(clip(.0625f, .0625f, 0, .75f, 8));
    std::array<float, 2> bus{23, -53};
    constexpr std::array<std::int16_t, 2> up{32767, 32767}, down{-32768, -32768};
    hot.mix(1500, up, bus);
    check(bus[0] == 32790 && bus[1] == 131015, "signed bus retains headroom");
    hot.mix(1500, down, bus);
    check(bus[0] == 22 && bus[1] == -57, "tracks add before final clipping");
}

void probes(const AudioClip& c) {
    const AudioEnvelope mix(c);
    const Reference r(c);
    const Frame n = r.length, a = r.attack, b = n - r.release;
    check(mix.frames() == n, "rounded frame count", n);
    constexpr std::array<std::int16_t, 2> pcm{32767, -32768};
    const std::array<Frame, 22> positions{0,
                                          1,
                                          2,
                                          a - 1,
                                          a,
                                          a + 1,
                                          b - 1,
                                          b,
                                          b + 1,
                                          n / 2 - 1,
                                          n / 2,
                                          n / 2 + 1,
                                          16777215,
                                          16777216,
                                          16777217,
                                          2147483647,
                                          2147483648LL,
                                          2147483649LL,
                                          n - 257,
                                          n - 3,
                                          n - 2,
                                          n - 1};
    for (const auto at : positions) {
        if (at < 0 || at >= n)
            continue;
        std::array<float, 2> sum{};
        mix.mix(at, pcm, sum);
        check(accurate(sum[0], r.contribution(at, 0, pcm[0])) &&
                  accurate(sum[1], r.contribution(at, 1, pcm[1])),
              "sparse absolute ramp and balance reference", at);
    }
}

void clocks() {
    constexpr float half = 1.f / 256; // 187.5 frames
    const float below = std::nextafter(half, 0.f), above = std::nextafter(half, 1.f);
    check(AudioEnvelope(clip(below)).frames() == 187 && AudioEnvelope(clip(half)).frames() == 188 &&
              AudioEnvelope(clip(above)).frames() == 188,
          "half-frame ties round upward");
    probes(clip(.015625f, below, half, -.125f, 3.7f));
    probes(clip(.015625f, above, below, .625f, 7.25f));
    // The helper also accepts short fragments below the scene's 1 ms minimum.
    for (int n : {1, 2, 3, 7, 48, 49, 127, 513}) {
        const float d = n / 48000.f;
        probes(clip(d, d, d, 0, 8));
        probes(clip(d, 1.f / 100000, 1.f / 90000, -1));
        probes(clip(d, 1.f / 90000, 1.f / 100000, 1));
    }
    const float faint = std::nextafter(1.f, 0.f);
    for (const float d : {std::nextafter(3600.f, 0.f), std::nextafter(86400.f, 0.f), 86400.f}) {
        probes(clip(d, d, d, faint, .875f));
        probes(clip(d, d, d, -faint, .875f));
        probes(clip(d, 0, d, 0, .3f));
        probes(clip(d, d, 0, 0, .3f));
    }
}

void partitions(AudioClip c, bool legacy) {
    constexpr std::size_t n = 3000, guard = 5, count = n * 2 + guard * 2;
    std::array<std::int16_t, count> pcm{};
    std::array<float, count> seed{};
    for (std::size_t i = 0; i < count; ++i) {
        pcm[i] = std::int16_t(int((9973 * i + 173) % 65536) - 32768);
        seed[i] = float(int(i % 211) - 105) * .3125f;
    }
    const auto source = pcm;
    const Reference ref(c);
    const AudioEnvelope mix(c);
    auto whole = seed;
    mix.mix(0, Pcm{pcm}.subspan(guard, 2 * n), Sum{whole}.subspan(guard, 2 * n));
    auto expected = seed;
    bool ok = true;
    for (std::size_t i = guard; i < count - guard; ++i) {
        const std::size_t j = i - guard;
        if (legacy)
            expected[i] += c.gain * pcm[i]; // Original Windows and Linux operation.
        else
            ok &= accurate(whole[i], ref.contribution(Frame(j / 2), int(j % 2), pcm[i]), seed[i]);
    }
    check(legacy ? std::memcmp(expected.data(), whole.data(), count * sizeof(float)) == 0 : ok,
          legacy ? "gain-only path exactly preserves old arithmetic"
                 : "all samples against independent ramps");
    check(std::equal(seed.begin(), seed.begin() + guard, whole.begin()) &&
              std::equal(seed.end() - guard, seed.end(), whole.end() - guard),
          "whole span canaries");

    // The decoder and the bus may have different offsets. Reassemble in
    // reverse to exercise seeks into both ramps and both sides of the crossing.
    c.start = 3599.5f;
    c.trim = 86399.5f;
    const AudioEnvelope seek(c);
    auto split = seed;
    auto wanted = seed;
    std::size_t end = n;
    for (const std::size_t first : {2999, 2753, 2250, 2048, 1637, 1636, 1635, 1125, 997, 129, 1, 0}) {
        const auto offset = guard + 2 * first, size = 2 * (end - first);
        seek.mix(Frame(first), Pcm{pcm}.subspan(offset, size), Sum{split}.subspan(offset, size));
        std::copy_n(whole.data() + offset, size, wanted.data() + offset);
        check(std::memcmp(wanted.data(), split.data(), count * sizeof(float)) == 0,
              "backward seek preserves unwritten bus and exact samples", Frame(first));
        end = first;
    }
    std::array<float, 9> small{};
    std::copy_n(seed.data() + guard + 2 * 1635, 6, small.data() + 2);
    seek.mix(1635, Pcm{pcm}.subspan(guard + 2 * 1635, 6), Sum{small}.subspan(2, 6));
    check(std::memcmp(small.data() + 2, whole.data() + guard + 2 * 1635, 6 * sizeof(float)) == 0 &&
              small[0] == 0 && small[1] == 0 && small[8] == 0,
          "repeated seek at independent destination offset");
    check(pcm == source, "input and its guards are immutable");
}

void ranges() {
    const AudioEnvelope mix(clip(86400, 0, 86400));
    constexpr Frame end = 4147200000LL;
    const std::array<std::int16_t, 8> pcm{12, -53, 98, 7, 655, -352, -4, 1};
    // A 24-hour release at N-4 is below one binary32 ULP at unit level.
    // Start the leading channels at zero so a valid contribution is observable.
    std::array<float, 8> bus{0, 0, 8, 0, 187, -1, 98, -24};
    const auto seed = bus;
    auto bad = [&](Frame first, std::size_t read, std::size_t write) {
        rejects([&] { mix.mix(first, Pcm{pcm}.first(read), Sum{bus}.first(write)); },
                "invalid frame range or interleaving");
        check(bus == seed, "invalid request cannot commit a valid prefix");
    };
    mix.mix(0, {}, {});
    mix.mix(end, {}, {});
    check(bus == seed && mix.frames() == end, "empty requests at both legal bounds");
    bad(-1, 0, 0);
    bad(end + 1, 0, 0);
    bad(-1, 2, 2);
    bad(end, 2, 2);
    bad(end - 3, 8, 8);
    bad(std::numeric_limits<Frame>::min(), 8, 8);
    bad(std::numeric_limits<Frame>::max(), 8, 8);
    bad(0, 5, 5);
    bad(0, 8, 6);
    bad(0, 6, 8);
    bad(0, 0, 2);
    bad(0, 2, 0);
    mix.mix(end - 4, pcm, bus);
    check(bus[0] > seed[0] && bus[1] < seed[1] && bus[6] == seed[6] && bus[7] == seed[7],
          "valid last four frames still accessible after rejection");
}

void invalid() {
    const float inf = std::numeric_limits<float>::infinity();
    auto bad = [](AudioClip c) { rejects([&] { (void)AudioEnvelope(c); }, "invalid clip parameter"); };
    for (const float x : {inf, -inf, std::numeric_limits<float>::quiet_NaN()}) {
        for (const auto member : {&AudioClip::duration, &AudioClip::gain, &AudioClip::fadeIn,
                                  &AudioClip::fadeOut, &AudioClip::balance}) {
            AudioClip c;
            c.*member = x;
            bad(c);
        }
    }
    for (const float seconds :
         {-1.f, 0.f, 1.f / 100000, std::nextafter(86400.f, inf), std::numeric_limits<float>::max()})
        bad(clip(seconds));
    for (const float x : {-.000001f, std::nextafter(1.f, inf)}) {
        bad(clip(1, x));
        bad(clip(1, 0, x));
    }
    for (const float x : {-1.f, std::nextafter(8.f, inf)})
        bad(clip(1, 0, 0, 0, x));
    bad(clip(1, 0, 0, std::nextafter(-1.f, -inf)));
    bad(clip(1, 0, 0, std::nextafter(1.f, inf)));
}
} // namespace

int main() {
    anchors();
    clocks();
    for (const float gain : {0.f, .7f, 1.f, 8.f})
        partitions(clip(.0625f, 0, 0, 0, gain), true);
    partitions(clip(.0625f, .046875f, .0390625f, -.625f, 3.7f), false);
    partitions(clip(.0625f, 0, 0, .34f, 1.125f), false);
    ranges();
    invalid();
    std::cout << "Audio envelope QA " << checks << " checks, " << failures << " failures\n";
    return failures ? 1 : 0;
}
