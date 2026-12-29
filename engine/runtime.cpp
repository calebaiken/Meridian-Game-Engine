#include "engine/runtime.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace meridian {

void ActionInput::set(std::string_view name, bool down) {
    auto it = actions_.find(name);
    if (it == actions_.end()) {
        if (!down)
            return;
        it = actions_.try_emplace(std::string(name)).first;
    }
    State& state = it->second.pending;
    if (state.down == down)
        return;
    state.down = down;
    if (down)
        state.press = true;
    else
        state.release = true;
}

void ActionInput::releaseAll() {
    for (auto& [name, action] : actions_) {
        State& state = action.pending;
        if (state.down) {
            state.down = false;
            state.release = true;
        }
    }
}

ActionInput::State ActionInput::read(std::string_view name) const {
    const auto it = actions_.find(name);
    if (it == actions_.end())
        return {};
    return ticking_ ? it->second.current : it->second.pending;
}

bool ActionInput::held(std::string_view name) const {
    return read(name).down;
}
bool ActionInput::pressed(std::string_view name) const {
    return read(name).press;
}
bool ActionInput::released(std::string_view name) const {
    return read(name).release;
}

void ActionInput::beginTick() {
    ticking_ = true;
    for (auto& [name, action] : actions_) {
        action.current = action.pending;
        action.pending.press = action.pending.release = false;
    }
}

namespace {
double period(const Scene& scene) {
    return 1.0 / std::clamp(scene.physics.hz, 1, 1000);
}
bool earlier(const Contact& x, const Contact& y) {
    return x.a < y.a || (x.a == y.a && x.b < y.b);
}
} // namespace

void Runtime::ensureIdle() const {
    if (input.ticking_)
        throw std::logic_error("Cannot advance or reset the runtime from a tick callback");
}

void PhysicsTotals::record(const PhysicsStats& stats, std::uint64_t completedTick) {
    substepTicks += stats.substepLimit;
    sweepTicks += stats.sweepLimit;
    spinTicks += stats.spinLimit;
    angularSweepTicks += stats.angularSweepLimit;
    angularSweeps += stats.angularSweeps;
    if (!firstTick && (stats.substepLimit || stats.sweepLimit || stats.spinLimit || stats.angularSweepLimit))
        firstTick = completedTick;
}

void Runtime::reset() {
    ensureIdle();
    physics.reset();
    previous_.clear();
    input.actions_.clear();
    ticks_ = rateTicks_ = 0;
    totals_ = {};
    clockHz_ = 0;
    time_ = remainder_ = rateStart_ = clockError_ = 0;
}

int Runtime::advance(Scene& scene, double seconds) {
    ensureIdle();
    if (!std::isfinite(seconds) || seconds <= 0)
        return 0;
    remainder_ += std::min(seconds, 0.25);
    int count = 0;
    for (;;) {
        const double dt = period(scene);
        if (remainder_ + dt * 1e-9 < dt)
            return count;
        remainder_ = std::max(0.0, remainder_ - dt);
        runTick(scene, dt);
        ++count;
    }
}

void Runtime::step(Scene& scene) {
    ensureIdle();
    runTick(scene, period(scene));
}

std::size_t Runtime::sensorCount() const {
    return std::count_if(physics.contacts.begin(), physics.contacts.end(),
                         [](const Contact& c) { return c.sensor; });
}

void Runtime::advanceClock(int hz) {
    hz = std::clamp(hz, 1, 1000);
    // Derive elapsed time from a count of ticks at the current rate. At
    // rate changes carry the lost low bits into the next segment so even
    // frequent switches avoid accumulating a full rounding error per tick.
    if (clockHz_ != hz) {
        if (clockHz_) {
            const double elapsed = double(rateTicks_) / clockHz_ - clockError_;
            clockError_ = (time_ - rateStart_) - elapsed;
        }
        rateStart_ = time_;
        rateTicks_ = 0;
        clockHz_ = hz;
    }
    ++ticks_;
    ++rateTicks_;
    time_ = rateStart_ + (double(rateTicks_) / clockHz_ - clockError_);
}

void Runtime::runTick(Scene& scene, double dt) {
    input.beginTick();
    const Tick tick{ticks_, dt, time_, input};
    const int rate = scene.physics.hz;
    try {
        if (beforeStep)
            beforeStep(scene, tick);
        previous_.swap(physics.contacts);
        {
            // A rate change requested by beforeStep takes effect next tick.
            struct RestoreRate {
                int& value;
                int requested;
                ~RestoreRate() { value = requested; }
            } restore{scene.physics.hz, scene.physics.hz};
            scene.physics.hz = rate;
            physics.step(scene);
        }
        advanceClock(rate);
        totals_.record(physics.stats, ticks_);
        scene.sampleTime = time_;
        if (onContact)
            dispatch(scene, tick.index);
        if (afterStep)
            afterStep(scene, tick);
    } catch (...) {
        input.ticking_ = false;
        throw;
    }
    input.ticking_ = false;
}

void Runtime::dispatch(Scene& scene, std::uint64_t index) {
    // Physics supplies sorted unique ID pairs, so one merge handles all changes
    // in stable order without hashing or retaining references to scene entities.
    const auto& current = physics.contacts;
    std::size_t i = 0, j = 0;
    while (i < previous_.size() || j < current.size()) {
        if (j == current.size() || (i < previous_.size() && earlier(previous_[i], current[j]))) {
            onContact(scene, {ContactPhase::Exit, previous_[i++], index});
        } else if (i == previous_.size() || earlier(current[j], previous_[i])) {
            onContact(scene, {ContactPhase::Enter, current[j++], index});
        } else if (previous_[i].sensor != current[j].sensor) {
            // End the old type of interaction before announcing the new one.
            onContact(scene, {ContactPhase::Exit, previous_[i++], index});
            onContact(scene, {ContactPhase::Enter, current[j++], index});
        } else {
            onContact(scene, {ContactPhase::Stay, current[j++], index});
            ++i;
        }
    }
}
} // namespace meridian
