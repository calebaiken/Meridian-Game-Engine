#pragma once
#include "engine/playback.hpp"
#include "engine/tick_clock.hpp"
#include <algorithm>
#include <utility>

namespace meridian::player {
enum class Command { Toggle, Restart, Mute, Back, Forward };

// A single late frame can be resynchronized. Consecutive stalls would
// otherwise repeatedly stop and prime the decoder on the UI thread.
class AudioRecovery {
    detail::ClockSeconds stable_{1, 0};
    bool suspended_ = false;

  public:
    bool suspended() const { return suspended_; }
    void reset() {
        stable_ = {1, 0};
        suspended_ = false;
    }
    // True means the host should resynchronize after a stable second.
    bool update(double elapsed, bool dropped) {
        if (dropped) {
            suspended_ = stable_.value < 1;
            stable_ = {};
        } else if (stable_.value < 1 && elapsed > 0) {
            stable_ = detail::addSeconds(stable_, {elapsed, 0});
            // Wall time only. Reciprocals such as 1/49 can add up to the
            // preceding double, far below one nanosecond of clock resolution.
            if (stable_.value >= std::nextafter(1., 0.)) {
                stable_ = {1, 0};
                return std::exchange(suspended_, false);
            }
        }
        return false;
    }
};

// Translate host actions into playback operations. The renderer and audio
// device consume these transitions once, outside the native window callback.
class Transport {
  public:
    Transport(Playback& playback, PlaybackMode mode, bool mute)
        : p_(playback), sequence_(mode == PlaybackMode::Sequence), muted_(mute) {}
    bool running() const { return !p_.paused() && !p_.ended(); }
    bool sequence() const { return sequence_; }
    bool muted() const { return muted_; }
    bool consumeReset() { return std::exchange(reset_, false); }
    void loseFocus() {
        p_.pause(true);
        reset_ = true;
    }
    bool apply(Command command) {
        switch (command) {
        case Command::Toggle:
            if (p_.ended())
                p_.restart();
            else
                p_.pause(!p_.paused());
            break;
        case Command::Restart:
            p_.restart();
            break;
        case Command::Mute:
            if (p_.scene().audio.empty())
                return false;
            muted_ = !muted_;
            break;
        case Command::Forward:
        case Command::Back:
            if (sequence_) {
                p_.seek(p_.time() + (command == Command::Forward ? 5 : -5));
            } else if (command == Command::Forward && p_.paused()) {
                p_.step();
            } else {
                return false;
            }
            break;
        }
        reset_ = true;
        return true;
    }
    bool advance(double elapsed) {
        if (!running())
            return false;
        const auto previous = p_.time();
        // At least one 30 Hz frame's worth of authored ticks, with a hard
        // ceiling even if a callback subsequently raises the tick rate.
        unsigned hz = unsigned(std::clamp(p_.scene().physics.hz, 1, 1000));
        auto frame = p_.advanceRealtime(elapsed, std::max(8u, (hz + 29u) / 30u));
        if (p_.ended() || frame.droppedSeconds > 0)
            reset_ = true;
        return p_.time() != previous;
    }

  private:
    Playback& p_;
    bool sequence_, muted_, reset_ = true;
};
} // namespace meridian::player
