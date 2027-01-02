#include "engine/audio_envelope.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <limits>
#include <new>
#include <stdexcept>
#include <string_view>

namespace {
// Ordinary C++ allocation requests on the calling thread.
thread_local std::size_t allocations = 0;
} // namespace
void* operator new(std::size_t bytes) {
    if (auto* p = std::malloc(bytes ? bytes : 1)) {
        ++allocations;
        return p;
    }
    throw std::bad_alloc{};
}
void* operator new[](std::size_t bytes) {
    return ::operator new(bytes);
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
std::size_t checks = 0;
void require(bool ok, const char* why) {
    ++checks;
    if (!ok)
        throw std::runtime_error(why);
}
void reject(auto operation) {
    try {
        operation();
    } catch (const std::invalid_argument&) {
        ++checks;
        return;
    }
    throw std::runtime_error("invalid input accepted");
}
bool identical(float a, float b) {
    return std::bit_cast<uint32_t>(a) == std::bit_cast<uint32_t>(b);
}
void legacy(float gain, std::span<const int16_t> input, std::span<float> output) {
    for (int64_t i = 0; i < int64_t(input.size()); ++i)
        output[i] += gain * input[i];
}
void fill(std::span<int16_t> pcm) {
    for (std::size_t i = 0; i < pcm.size(); ++i)
        pcm[i] = int16_t(int((i * 40503 + 12345) % 65536) - 32768);
    pcm[0] = -32768;
    pcm[1] = 32767;
}

void defaults() {
    std::array<int16_t, 4096> input;
    fill(input);
    std::array<float, 4096> expected{}, actual{};
    AudioClip clip;
    clip.start = 3600;
    clip.trim = 86400;
    clip.duration = 86400;
    for (float gain : {-0.f, 0.f, 1.f, .137f, 3.14159f, 8.f}) {
        clip.gain = gain;
        for (float fade : {-0.f, 0.f, .000001f}) {
            clip.balance = -0.f;
            clip.fadeIn = clip.fadeOut = fade; // Both round to zero frames.
            legacy(gain, input, expected);
            const auto before = allocations;
            const AudioEnvelope envelope(clip);
            envelope.mix(envelope.frames() - 2048, input, actual);
            require(allocations == before, "default construction or mixing allocated");
            require(std::equal(expected.begin(), expected.end(), actual.begin(), identical),
                    "legacy gain arithmetic changed");
        }
    }
}

// Direct definition with two independent divisions. Test the whole
// interval against two reverse-order seeks at every overlap geometry.
void block(const AudioClip& clip, int64_t n, int64_t f, int64_t r, int64_t first, std::size_t count) {
    std::array<int16_t, 64> input;
    fill(input);
    std::array<float, 64> whole{}, split{};
    const auto samples = std::span(input).first(2 * count);
    const auto output = std::span(split).first(samples.size());
    const auto pivot = 2 * (count / 2);
    const auto before = allocations;
    const AudioEnvelope envelope(clip);
    require(envelope.frames() == n, "duration rounding");
    envelope.mix(first, samples, std::span(whole).first(samples.size()));
    envelope.mix(first + int64_t(pivot / 2), samples.subspan(pivot), output.subspan(pivot));
    envelope.mix(first, samples.first(pivot), output.first(pivot));
    require(allocations == before, "mix allocated");
    require(std::equal(whole.begin(), whole.end(), split.begin(), identical), "split seek changed output");
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const auto k = first + int64_t(i / 2);
        const double head = f ? double(k) / double(f) : 1.;
        const double tail = r ? double(n - k - 1) / double(r) : 1.;
        const double channel = std::min(1., 1. + (i % 2 ? clip.balance : -clip.balance));
        const double expected = input[i] * double(clip.gain) * channel * std::min({1., head, tail});
        require(std::abs(whole[i] - expected) <= std::numeric_limits<float>::epsilon() * std::abs(expected),
                "envelope differs from the frame definition");
    }
}
void ramps() {
    AudioClip clip;
    clip.gain = 1.875f;
    constexpr float balance[] = {0, -1, 1, -.125f, .5f};
    for (int n = 1; n <= 32; ++n) {
        clip.duration = float(n) / 48000;
        for (int f = 0; f <= n; ++f)
            for (int r = 0; r <= n; ++r) {
                clip.fadeIn = float(f) / 48000;
                clip.fadeOut = float(r) / 48000;
                clip.balance = balance[(f + 2 * r + n) % 5];
                block(clip, n, f, r, 0, n);
            }
    }
    // Exact 187.5-frame durations round up. Probe the switch between ramps.
    clip.duration = 1.f / 128;
    clip.fadeIn = clip.fadeOut = 1.f / 256;
    clip.balance = -.375f;
    block(clip, 375, 188, 188, 173, 32);
    clip.duration = 1.f / 256;
    block(clip, 188, 188, 188, 156, 32);

    // (N-1)*F exceeds signed 64-bit range. The last nonzero fade sample
    // must remain distinct from silence after a full day.
    clip.duration = clip.fadeIn = clip.fadeOut = 86400;
    clip.balance = std::nextafter(1.f, 0.f);
    constexpr int64_t n = 4147200000LL;
    for (int64_t first : {int64_t(0), n / 2 - 8, int64_t(1) << 31, n - 16})
        block(clip, n, n, n, first, 16);
}

void timeline() {
    using Timeline = detail::AudioTimeline;
    constexpr double day = 86400.;
    constexpr int64_t fullDay = 4147200000LL;
    const Timeline open;
    require(Timeline::frame(-0.) == 0 && Timeline::frame(day) == fullDay, "timeline endpoints");
    require(Timeline::frame(3599.000125) == 172752006, "playback cursor narrowed to binary32");
    require(Timeline::frame(86399.00390625) == 4147152188LL, "near-day seek precision");
    require(Timeline::frame(std::nextafter(1. / 256, 0.)) == 187 && Timeline::frame(1. / 256) == 188 &&
                Timeline::frame(std::nextafter(1. / 256, 1.)) == 188,
            "half-sample seek boundary");
    require(open.stop(fullDay, fullDay) == 2 * fullDay, "unbounded clip end overflow");
    for (double t :
         {std::nextafter(0., -1.), std::nextafter(day, day + 1), std::numeric_limits<double>::quiet_NaN(),
          std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()}) {
        for (int type : {0, 1}) {
            bool invalid = false;
            try {
                if (type)
                    (void)Timeline(t);
                else
                    (void)Timeline::frame(t);
            } catch (const std::runtime_error&) {
                invalid = true;
            }
            require(invalid, "invalid timeline value accepted");
        }
    }
    std::array<AudioClip, 1> clips;
    auto& c = clips[0];
    c.start = c.trim = c.duration = 1.f / 256;
    const auto start = Timeline::frame(c.start), trim = Timeline::frame(c.trim);
    require(start == 188 && trim == 188, "nonintegral clip offsets");
    require(open.remaining(clips, 375. / 48000) && !open.remaining(clips, 376. / 48000),
            "independently rounded final sample lost");
    c.gain = -0.f;
    require(!open.remaining(clips, 0), "negative zero gain must not wake the device");
    c.gain = 1;
    c.start = .265625f;
    c.duration = .25f;
    const Timeline bounded(.25);
    require(!bounded.remaining(clips, 0) && open.remaining(clips, 0), "post-scene cue in movie padding");
    require(!Timeline(0.).remaining(clips, 0), "empty scene became audible");

    // The encoded frame ends at 13241 samples for 8 frames at 29 fps.
    // Preserve the original N and its fade, even when the decoded source
    // or scene provides only a prefix of that interval.
    c.start = .125f;
    c.fadeOut = c.duration;
    const AudioEnvelope env(c);
    const auto first = Timeline::frame(c.start);
    const auto limit = bounded.stop(first, env.frames());
    require(env.frames() == 12000 && limit == 12000 && open.stop(first, env.frames()) == 18000,
            "scene cutoff changed the authored duration");
    require(bounded.remaining(clips, 11999. / 48000) && !bounded.remaining(clips, .25),
            "exclusive scene end");
    const std::array<int16_t, 2> input{12000, -12000};
    std::array<float, 2> out{};
    env.mix(limit - 1 - first, input, out);
    require(out[0] == 6000 && out[1] == -6000, "scene must not retime the tail");
    out.fill(0);
    env.mix(99, input, out);
    require(out[0] == 11900 && out[1] == -11900, "short source must not retime the tail");
    const auto before = allocations;
    for (int i = 0; i < 100; ++i)
        require(open.remaining(clips, 0) && bounded.stop(first, env.frames()) == limit, "timeline drift");
    require(allocations == before, "timeline lookups allocated");
}

void contracts() {
    AudioClip clip;
    clip.gain = 8;
    clip.balance = .5f;
    const AudioEnvelope env(clip);
    std::array<float, 2> sum{7, -4};
    env.mix(0, std::array<int16_t, 2>{30000, -30000}, sum);
    require(sum[0] == 120007 && sum[1] == -240004, "clamped before track summation");
    env.mix(0, std::array<int16_t, 2>{-30000, 30000}, sum);
    require(sum[0] == 7 && sum[1] == -4, "track cancellation");
    env.mix(env.frames(), {}, {});
    const std::array<int16_t, 2> pair{1, 2};
    for (int64_t first : {int64_t(-1), env.frames(), std::numeric_limits<int64_t>::min(),
                          std::numeric_limits<int64_t>::max()})
        reject([&] { env.mix(first, pair, sum); });
    reject([&] { env.mix(0, pair, {}); });
    reject([&] { env.mix(0, std::span(pair).first(1), std::span(sum).first(1)); });
    require(sum[0] == 7 && sum[1] == -4, "invalid block modified destination");
    for (auto field : {&AudioClip::duration, &AudioClip::gain, &AudioClip::fadeIn, &AudioClip::fadeOut,
                       &AudioClip::balance}) {
        for (float bad : {-2.f, 90000.f, std::numeric_limits<float>::quiet_NaN(),
                          std::numeric_limits<float>::infinity()}) {
            auto invalid = clip;
            invalid.*field = bad;
            reject([&] { (void)AudioEnvelope(invalid); });
        }
    }
    clip.duration = .000001f;
    reject([&] { (void)AudioEnvelope(clip); });
}

// CPU mixing only. Rotate order to limit scheduling bias, consume every
// output and report per-block costs without a machine-dependent speed gate.
void benchmark() {
    using Clock = std::chrono::steady_clock;
    constexpr std::size_t frames = 2048, repeats = 64, warmups = 8, rounds = 64;
    constexpr std::array names{"legacy", "center", "balance", "ramp", "overlap"};
    std::array<int16_t, 2 * frames> input;
    fill(input);
    AudioClip clip;
    clip.gain = 1.375f;
    const AudioEnvelope flat(clip);
    clip.balance = -.25f;
    const AudioEnvelope balanced(clip);
    clip.fadeIn = .25f;
    const AudioEnvelope ramp(clip);
    clip.fadeIn = clip.fadeOut = 1;
    const AudioEnvelope overlap(clip);
    const std::array envelopes{flat, flat, balanced, ramp, overlap};
    std::array<std::array<double, rounds>, names.size()> times{};
    std::array<double, names.size()> digest{};
    std::array<float, 2 * frames> sum{};
    const auto before = allocations;
    for (std::size_t r = 0; r < warmups + rounds; ++r)
        for (std::size_t j = 0; j < names.size(); ++j) {
            const auto k = (r + j) % names.size();
            sum.fill(0);
            const int64_t first = k == 4 ? 23000 : 0;
            const auto start = Clock::now();
            for (std::size_t sequence = 0; sequence < repeats; ++sequence) {
                if (!k)
                    legacy(clip.gain, input, sum);
                else
                    envelopes[k].mix(first, input, sum);
            }
            const auto elapsed = std::chrono::duration<double, std::micro>(Clock::now() - start).count();
            for (float value : sum)
                digest[k] += value;
            if (r >= warmups)
                times[k][r - warmups] = elapsed / repeats;
        }
    const auto calls = allocations - before;
    require(!calls && digest[0] == digest[1], "benchmark allocated or changed the legacy result");
    std::cout << "path,frames,repeats,warmups,rounds,median_us,p95_us,new_calls,checksum\n"
              << std::fixed << std::setprecision(6);
    for (std::size_t i = 0; i < names.size(); ++i) {
        auto& t = times[i];
        std::sort(t.begin(), t.end());
        std::cout << names[i] << ',' << frames << ',' << repeats << ',' << warmups << ',' << rounds << ','
                  << (t[rounds / 2 - 1] + t[rounds / 2]) / 2 << ',' << t[(95 * rounds + 99) / 100 - 1] << ','
                  << calls << ',' << digest[i] << '\n';
    }
}
} // namespace

int main(int argc, char** argv) try {
    if (argc > 2 || (argc == 2 && std::string_view(argv[1]) != "--bench"))
        throw std::invalid_argument("Expected no arguments or --bench");
    defaults();
    contracts();
    timeline();
    ramps();
    if (argc == 2)
        benchmark();
    else
        std::cout << checks << " audio envelope checks passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "Audio envelope failure after " << checks << " checks. " << e.what() << '\n';
    return 1;
}
