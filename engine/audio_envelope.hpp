#pragma once
#include "engine/scene.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>

namespace meridian {
// Stereo PCM16 in sample-amplitude units. The decoder owns the source
// trim and scene start. Envelope positions are relative to the clip.
class AudioEnvelope {
  public:
    static constexpr int rate = 48000;

    explicit AudioEnvelope(const AudioClip& clip) {
        if (!(clip.duration > 0 && clip.duration <= 86400 && clip.gain >= 0 && clip.gain <= 8 &&
              clip.fadeIn >= 0 && clip.fadeIn <= clip.duration && clip.fadeOut >= 0 &&
              clip.fadeOut <= clip.duration && clip.balance >= -1 && clip.balance <= 1))
            throw std::invalid_argument("Invalid audio envelope");
        const auto at = [](float seconds) { return std::llround(double(seconds) * rate); };
        frames_ = at(clip.duration);
        if (!frames_)
            throw std::invalid_argument("Audio clip is shorter than half a sample");
        const int64_t fadeIn = at(clip.fadeIn), fadeOut = at(clip.fadeOut);
        riseEnd_ = fadeIn;
        fallStart_ = frames_ - fadeOut;
        if (riseEnd_ > fallStart_) {
            // The earlier ramp wins while n*(F+R) <= (N-1)*F. The
            // product fits uint64_t because a day has < 2^32 frames.
            const auto lastRise = uint64_t(frames_ - 1) * uint64_t(fadeIn) / uint64_t(fadeIn + fadeOut);
            riseEnd_ = fallStart_ = int64_t(lastRise + 1);
        }
        rise_ = fadeIn ? 1. / double(fadeIn) : 0.;
        fall_ = fadeOut ? 1. / double(fadeOut) : 0.;
        left_ = clip.gain * (1. - std::max(clip.balance, 0.f));
        right_ = clip.gain * (1. + std::min(clip.balance, 0.f));
    }

    [[nodiscard]] int64_t frames() const noexcept { return frames_; }

    // Add one contiguous block. Each frame is a left/right pair. Compute
    // ramps from integer indices so seeking and splitting do not accumulate
    // error. The mixer clamps only after every track has contributed.
    void mix(int64_t first, std::span<const int16_t> pcm, std::span<float> sum) const {
        if (pcm.size() != sum.size() || pcm.size() % 2 || first < 0 || first > frames_ ||
            pcm.size() / 2 > uint64_t(frames_ - first))
            throw std::invalid_argument("Invalid stereo audio block");
        const auto* input = pcm.data();
        auto* output = sum.data();
        if (!riseEnd_ && fallStart_ == frames_ && left_ == right_) {
            // Keep the original vectorizable float multiply-add loop.
            const float gain = float(left_);
            for (std::size_t i = 0; i < pcm.size(); ++i)
                output[i] += gain * input[i];
            return;
        }
        const int64_t end = first + int64_t(pcm.size() / 2);
        const int64_t riseEnd = std::min(end, riseEnd_), fallStart = std::min(end, fallStart_);
        const auto add = [&](double weight) {
            output[0] += float(left_ * weight * input[0]);
            output[1] += float(right_ * weight * input[1]);
            input += 2;
            output += 2;
        };
        for (; first < riseEnd; ++first)
            add(double(first) * rise_);
        for (; first < fallStart; ++first)
            add(1.);
        for (; first < end; ++first)
            add(double(frames_ - 1 - first) * fall_);
    }

  private:
    int64_t frames_, riseEnd_, fallStart_;
    double rise_, fall_, left_, right_;
};

namespace detail {
// Clip storage uses floats. Preserve the host's double cursor through
// conversion, and round the start and length separately, once per clip.
class AudioTimeline {
    int64_t limit_;

  public:
    static int64_t frame(double seconds) {
        if (!(seconds >= 0 && seconds <= 86400))
            throw std::runtime_error("Invalid audio time");
        return std::llround(seconds * AudioEnvelope::rate);
    }

    explicit AudioTimeline(std::optional<double> endSeconds = {})
        : limit_(endSeconds ? frame(*endSeconds) : std::numeric_limits<int64_t>::max()) {}

    // Exclusive end of the playable interval. Zero denotes a clip wholly
    // beyond the scene. Never change the length used for its fade-out.
    [[nodiscard]] int64_t stop(int64_t start, int64_t frames) const noexcept {
        return start >= limit_ ? 0 : start + std::min(frames, limit_ - start);
    }

    [[nodiscard]] bool remaining(std::span<const AudioClip> clips, double time) const {
        const auto cursor = frame(time);
        return std::any_of(clips.begin(), clips.end(), [&](const AudioClip& c) {
            return c.gain > 0 && stop(frame(c.start), frame(c.duration)) > cursor;
        });
    }
};
} // namespace detail
} // namespace meridian
