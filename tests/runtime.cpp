#include "engine/runtime.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace meridian;
int checks = 0;
void require(bool condition, const char* message) {
    ++checks;
    if (!condition)
        throw std::runtime_error(message);
}
Entity make(uint32_t id, Body type, float x) {
    Entity e;
    e.id = id;
    e.body = type;
    e.position.x = x;
    return e;
}
Scene empty() {
    Scene s;
    s.physics.gravity = {};
    s.physics.damping = 0;
    return s;
}

void inputs() {
    Scene s = empty();
    Runtime r;
    using Flags = std::array<bool, 3>;
    const auto flags = [](const ActionInput& input) -> Flags {
        return {input.held("action"), input.pressed("action"), input.released("action")};
    };
    std::vector<Flags> before, after;
    r.beforeStep = [&](Scene&, const Tick& tick) { before.push_back(flags(tick.input)); };
    r.afterStep = [&](Scene&, const Tick& tick) { after.push_back(flags(tick.input)); };
    require(!r.input.held("unknown"), "missing action should be up");
    r.input.set("action", true);
    require(r.advance(s, 1.0 / 480) == 0, "partial frame ran callbacks");
    require(s.sampleTime == 0, "partial frame advanced animation");
    r.input.set("action", false);
    require(r.advance(s, 3.0 / 480) == 1, "tap was not sampled");
    require(before.at(0) == Flags{false, true, true}, "tap lost a transition");
    require(flags(r.input) == Flags{}, "edges survived consumption");
    r.input.set("action", true);
    r.input.set("action", true);
    require(r.advance(s, 3.0 / 120) == 3, "multi-tick frame");
    require(std::abs(s.sampleTime - 4.0 / 120) < 1e-12, "model animation drift after multi-tick frame");
    require(before.at(1) == Flags{true, true, false}, "first catch-up tick");
    require(before.at(2) == Flags{true, false, false} && before.at(3) == before[2],
            "edges repeated during catch-up");
    r.input.set("action", true);
    r.step(s);
    require(std::abs(s.sampleTime - 5.0 / 120) < 1e-12, "step failed to advance animation");
    require(before.at(4) == Flags{true, false, false}, "repeated down generated a press");
    r.input.releaseAll();
    r.input.releaseAll();
    r.step(s);
    require(before.at(5) == Flags{false, false, true}, "focus loss must release once");
    r.step(s);
    require(before.at(6) == Flags{}, "released stayed set");
    require(before == after, "input was inconsistent during a tick");
    r.beforeStep = [&](Scene&, const Tick&) { r.input.set("action", true); };
    r.step(s);
    require(after.back() == Flags{}, "callback changed the active snapshot");
    r.step(s);
    require(after.back() == Flags{true, true, false}, "callback input missing on next tick");
}

void contactLifecycle() {
    Scene s = empty();
    s.entities = {make(9, Body::Dynamic, 1), make(2, Body::Static, 0)};
    Runtime r;
    std::string order;
    std::vector<ContactEvent> events;
    r.beforeStep = [&](Scene& scene, const Tick& tick) {
        order += 'B';
        if (tick.index == 1) {
            std::reverse(scene.entities.begin(), scene.entities.end());
            scene.entities.push_back(make(4, Body::Dynamic, 11));
            scene.entities.push_back(make(3, Body::Static, 10));
        }
        if (tick.index == 2)
            std::erase_if(scene.entities, [](const Entity& e) { return e.id == 9; });
        if (tick.index == 3)
            scene.entities.back().enabled = false;
    };
    r.onContact = [&](Scene&, const ContactEvent& event) {
        order += 'C';
        events.push_back(event);
    };
    r.afterStep = [&](Scene&, const Tick& tick) {
        order += 'A';
        require(r.ticks() == tick.index + 1, "tick counter after physics");
    };
    require(r.advance(s, 5.0 / 120) == 5, "lost catch-up ticks");
    require(order == "BCABCCABCCABCABA", "callback order");
    require(events.size() == 6, "contact event count");
    auto expect = [&](int i, uint32_t a, uint32_t b, ContactPhase phase, std::uint64_t tick) {
        const auto& e = events.at(i);
        require(e.contact.a == a && e.contact.b == b && e.phase == phase && e.tick == tick,
                "wrong phase or unstable identity");
        require(e.contact.normal.x == 1, "oriented contact normal");
    };
    expect(0, 2, 9, ContactPhase::Enter, 0);
    expect(1, 2, 9, ContactPhase::Stay, 1);
    expect(2, 3, 4, ContactPhase::Enter, 1);
    expect(3, 2, 9, ContactPhase::Exit, 2);
    expect(4, 3, 4, ContactPhase::Stay, 2);
    expect(5, 3, 4, ContactPhase::Exit, 3);
    require(r.contactCount() == 0, "stale contacts after removal");
}

void resetAndRecovery() {
    Scene s = empty();
    s.entities = {make(1, Body::Static, 0), make(2, Body::Dynamic, 1)};
    Runtime r;
    int entries = 0;
    r.onContact = [&](Scene&, const ContactEvent& e) {
        if (e.phase == ContactPhase::Enter)
            ++entries;
    };
    r.input.set("held", true);
    r.advance(s, 1.5 / 120);
    require(r.contactCount() == 1 && r.input.held("held"), "initial state");
    r.reset();
    require(r.ticks() == 0 && r.time() == 0 && r.contactCount() == 0, "reset clock and contacts");
    require(!r.input.held("held") && !r.input.released("held"), "reset inputs");
    require(r.advance(s, 0.5 / 120) == 0, "reset left stale fractional time");
    r.step(s);
    require(entries == 2, "reset dropped callback or kept pair history");
    require(r.advance(s, 0.5 / 120) == 1, "manual tick consumed accumulated time");
    r.beforeStep = [&](Scene&, const Tick&) { r.reset(); };
    bool rejected = false;
    try {
        r.step(s);
    } catch (const std::logic_error&) {
        rejected = true;
    }
    require(rejected, "recursive reset accepted");
    r.beforeStep = {};
    r.reset();
    r.step(s);
    require(entries == 3, "recovery after callback exception");
}

void timing() {
    Scene s = empty();
    s.entities.push_back(make(1, Body::Kinematic, 0));
    s.entities[0].velocity.x = 1;
    Runtime r;
    r.beforeStep = [](Scene& scene, const Tick& tick) {
        if (tick.index == 0)
            scene.physics.hz = 60;
    };
    r.afterStep = [](Scene& scene, const Tick& tick) {
        require(std::abs(scene.entities[0].position.x - (tick.time + tick.dt)) < 1e-6,
                "callback dt and integrated motion disagree");
    };
    require(r.advance(s, 0.025) == 2, "rate change");
    require(s.physics.hz == 60 && std::abs(r.time() - 0.025) < 1e-12, "variable tick clock");
    require(r.advance(s, -0.1) == 0 && r.advance(s, std::numeric_limits<double>::infinity()) == 0,
            "invalid elapsed time");
    require(r.advance(s, 9.0) == 15, "catch-up limit");
}

float replay(int fps) {
    Scene s = empty();
    s.entities.push_back(make(1, Body::Dynamic, 0));
    Runtime r;
    r.beforeStep = [](Scene& scene, const Tick& tick) {
        if (tick.input.pressed("drive"))
            scene.entities[0].velocity.x += 1;
        if (tick.input.held("drive"))
            scene.entities[0].velocity.x += float(3 * tick.dt);
        if (tick.input.released("drive"))
            scene.entities[0].velocity.x *= 0.5f;
    };
    for (int i = 0; i < fps; ++i) {
        r.input.set("drive", i < fps / 2);
        r.advance(s, 1.0 / fps);
    }
    require(r.ticks() == 120 && std::abs(r.time() - 1) < 1e-12, "replay tick clock");
    require(std::abs(s.entities[0].velocity.x - 1.25f) < 1e-5f, "replay input edges");
    return s.entities[0].position.x;
}
} // namespace

int main() {
    try {
        inputs();
        contactLifecycle();
        resetAndRecovery();
        timing();
        require(replay(30) == replay(144), "frame rate changed the replay");
        std::cout << checks << " runtime checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Runtime check failed: " << e.what() << '\n';
        return 1;
    }
}
