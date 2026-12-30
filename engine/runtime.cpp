#include "engine/runtime.hpp"
#include "engine/responses.hpp"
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

void ActionInput::cancel(std::string_view name) noexcept {
    if (auto it = actions_.find(name); it != actions_.end()) {
        it->second.pending = {};
        if (!ticking_)
            it->second.current = {};
    }
}

void ActionInput::clear() noexcept {
    for (auto& [name, action] : actions_) {
        action.pending = {};
        if (!ticking_)
            action.current = {};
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
    fieldBodies += stats.fields.bodies;
    fieldContributions += stats.fields.contributions;
    fieldLimited += stats.fields.limited;
    fieldAggregateLimits += stats.fields.aggregateLimits;
    if (!firstFieldLimitTick && (stats.fields.limited || stats.fields.aggregateLimits))
        firstFieldLimitTick = completedTick;
    if (!firstTick && (stats.substepLimit || stats.sweepLimit || stats.spinLimit || stats.angularSweepLimit))
        firstTick = completedTick;
}

void Runtime::reset() {
    ensureIdle();
    physics.reset();
    previous_.clear();
    input.actions_.clear();
    ticks_ = 0;
    totals_ = {};
    clock_ = {};
    remainder_ = 0;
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

void Runtime::runTick(Scene& scene, double dt) {
    input.beginTick();
    const Tick tick{ticks_, dt, time(), input};
    const int rate = scene.physics.hz;
    bool swapped = false;
    try {
        if (beforeStep)
            beforeStep(scene, tick);
        if (!scene.actions.empty())
            applyResponses(scene, tick);
        previous_.swap(physics.contacts);
        swapped = true;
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
        swapped = false;
        ++ticks_;
        clock_.advance(rate);
        totals_.record(physics.stats, ticks_);
        scene.sampleTime = time();
        if (onContact)
            dispatch(scene, tick.index);
        if (afterStep)
            afterStep(scene, tick);
    } catch (...) {
        // Preserve the last completed contact list when a bad field supplied
        // by a callback aborts the step before any velocity update.
        if (swapped)
            previous_.swap(physics.contacts);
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
