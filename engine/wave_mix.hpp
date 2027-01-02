#pragma once
#include "engine/audio_envelope.hpp"
#include "engine/files.hpp"
#include <array>
#include <bit>
#include <cstring>

namespace meridian::detail {
// Stereo samples in the same signed 16-bit format used by the live mixer.
// The count is known up front, so no seek or in-memory copy of the mix is needed.
template <class Mixer>
int64_t writeMix(const std::string& path, const std::vector<AudioClip>& clips, double duration) {
    static_assert(std::endian::native == std::endian::little);
    const auto dest = localFile(path);
    if (!hasExtension(dest, ".wav") || fs::exists(dest))
        throw std::runtime_error("Choose a new local .wav file");
    if (clips.empty() || !(duration > 0 && duration <= 3600))
        throw std::invalid_argument("Mix requires audio clips and a valid sequence duration");
    const int64_t frames = AudioTimeline::frame(duration);
    if (frames == 0)
        throw std::invalid_argument("Mix is shorter than half a sample");
    Mixer mix(clips, AudioTimeline(duration));
    AtomicOutput output(dest);
    constexpr uint32_t rate = AudioEnvelope::rate, stride = 4;
    const auto bytes = uint32_t(frames * stride);
    std::array<uint8_t, 44> header{};
    auto put = [&](std::size_t at, auto value) { std::memcpy(header.data() + at, &value, sizeof value); };
    std::memcpy(header.data(), "RIFF", 4);
    put(4, uint32_t(36 + bytes));
    std::memcpy(header.data() + 8, "WAVEfmt ", 8);
    put(16, uint32_t(16));
    put(20, uint16_t(1)); // PCM
    put(22, uint16_t(2)); // stereo
    put(24, rate);
    put(28, rate * stride);
    put(32, uint16_t(stride));
    put(34, uint16_t(16));
    std::memcpy(header.data() + 36, "data", 4);
    put(40, bytes);
    output.write(header.data(), header.size());
    std::array<int16_t, 8192> samples;
    for (int64_t first = 0; first < frames;) {
        const auto last = std::min(frames, first + int64_t(samples.size() / 2));
        mix.render(first, last, samples.data());
        output.write(samples.data(), std::size_t(last - first) * stride);
        first = last;
    }
    output.finish();
    return frames;
}
} // namespace meridian::detail
