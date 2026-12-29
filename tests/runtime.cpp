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

void sensorLifecycle() {
    for (bool continuous : {false, true}) {
        auto s = empty();
        s.physics.continuous = continuous;
        s.entities = {make(10, Body::Kinematic, .75f), make(4, Body::Static, 0)};
        s.entities[0].category = 2;
        s.entities[0].mask = 1;
        auto& trigger = s.entities[1];
        trigger.mask = 2;
        trigger.sensor = true;
        Runtime r;
        std::vector<ContactEvent> events;
        r.onContact = [&](Scene&, const ContactEvent& e) { events.push_back(e); };
        r.step(s);
        r.step(s);
        require(r.sensorCount() == 1 && r.contactCount() == 1, "sensor count during overlap");
        trigger.mask = 0;
        r.step(s);
        require(!r.sensorCount() && !r.contactCount(), "filter change left a stale sensor");
        trigger.mask = 2;
        r.step(s);
        trigger.sensor = false;
        r.step(s);
        require(r.sensorCount() == 0 && r.contactCount() == 1, "sensor became solid");
        trigger.sensor = true;
        r.step(s);
        trigger.enabled = false;
        r.step(s);
        require(events.size() == 9, "sensor lifecycle event count");
        auto expect = [&](int at, uint64_t tick, ContactPhase phase, bool sensor) {
            const auto& e = events.at(at);
            require(e.tick == tick && e.phase == phase && e.contact.sensor == sensor && e.contact.a == 4 &&
                        e.contact.b == 10 && e.contact.normalImpulse == 0 &&
                        std::abs(e.contact.depth - .25f) < 1e-6f,
                    "sensor lifecycle identity or geometry");
        };
        expect(0, 0, ContactPhase::Enter, true);
        expect(1, 1, ContactPhase::Stay, true);
        expect(2, 2, ContactPhase::Exit, true);
        expect(3, 3, ContactPhase::Enter, true);
        expect(4, 4, ContactPhase::Exit, true);
        expect(5, 4, ContactPhase::Enter, false);
        expect(6, 5, ContactPhase::Exit, false);
        expect(7, 5, ContactPhase::Enter, true);
        expect(8, 6, ContactPhase::Exit, true);
        r.reset();
        require(r.sensorCount() == 0, "sensor reset");
    }
}

void transientSensor() {
    for (auto mode : {Dimension::Flat, Dimension::Layered, Dimension::Space})
        for (bool mobileSensor : {false, true}) {
            auto s = empty();
            s.dimension = mode;
            s.physics.continuous = true;
            s.entities = {make(1, Body::Kinematic, -10), make(2, Body::Static, 0)};
            s.entities[mobileSensor ? 0 : 1].sensor = true;
            s.entities[0].velocity.x = 6000;
            s.entities[0].collider = Collider::Sphere;
            s.entities[1].size = {.002f, 4, 4};
            Runtime r;
            std::vector<ContactEvent> events;
            r.onContact = [&](Scene&, const ContactEvent& e) { events.push_back(e); };
            require(r.advance(s, 2. / 120) == 2, "sensor replay tick count");
            require(events.size() == 2 && events[0].tick == 0 && events[0].phase == ContactPhase::Enter &&
                        events[1].tick == 1 && events[1].phase == ContactPhase::Exit &&
                        events[0].contact.sensor && events[1].contact.sensor &&
                        events[0].contact.normalImpulse == 0 && events[1].contact.normalImpulse == 0,
                    "transient sensor must exit on the next absent tick");
            require(std::abs(events[0].contact.point.x + .001f) < 1e-5f &&
                        events[1].contact.point.x == events[0].contact.point.x,
                    "sensor crossing point");
            require(s.entities[0].position.x == 90 && !r.contactCount() && !r.sensorCount(),
                    "sensor blocked kinematic motion");
        }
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

void fieldTiming() {
    Scene s = empty();
    s.physics.hz = 8;
    s.entities.push_back(make(1, Body::Dynamic, 0));
    Runtime r;
    r.beforeStep = [](Scene& scene, const Tick& tick) {
        if (!tick.index) {
            scene.physics.hz = 16;
            auto& f = scene.fields.emplace_back();
            f.id = 1;
            f.kind = FieldKind::Directional;
            f.strength = 8;
        }
    };
    r.afterStep = [&](Scene& scene, const Tick& tick) {
        require(r.time() == r.physics.time() && r.time() == tick.time + tick.dt &&
                    scene.sampleTime == r.time(),
                "physics, runtime and sample clocks disagree");
        require(scene.entities[0].velocity.y == -8 * r.time(), "field used the requested rate too early");
        require(r.physicsTotals().fieldBodies == tick.index + 1, "late field diagnostics");
    };
    require(r.advance(s, .25) == 3 && r.ticks() == 3 && r.time() == .25, "rate change in a catch-up frame");
    r.beforeStep = {};
    r.afterStep = {};
    r.physics.reset();
    require(!r.physics.time() && r.time() == .25, "standalone physics reset changed the host clock");
    r.reset();
    require(!r.time() && !r.physics.time() && !r.physicsTotals().fieldBodies, "shared clock reset");

    // Switch rates every tick. The exact elapsed time per two ticks is 1/40 s.
    s.fields.clear();
    s.entities.clear();
    for (int i = 0; i < 8000; ++i) {
        s.physics.hz = i % 2 ? 120 : 60;
        r.step(s);
    }
    require(std::abs(r.time() - 100.) < 2e-14 && r.time() == r.physics.time(),
            "rate changes accumulated elapsed time error");
}

void fieldTelemetry() {
    Scene s = empty();
    s.entities.push_back(make(1, Body::Dynamic, 0));
    // A moving sensor cannot exhaust the contact substep budget.
    s.entities[0].sensor = true;
    s.physics.hz = 16;
    ForceField f;
    f.kind = FieldKind::Directional;
    f.id = 1;
    f.start = .0625f;
    f.radius = 1000;
    f.strength = 12000;
    f.accelerationLimit = 8000;
    s.fields = {f, f};
    s.fields[1].id = 2;
    Runtime r;
    require(r.advance(s, .25) == 4, "field catch-up count");
    const auto& t = r.physicsTotals();
    require(t.fieldBodies == 3 && t.fieldContributions == 6 && t.fieldLimited == 6 &&
                t.fieldAggregateLimits == 3 && t.firstFieldLimitTick == 2 && !t.firstTick,
            "field limits conflated with solver budgets");
    s.fields.clear();
    r.step(s);
    require(!r.physics.stats.fields.bodies && t.fieldBodies == 3 && t.firstFieldLimitTick == 2,
            "later inactive tick erased field totals");
    r.reset();
    require(!t.fieldBodies && !t.fieldContributions && !t.fieldLimited && !t.fieldAggregateLimits &&
                !t.firstFieldLimitTick,
            "field totals survived reset");
    PhysicsTotals totals;
    PhysicsStats stats;
    stats.fields.aggregateLimits = 1;
    totals.record(stats, 9);
    require(totals.firstFieldLimitTick == 9 && !totals.firstTick, "aggregate limit lost first tick");
    totals = {};
    stats.fields.aggregateLimits = 0;
    stats.fields.limited = 1;
    totals.record(stats, 3);
    require(totals.firstFieldLimitTick == 3 && !totals.firstTick, "source limit lost first tick");
}

void failedFieldUpdate() {
    auto s = empty();
    s.entities = {make(1, Body::Static, 0), make(2, Body::Dynamic, 1)};
    Runtime r;
    ContactPhase phase = ContactPhase::Exit;
    r.onContact = [&](Scene&, const ContactEvent& event) { phase = event.phase; };
    r.step(s);
    require(phase == ContactPhase::Enter && r.contactCount() == 1, "initial contact for invalid field");
    s.fields.emplace_back(); // ID zero is invalid.
    bool rejected = false;
    try {
        r.step(s);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    require(rejected && r.ticks() == 1 && r.time() == 1. / 120 && r.physics.time() == r.time() &&
                r.contactCount() == 1 && !r.physicsTotals().fieldBodies,
            "failed field preflight changed history");
    s.fields.clear();
    r.step(s);
    require(phase == ContactPhase::Stay && r.ticks() == 2, "failed field preflight dropped a pair");
}

void physicsTelemetry() {
    auto s = empty();
    s.physics.continuous = true;
    auto bar = make(1, Body::Kinematic, 0);
    bar.rotateBody = bar.sensor = true;
    bar.size = {4, .02f, .1f};
    bar.rotation.z = -30;
    bar.angularVelocity.z = 7200;
    auto target = make(2, Body::Static, 1.5f);
    target.collider = Collider::Sphere;
    target.size = {.1f, .1f, .1f};
    s.entities = {bar, target};
    Runtime r;
    uint64_t observed = 0;
    r.afterStep = [&](Scene&, const Tick&) {
        observed += r.physics.stats.angularSweeps;
        require(r.physicsTotals().angularSweeps == observed, "aggregate updated after tick callback");
    };
    require(r.advance(s, 4. / 120) == 4 && observed >= 2 && !r.physicsTotals().firstTick,
            "rotating search accounting during catch-up");
    s.entities[0].enabled = false;
    r.step(s);
    require(!r.physics.stats.angularSweeps && r.physicsTotals().angularSweeps == observed,
            "empty tick discarded past searches");
    r.reset();
    require(!r.physicsTotals().angularSweeps && !r.physicsTotals().firstTick,
            "reset retained physics totals");
    r.afterStep = {};
    s.entities[0] = bar;
    s.physics.hz = 1;
    s.entities[0].angularVelocity.z = 36000;
    s.entities[1].body = Body::Dynamic;
    s.entities[1].position.x = 2.05025f;
    s.entities[1].velocity.y = .001f;
    r.step(s);
    require(r.physicsTotals().angularSweepTicks == 1 && r.physicsTotals().firstTick == 1 &&
                !r.physicsTotals().substepTicks && !r.physicsTotals().spinTicks &&
                !r.physicsTotals().sweepTicks,
            "unresolved sensor search was not counted separately");
    s.entities[0].enabled = false;
    r.step(s);
    require(!r.physics.stats.angularSweepLimit && r.physicsTotals().angularSweepTicks == 1 &&
                r.physicsTotals().firstTick == 1,
            "later clean tick erased a prior limit");
    PhysicsTotals totals;
    PhysicsStats stats;
    totals.record(stats, 1);
    stats.substepLimit = stats.sweepLimit = true;
    totals.record(stats, 2);
    stats.substepLimit = false;
    stats.spinLimit = true;
    totals.record(stats, 3);
    require(totals.firstTick == 2 && totals.substepTicks == 1 && totals.sweepTicks == 2 &&
                totals.spinTicks == 1 && totals.angularSweepTicks == 0,
            "aggregate first tick or overlapping flags");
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
        sensorLifecycle();
        transientSensor();
        resetAndRecovery();
        timing();
        fieldTiming();
        fieldTelemetry();
        failedFieldUpdate();
        physicsTelemetry();
        require(replay(30) == replay(144), "frame rate changed the replay");
        std::cout << checks << " runtime checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Runtime check failed: " << e.what() << '\n';
        return 1;
    }
}
