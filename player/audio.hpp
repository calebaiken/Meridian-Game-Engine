#pragma once
#include "engine/audio_envelope.hpp"
#include "engine/media.hpp"
#include "engine/playback.hpp"
#include <exception>
#include <memory>
#include <utility>

namespace meridian::player {
// The interactive hosts share the same lazy mix and failure state.
// Snapshots never construct this object.
class Audio {
    std::unique_ptr<Media> device_;
    bool started_ = false;
    bool failed_ = false;

  public:
    bool failed() const { return failed_; }
    void stop() {
        if (!std::exchange(started_, false))
            return;
        try {
            device_->stop();
        } catch (const std::exception&) {
            failed_ = true;
        }
    }
    void start(const Playback& p, bool sequence) {
        const auto& tracks = p.scene().audio;
        const double start = p.mediaTime();
        if (failed_ || start > 86400)
            return;
        try {
            std::optional<double> end;
            if (sequence)
                end = p.scene().duration;
            if (!detail::AudioTimeline(end).remaining(tracks, start))
                return;
            if (!device_)
                device_ = std::make_unique<Media>();
            device_->play(tracks, start, end);
            started_ = true;
        } catch (const std::exception&) {
            device_.reset();
            failed_ = true;
        }
    }
};
} // namespace meridian::player
