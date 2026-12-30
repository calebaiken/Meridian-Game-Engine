#pragma once
#include "engine/media.hpp"
#include "engine/playback.hpp"
#include <algorithm>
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
    void start(const Playback& p) {
        const auto& tracks = p.scene().audio;
        const double start = p.mediaTime();
        if (failed_ || start > 86400 || std::none_of(tracks.begin(), tracks.end(), [&](const AudioClip& c) {
                return c.gain > 0 && double(c.start) + c.duration > start;
            }))
            return;
        try {
            if (!device_)
                device_ = std::make_unique<Media>();
            device_->play(tracks, float(start));
            started_ = true;
        } catch (const std::exception&) {
            device_.reset();
            failed_ = true;
        }
    }
};
} // namespace meridian::player
