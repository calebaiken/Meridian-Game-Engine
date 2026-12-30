#include "engine/playback.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace meridian {
Playback::Playback(const Scene& authored, PlaybackMode mode) : authored_(authored), mode_(mode) {
    if (mode != PlaybackMode::Simulation && mode != PlaybackMode::Sequence)
        throw std::invalid_argument("Unknown playback mode");
    validate(authored_);
    restart();
}

double Playback::time() const noexcept {
    return mode_ == PlaybackMode::Sequence ? scene_.sampleTime : runtime_.time();
}

double Playback::mediaTime() const noexcept {
    return time() + pending_;
}

bool Playback::ended() const noexcept {
    return mode_ == PlaybackMode::Sequence && time() >= authored_.duration;
}

void Playback::requireIdle() const {
    if (updating_)
        throw std::logic_error("Cannot change playback from a runtime callback");
}

void Playback::pause(bool paused) {
    requireIdle();
    paused_ = paused;
    // A focus pause also discards a tap queued before the first tick.
    // releaseAll() alone would leave both transient edges pending.
    if (paused)
        runtime_.input.clear();
}

void Playback::restart() {
    requireIdle();
    runtime_.reset();
    scene_ = authored_;
    scene_.sampleTime = 0;
    pending_ = 0;
    paused_ = false;
    if (mode_ == PlaybackMode::Sequence)
        seek(0);
}

void Playback::sample(double seconds) {
    // Tracks retain their authored keys. Every sample is absolute, including
    // backward seeks. The renderer reads sampleTime for sprites and rig poses.
    sampleTransforms(scene_, seconds);
    scene_.camera = sampleCamera(authored_, seconds);
}

void Playback::seek(double seconds) {
    requireIdle();
    if (mode_ != PlaybackMode::Sequence)
        throw std::logic_error("Only sequences support absolute seeking");
    if (!std::isfinite(seconds))
        throw std::invalid_argument("Sequence time must be finite");
    carry_ = previousDelta_ = 0;
    sample(std::clamp(seconds, 0., double(authored_.duration)));
}

double Playback::deltaError(double dt) {
    // Five rounded 1/24 deltas sum to the double just before 5/24. Detect
    // only the exact reciprocal of an integer rate, never its neighbors.
    if (dt != previousDelta_) {
        previousDelta_ = dt;
        deltaError_ = 0;
        if (dt >= .001 && dt <= 1) {
            const auto hz = static_cast<unsigned>(1. / dt + .5);
            // Recover the division remainder without rounding dt * hz first.
            // Keeping it across rate changes also fixes 1/24 + 8/48 = 5/24.
            if (dt == 1. / hz)
                deltaError_ = std::fma(-dt, double(hz), 1.) / hz;
        }
    }
    return deltaError_;
}

PlaybackAdvance Playback::simulate(bool singleTick, double seconds, unsigned maxTicks) {
    struct Restore {
        bool& flag;
        ~Restore() { flag = false; }
    } restore{updating_};
    updating_ = true;
    if (singleTick) {
        runtime_.step(scene_);
        return {1, 0};
    }

    // Keep one remainder across both advance methods. Runtime::step owns
    // the completed clock, the callbacks, action sampling and contacts.
    // Use the same admission limit and tick tolerance as Runtime::advance.
    const double accepted = std::min(seconds, .25);
    PlaybackAdvance result{0, seconds - accepted};
    pending_ += accepted;
    for (;;) {
        // A callback can change the next rate. Merely clipping the incoming
        // delta to maxTicks / initialHz cannot enforce a hard work bound.
        const double tick = 1. / std::clamp(scene_.physics.hz, 1, 1000);
        if (pending_ + tick * 1e-9 < tick)
            return result;
        if (result.ticks == maxTicks) {
            const double whole = std::max(1., std::floor(pending_ / tick + 1e-9));
            const double dropped = std::min(pending_, whole * tick);
            pending_ -= dropped;
            result.droppedSeconds += dropped;
            return result;
        }
        pending_ = std::max(0., pending_ - tick);
        runtime_.step(scene_);
        ++result.ticks;
    }
}

void Playback::advance(double dt) {
    (void)advanceRealtime(dt, std::numeric_limits<unsigned>::max());
}

PlaybackAdvance Playback::advanceRealtime(double dt, unsigned maxTicks) {
    requireIdle();
    if (!maxTicks)
        throw std::invalid_argument("Playback tick budget must be positive");
    if (paused_ || ended() || !std::isfinite(dt) || dt <= 0)
        return {};
    if (mode_ == PlaybackMode::Simulation)
        return simulate(false, dt, maxTicks);
    const double duration = authored_.duration;
    if (dt >= duration) {
        seek(duration);
        return {};
    }
    const double now = time();
    const auto elapsed = detail::addSeconds({now, carry_}, {dt, deltaError(dt)});
    const double next = std::min(elapsed.value, duration);
    carry_ = next == duration ? 0 : elapsed.residual;
    if (next != now)
        sample(next);
    return {};
}

void Playback::step() {
    requireIdle();
    if (mode_ != PlaybackMode::Simulation || !paused_)
        throw std::logic_error("Single stepping requires a paused simulation");
    simulate(true, 0, 1);
}
} // namespace meridian
