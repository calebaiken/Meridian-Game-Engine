#pragma once
#include "engine/physics.hpp"
#include <functional>
#include <map>
#include <string_view>

namespace meridian {

// The host maps a keyboard, controller, automation or replay to named actions.
class ActionInput {
  public:
    void set(std::string_view action, bool down);
    void releaseAll();
    // Cancellation discards edges silently. The current tick stays immutable.
    void cancel(std::string_view action) noexcept;
    void clear() noexcept;
    [[nodiscard]] bool held(std::string_view action) const;
    [[nodiscard]] bool pressed(std::string_view action) const;
    [[nodiscard]] bool released(std::string_view action) const;

  private:
    friend class Runtime;
    struct State {
        bool down = false, press = false, release = false;
    };
    struct Action {
        State pending, current;
    };
    std::map<std::string, Action, std::less<>> actions_;
    bool ticking_ = false;
    [[nodiscard]] State read(std::string_view name) const;
    void beginTick();
};

struct Tick {
    std::uint64_t index;
    double dt, time; // Seconds per tick and simulated time at the start.
    const ActionInput& input;
};

enum class ContactPhase { Enter, Stay, Exit };
struct ContactEvent {
    ContactPhase phase;
    Contact contact; // Last known geometry and sensor status on Exit.
    std::uint64_t tick;
};

// Counts since reset, including all completed ticks during a catch-up frame.
// firstTick is one-based to match the step command. Zero means no limit yet.
struct PhysicsTotals {
    std::uint64_t substepTicks = 0, sweepTicks = 0, spinTicks = 0;
    std::uint64_t angularSweepTicks = 0, angularSweeps = 0, firstTick = 0;
    // Field clipping is intentional acceleration control. It does not count
    // as exhausting a collision budget or change firstTick.
    std::uint64_t fieldBodies = 0, fieldContributions = 0, fieldLimited = 0;
    std::uint64_t fieldAggregateLimits = 0, firstFieldLimitTick = 0;
    void record(const PhysicsStats&, std::uint64_t completedTick);
};

// The caller owns the Scene. Keep one Runtime per simulation and reset it
// before replaying or switching scenes. Callbacks run synchronously.
class Runtime {
  public:
    Physics physics;
    ActionInput input;
    std::function<void(Scene&, const Tick&)> beforeStep, afterStep;
    std::function<void(Scene&, const ContactEvent&)> onContact;

    int advance(Scene& scene, double seconds);
    void step(Scene& scene);
    void reset();
    [[nodiscard]] std::uint64_t ticks() const { return ticks_; }
    [[nodiscard]] double time() const { return clock_.time(); }
    [[nodiscard]] std::size_t contactCount() const { return physics.contacts.size(); }
    [[nodiscard]] std::size_t sensorCount() const;
    [[nodiscard]] const PhysicsTotals& physicsTotals() const { return totals_; }

  private:
    PhysicsTotals totals_;
    std::uint64_t ticks_ = 0;
    double remainder_ = 0;
    detail::TickClock clock_;
    std::vector<Contact> previous_;
    void ensureIdle() const;
    void runTick(Scene& scene, double dt);
    void dispatch(Scene& scene, std::uint64_t index);
};
} // namespace meridian
