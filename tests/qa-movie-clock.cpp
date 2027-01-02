// Independent binary32 rounding-cell oracle. The PCM checks call the shared clock,
// timeline and mixer only. No source decoder, device, writer or AAC codec is used.
#include "engine/movie_clock.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <span>
#include <vector>

namespace {
using namespace meridian;
using I = std::int64_t;
constexpr I unit = I{1} << 27, rate = 48000;
unsigned checks, failures;

void check(bool pass, float seconds, int fps, const char* test) {
    ++checks;
    if (!pass && ++failures <= 20)
        std::cerr << "FAIL " << test << " at " << std::hexfloat << seconds << std::defaultfloat << " s "
                  << fps << " fps\n";
}

void probe(float d, int fps) {
    // Every valid scene duration, its predecessor and their midpoint are
    // integer multiples of 2^-27 s. Find the first j for which j/fps rounds
    // to d or higher using integer arithmetic, including a lower midpoint tie.
    const I ticks = I(double(d) * unit);
    const I prev = I(double(std::nextafter(d, 0.f)) * unit);
    const I lower = (ticks + prev) * fps;
    const bool skip = lower % (2 * unit) != 0 || (std::bit_cast<std::uint32_t>(d) & 1u) != 0;
    const I k = lower / (2 * unit) + int(skip);
    const I n = (ticks * rate + unit / 2) / unit;
    const int actual = movieFrameCount(d, fps);
    check(actual == k, d, fps, "binary32 interval count");
    check(actual > 0 && I(actual - 1) * unit < ticks * fps && double(actual - 1) / fps < d, d, fps,
          "last rendered sample strictly before cut");
    const detail::MovieAudioClock scene(fps, double(d)), direct(fps);
    const I nominal = k * rate / fps, end = scene.boundary(k);
    check(end == std::max(nominal, n) && end - nominal <= 7, d, fps, "complete stereo pairs");
    check(scene.boundary(k - 1) < end && end < scene.boundary(k + 1), d, fps, "positive adjacent lengths");
    for (I i : {I{0}, k / 2, k - 1, k, k + 1}) {
        const I expected = i * rate / fps;
        check(direct.boundary(i) == expected && (i == k || scene.boundary(i) == expected), d, fps,
              "unchanged ordinary frame boundaries");
    }
}

void finalPair(float d, int fps, int frames, I wanted, I count) {
    const detail::MovieAudioClock clock(fps, double(d));
    const I first = clock.boundary(frames - 1), end = clock.boundary(frames);
    check(movieFrameCount(d, fps) == frames && first == I(frames - 1) * rate / fps && end == count, d, fps,
          "final block extent");
    // A longer untrimmed clip contains a marker at the last playable pair and
    // loud signal in every subsequent pair. Only the first marker may pass.
    AudioClip clip;
    clip.duration = 3600;
    clip.gain = .5f;
    const AudioEnvelope envelope(clip);
    const I stop = detail::AudioTimeline(double(d)).stop(0, envelope.frames());
    check(stop == wanted && first < stop && stop <= end, d, fps, "timeline resolves final pair");
    if (first < 0 || first >= stop || stop > end || end - first > rate + 7)
        return;
    const auto size = std::size_t(2 * (end - first)), marker = std::size_t(2 * (stop - first - 1));
    std::vector<std::int16_t> input(size);
    std::vector<float> output(size);
    for (auto i = marker; i < size; i += 2) {
        input[i] = 16000;
        input[i + 1] = -12000;
    }
    envelope.mix(first, std::span<const std::int16_t>(input).first(marker + 2),
                 std::span<float>(output).first(marker + 2));
    check(output[marker] == 8000 && output[marker + 1] == -6000, d, fps, "final pair reaches PCM");
    check(std::count(output.begin(), output.end(), 0.f) == I(size - 2), d, fps, "no post-cut contribution");
}
} // namespace

int main() try {
    for (int f = 1; f <= 240; ++f)
        for (int k : {(f + 3) / 4, f, 4 * f + 1, 2048 * f - 1, 2048 * f + 1, 3600 * f - 1, 3600 * f}) {
            const float d = float(double(k) / f);
            for (float value : {std::nextafter(d, 0.f), d, std::nextafter(d, 4000.f)})
                if (value >= .25f && value <= 3600)
                    probe(value, f);
        }
    finalPair(.3f, 30, 9, 14400, 14400);
    finalPair(float(11. / 29), 29, 11, 18207, 18207);
    finalPair(float(241. / 60), 60, 241, 192800, 192800);
    finalPair(3599.890625f, 73, 262793, 172794750, 172795397);
    finalPair(float(97178. / 27), 27, 97178, 172760895, 172760895);
    finalPair(.25f, 29, 8, 12000, 13241);
    // The optional standalone writer accepts a double. Its requested stop
    // can lie beyond the seven-pair bound that applies to stored float scenes.
    const double explicitEnd = std::nextafter(3599.5081787109375, 0.);
    const detail::MovieAudioClock extra(63, explicitEnd);
    check(extra.boundary(226769) == 172776393 && extra.boundary(226770) == I(226770) * rate / 63,
          float(explicitEnd), 63, "thirteen-pair explicit double correction");
    std::cout << checks << " movie clock and uncompressed mix checks, " << failures << " failures\n";
    return failures != 0;
} catch (const std::exception& e) {
    std::cerr << "FAIL movie clock raised " << e.what() << '\n';
    return 1;
}
