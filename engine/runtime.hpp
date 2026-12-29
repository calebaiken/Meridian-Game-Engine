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
    Contact contact; // Last known normal and depth on Exit.
    std::uint64_t tick;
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
    [[nodiscard]] double time() const { return time_; }
    [[nodiscard]] std::size_t contactCount() const { return physics.contacts.size(); }

  private:
    std::uint64_t ticks_ = 0;
    double time_ = 0, remainder_ = 0;
    std::uint64_t rateTicks_ = 0;
    int clockHz_ = 0;
    double rateStart_ = 0, clockError_ = 0;
    std::vector<Contact> previous_;
    void ensureIdle() const;
    void advanceClock(int hz);
    void runTick(Scene& scene, double dt);
    void dispatch(Scene& scene, std::uint64_t index);
};
} // namespace meridian
