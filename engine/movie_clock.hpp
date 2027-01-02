#pragma once
#include "engine/audio_envelope.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>

namespace meridian {
// Treat the exact stored float of a frame boundary as that boundary.
// Adjacent representable durations retain their own coverage. A validated
// scene lasts at least 0.25 s, but the standalone clock accepts shorter cuts.
[[nodiscard]] inline int movieFrameCount(float seconds, int fps) {
    if (!(seconds > 0 && seconds <= 3600 && fps >= 1 && fps <= 240))
        throw std::invalid_argument("Invalid movie duration or frame rate");
    const double product = double(seconds) * fps;
    const int nearest = int(std::round(product));
    return seconds == float(double(nearest) / fps) ? nearest : int(std::ceil(product));
}

namespace detail {
class MovieAudioClock {
    int fps_, finalFrame_ = -1;
    int64_t wanted_ = 0;

  public:
    explicit MovieAudioClock(int fps, std::optional<double> end = {}) : fps_(fps) {
        if (fps < 1 || fps > 240)
            throw std::invalid_argument("Invalid movie frame rate");
        if (end) {
            wanted_ = AudioTimeline::frame(*end);
            if (wanted_ && *end <= 3600)
                finalFrame_ = movieFrameCount(float(*end), fps);
        }
    }

    // A scene's nearest PCM endpoint can exceed the usual floor by up
    // to seven stereo frames. Extend only that boundary. Both adjacent
    // blocks use this same endpoint, including a standalone writer's next
    // frame if it continues beyond the scene.
    [[nodiscard]] int64_t boundary(int64_t completed) const {
        if (completed < 0 || completed > std::numeric_limits<int64_t>::max() / AudioEnvelope::rate)
            throw std::invalid_argument("Invalid movie frame index");
        const auto nominal = completed * AudioEnvelope::rate / fps_;
        return completed == finalFrame_ ? std::max(nominal, wanted_) : nominal;
    }
};
} // namespace detail
} // namespace meridian
