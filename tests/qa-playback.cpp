// Independent public-interface traces. Reference positions, contact phases and
// sprite cells come from the fixture, never from re-running the engine samplers.
#include "engine/playback.hpp"
#include "engine/sprites.hpp"
#include <array>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

// Count ordinary C++ allocations on the executing thread of this test only.
namespace {
thread_local std::size_t allocations = 0;
}
void* operator new(std::size_t size) {
    ++allocations;
    if (auto* memory = std::malloc(size ? size : 1))
        return memory;
    throw std::bad_alloc{};
}
void* operator new[](std::size_t size) {
    return ::operator new(size);
}
void operator delete(void* p) noexcept {
    std::free(p);
}
void operator delete[](void* p) noexcept {
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}
void operator delete[](void* p, std::size_t) noexcept {
    std::free(p);
}

namespace {
using namespace meridian;
using enum PlaybackMode;
static_assert(!std::is_constructible_v<Playback, Scene&&, PlaybackMode>);
static_assert(!std::is_constructible_v<Playback, const Scene&&, PlaybackMode>);
int checks = 0, failures = 0;
std::string context;

void check(bool ok, std::string_view name) {
    ++checks;
    if (!ok) {
        ++failures;
        std::cerr << "FAIL " << context << " " << name << '\n';
    }
}
template <class Exception, class F> void rejects(F action, std::string_view name) {
    try {
        action();
        check(false, name);
    } catch (const Exception&) {
        check(true, name);
    }
}
constexpr double huge = std::numeric_limits<double>::max();
constexpr double inf = std::numeric_limits<double>::infinity();
constexpr double nanTime = std::numeric_limits<double>::quiet_NaN();

Camera lens(float x) {
    return {{x, 3, -10}, {x, 0, 0}, 45 + x, 10 + x};
}
bool cameraIs(const Camera& c, float x) {
    const auto expected = lens(x);
    return c.position == expected.position && c.target == expected.target && c.fov == expected.fov &&
           c.span == expected.span;
}
Scene fixture() {
    Scene s;
    s.duration = 1;
    s.sampleTime = 42; // Deliberately stale transient time in the authored source.
    s.dimension = Dimension::Layered;
    s.camera = lens(30);
    s.keys = {{0, lens(1)}, {.25f, lens(11), true}, {.5f, lens(19)}, {1, lens(27), true}};
    s.physics.hz = 8;
    s.physics.gravity = {0, -4, 0};
    s.physics.damping = 0;
    s.physics.continuous = true;
    ForceField drive;
    drive.id = 9;
    drive.kind = FieldKind::Directional;
    drive.direction = {1, 0, 0};
    drive.strength = 8;
    drive.radius = 100;
    s.fields.push_back(drive);
    Entity e;
    e.id = 3;
    e.body = Body::Dynamic;
    e.position.z = 7;
    e.shape = Shape::Sprite;
    e.path = "calibration-strip.png"; // CPU-only clip reference. No asset decoding.
    e.spriteClip = 2;
    s.spriteClips.push_back({2, "Timing", 4, 1, 100, {{0, 5}, {1, 24}, {2, 21}, {3, 50}}});
    e.keys = {{0, {8, 0, 7}, {}, {1, 1, 1}},
              {.25f, {24, 0, 7}, {0, 0, 720}, {3, 1, 1}},
              {.5f, {-4, 0, 7}, {0, 0, -720}, {2, 1, 1}, true},
              {1, {12, 0, 7}, {}, {4, 1, 1}}};
    Entity sensor;
    sensor.id = 5;
    sensor.body = Body::Static;
    sensor.size = {1000, 1000, 1};
    sensor.sensor = true;
    s.entities = {e, sensor};
    return s;
}

void simulationState(const Playback& p, int n) {
    const auto& r = p.runtime();
    const auto& s = p.scene();
    const auto& e = s.entities.at(0);
    // Each 1/8 s kick adds (1,-1/2) m/s before that tick's drift.
    const float x = float(n * (n + 1)) / 16;
    check(p.time() == n / 8. && s.sampleTime == p.time() && r.time() == p.time() &&
              r.physics.time() == p.time() && r.ticks() == uint64_t(n),
          "simulation clocks");
    check(e.position == Vec3{x, -.5f * x, 7} && e.velocity == Vec3{float(n), -.5f * n, 0},
          "kick and drift trajectory");
    check(cameraIs(s.camera, 30) && e.rotation == Vec3{} && e.size == Vec3{1, 1, 1} && !p.ended(),
          "simulation ignores keyed poses and duration");
    check(r.physicsTotals().fieldBodies == uint64_t(n) && r.physicsTotals().fieldContributions == uint64_t(n),
          "one field application per tick");
}

void simulationTrace(const Scene& authored) {
    context = "simulation trace";
    Playback p(authored, Simulation);
    simulationState(p, 0);
    check(!p.paused() && &p.scene() != &authored, "independent running state");
    auto& r = p.runtime();
    std::string trace;
    r.beforeStep = [&](Scene& s, const Tick& t) {
        trace += 'B';
        check(t.dt == .125 && t.time == t.index / 8. && s.sampleTime == t.time && r.ticks() == t.index,
              "start clock in callback");
        s.entities.at(1).enabled = t.index != 2;
    };
    r.onContact = [&](Scene&, const ContactEvent& event) {
        trace += event.phase == ContactPhase::Enter ? 'E' : event.phase == ContactPhase::Stay ? 'S' : 'X';
        check(event.tick + 1 == r.ticks() && event.contact.a == 3 && event.contact.b == 5 &&
                  event.contact.sensor && event.contact.normalImpulse == 0,
              "finished tick contact identity");
    };
    r.afterStep = [&](Scene&, const Tick& t) {
        trace += 'A';
        simulationState(p, int(t.index) + 1);
    };
    for (int run = 0; run < 3; ++run) {
        if (run) {
            r.input.set("edge", true);
            p.pause(true);
            r.input.set("next", true);
            p.restart();
            simulationState(p, 0);
            check(!p.paused() && !r.input.held("next") && !r.input.pressed("next") && !r.contactCount() &&
                      serializeScene(p.scene()) == serializeScene(authored),
                  "restart restores authoring and clears stale contacts and input");
        }
        trace.clear();
        if (run == 0) {
            for (int i = 0; i < 5; ++i)
                p.advance(.25);
        } else if (run == 1) {
            for (int i = 0; i < 5; ++i) {
                p.advance(.03125);
                p.advance(.15625);
                p.advance(.0625);
            }
        } else {
            p.pause(true);
            for (int i = 0; i < 10; ++i)
                p.step();
            check(p.paused(), "manual steps remain paused");
        }
        simulationState(p, 10);
        check(trace == "BEABSABXABEABSABSABSABSABSABSA", "ordered callback trace across frame partitions");
        std::cout << "Simulation " << run << " at " << p.time() << " s x " << p.scene().entities[0].position.x
                  << " callback trace " << trace << '\n';
    }
}

void sequence(const Scene& authored) {
    context = "sequence trace";
    Playback p(authored, Sequence);
    auto& r = p.runtime();
    int calls = 0;
    r.beforeStep = [&](Scene&, const Tick&) { ++calls; };
    r.onContact = [&](Scene&, const ContactEvent&) { ++calls; };
    r.afterStep = [&](Scene&, const Tick&) { ++calls; };
    SpriteLibrary sprites;
    sprites.sync(authored.spriteClips);
    const auto sample = [&](double time, int cell) {
        const auto& s = p.scene();
        const auto& e = s.entities.at(0);
        check(p.time() == time && s.sampleTime == time && p.mediaTime() == time && p.ended() == (time == 1),
              "sequence pose, media and end clock");
        const auto frame = sprites.sample(e, s.sampleTime);
        check(frame.cell == cell && frame.frame == cell, "sprite frame at exact scene time");
        check(!r.ticks() && !r.time() && !r.physics.time() && !r.physicsTotals().fieldBodies &&
                  !r.contactCount() && calls == 0 && e.velocity == Vec3{} && s.entities.at(1).enabled,
              "sequence never drives simulation");
    };
    const auto pose = [&](float x, float angle, float width, float cameraX) {
        const auto& e = p.scene().entities.at(0);
        check(e.position == Vec3{x, 0, 7} && e.rotation == Vec3{0, 0, angle} && e.size == Vec3{width, 1, 1},
              "position, unwrapped Euler angle and size");
        check(cameraIs(p.scene().camera, cameraX), "camera position, target, span and field of view");
    };
    sample(0, 0);
    pose(8, 0, 1, 1);
    p.advance(.625);
    // One quarter of the final interval has cubic weight 5/32.
    sample(.625, 3);
    pose(-1.5f, -607.5f, 2.3125f, 19);
    p.pause(true);
    p.advance(huge);
    sample(.625, 3);
    rejects<std::logic_error>([&] { p.step(); }, "no single simulation step in sequence mode");
    p.seek(.125);
    sample(.125, 1);
    pose(16, 360, 2, 1);
    p.seek(.375);
    sample(.375, 2);
    pose(24, 720, 3, 15);
    check(p.paused(), "seek preserves paused state");

    // The last double before the boundary rounds to the same float as the
    // boundary. Check both clocks and the visible channel that actually changes.
    struct Edge {
        double time;
        int before, at;
    };
    for (const auto edge :
         {Edge{.05, 0, 1}, Edge{.25, 1, 1}, Edge{.29, 1, 2}, Edge{.5, 2, 3}, Edge{1, 3, 0}}) {
        context = "cut or sprite edge " + std::to_string(edge.time);
        const double left = std::nextafter(edge.time, 0.);
        for (double t : {left, edge.time, std::nextafter(edge.time, inf)}) {
            p.seek(t);
            sample(t > 1 ? 1 : t, t == left ? edge.before : edge.at);
            if (edge.time == .25)
                check(cameraIs(p.scene().camera, t == left ? 1.f : 11.f), "camera incoming cut");
            if (edge.time == .5)
                check(p.scene().entities[0].position.x == (t == left ? 24.f : -4.f), "entity incoming cut");
            if (edge.time == 1)
                check(cameraIs(p.scene().camera, t == left ? 19.f : 27.f), "cut at duration");
        }
        p.seek(left);
        p.pause(false);
        p.advance(edge.time - left);
        sample(edge.time, edge.at);
        p.pause(true);
    }
    context = "sequence recovery";
    p.seek(-huge);
    sample(0, 0);
    pose(8, 0, 1, 1);
    p.seek(huge);
    sample(1, 0);
    pose(12, 0, 4, 27);
    p.advance(.25);
    check(p.ended() && p.paused(), "pause and end are independent");
    p.restart();
    sample(0, 0);
    check(!p.paused() && !p.ended(), "restart resumes at zero");
    for (int i = 1; i <= 100; ++i) {
        p.advance(.01);
        if (i == 5 || i == 25 || i == 29 || i == 50 || i == 100)
            sample(i / 100., i == 100 ? 0 : i >= 50 ? 3 : i >= 29 ? 2 : 1);
    }
    p.advance(.375);
    sample(1, 0);
    p.seek(.29);
    sample(.29, 2);
    check(!p.paused() && !p.ended(), "seek away from end resumes");
    for (double bad : {nanTime, -inf, inf}) {
        rejects<std::invalid_argument>([&] { p.seek(bad); }, "nonfinite seek rejected");
        sample(.29, 2);
    }
    for (double bad : {nanTime, -inf, inf, -huge, 0.}) {
        p.advance(bad);
        sample(.29, 2);
    }
    p.advance(huge);
    sample(1, 0);
    pose(12, 0, 4, 27);
    std::cout << "Sequence checked 5 clock boundaries and 100 centisecond advances, simulation callbacks "
              << calls << '\n';
}

void cadence() {
    auto authored = fixture();
    authored.spriteClips = {{2, "Cadence", 8, 1, 24, {}}};
    authored.physics.hz = 120;
    SpriteLibrary library;
    library.sync(authored.spriteClips);
    Playback seq(authored, Sequence), sim(authored, Simulation);
    auto verify = [&](const Playback& player, double time, int cell) {
        const auto& s = player.scene();
        const auto observed = library.sample(s.entities.at(0), s.sampleTime);
        const bool exact = player.time() == time && s.sampleTime == time && observed.cell == cell;
        check(exact, "canonical time and independent strip cell");
        if (!exact)
            std::cerr << std::setprecision(17) << "  expected " << time << " cell " << cell << " observed "
                      << s.sampleTime << " cell " << observed.cell << '\n';
    };
    // Rounding 1/24 once and then multiplying by five gives the predecessor
    // of 5/24. The frame schedule is defined by integers k/24, not by that product.
    for (int hz : {24, 48, 120}) {
        context = "cadence " + std::to_string(hz) + " Hz";
        seq.restart();
        sim.restart();
        for (int i = 1; i <= hz; ++i) {
            seq.advance(1. / hz);
            sim.advance(1. / hz);
            if (i % (hz / 24))
                continue;
            const int frame = i / (hz / 24);
            verify(seq, frame / 24., frame % 8);
            verify(sim, frame / 24., frame % 8);
            check(sim.runtime().ticks() == uint64_t(5 * frame), "five simulation ticks per strip cell");
        }
        check(seq.ended() && !sim.ended(), "only the sequence ends at frame 24");
    }
    context = "cadence reset";
    for (int frame : {1, 5, 7}) {
        const double edge = frame / 24.;
        for (double t : {std::nextafter(edge, 0.), edge, std::nextafter(edge, inf)}) {
            seq.seek(0);
            seq.advance(t);
            verify(seq, t, frame - int(t < edge));
        }
    }
    seq.restart();
    for (int i = 0; i < 6; ++i)
        seq.advance(1. / 24);
    for (int i = 0; i < 12; ++i)
        seq.advance(1. / 48);
    verify(seq, .5, 4);
    seq.seek(0);
    for (int i = 0; i < 5; ++i)
        seq.advance(1. / 24);
    verify(seq, 5. / 24, 5);
    // One 24 Hz frame followed by eight at 48 Hz or twenty at 120 Hz
    // reaches exactly five strip frames. Adding two rounded segment times
    // would show frame 4. Continue through 7/24 and the endpoint as well.
    for (int hz : {48, 120}) {
        context = "mixed 24 and " + std::to_string(hz) + " Hz";
        seq.restart();
        sim.restart();
        seq.advance(1. / 24);
        sim.advance(1. / 24);
        for (int frame = 2; frame <= 24; ++frame) {
            for (int i = 0; i < hz / 24; ++i) {
                seq.advance(1. / hz);
                sim.advance(1. / hz);
            }
            verify(seq, frame / 24., frame % 8);
            verify(sim, frame / 24., frame % 8);
        }
    }
    std::cout << "24 fps strip sampled at 24, 48 and 120 Hz across both clocks\n";
}

void stalledFrames(const Scene& authored) {
    context = "wall-time stall";
    Playback sim(authored, Simulation), seq(authored, Sequence);
    auto advance = [&](double dt) {
        sim.advance(dt);
        seq.advance(dt);
    };
    advance(.0625);
    advance(.625);
    simulationState(sim, 2);
    check(seq.time() == .6875, "sequence consumes the entire stall");
    advance(.03125);
    simulationState(sim, 2);
    advance(.03125);
    simulationState(sim, 3);
    check(seq.time() == .75 && seq.scene().entities[0].position.x == 4 && cameraIs(seq.scene().camera, 19),
          "absolute pose after 750 ms");
    const auto snapshot = serializeScene(seq.scene());
    sim.restart();
    seq.restart();
    // Identical wall time. Splitting the stall into admissible intervals
    // restores the three simulation ticks lost to the 250 ms limit.
    for (double dt : {.0625, .25, .25, .125, .03125, .03125})
        advance(dt);
    simulationState(sim, 6);
    check(seq.time() == .75 && serializeScene(seq.scene()) == snapshot && !seq.runtime().ticks(),
          "equal sequence state despite distinct simulation time");
    std::cout << "750 ms wall time, 3 stalled or 6 unstalled simulation ticks, same sequence pose\n";
}

void realtime(const Scene& authored) {
    context = "bounded realtime";
    Playback sim(authored, Simulation), seq(authored, Sequence);
    auto idle = [](PlaybackAdvance r) { return r.ticks == 0 && r.droppedSeconds == 0; };
    sim.advance(.0625);
    rejects<std::invalid_argument>([&] { (void)sim.advanceRealtime(.25, 0); }, "reject zero tick budget");
    for (double dt : {nanTime, inf, -inf, -.125, 0.})
        check(idle(sim.advanceRealtime(dt)), "invalid delta reports no discarded time");
    // 1/16 pending + 1/4 accepted. Keep a half tick, run one and discard one.
    auto result = sim.advanceRealtime(.75, 1);
    check(result.ticks == 1 && result.droppedSeconds == .625, "wall cap plus one discarded tick");
    simulationState(sim, 1);
    sim.pause(true);
    check(idle(sim.advanceRealtime(huge)), "pause has no realtime debt");
    sim.step();
    sim.pause(false);
    sim.advance(.0625);
    simulationState(sim, 3);
    check(idle(sim.advanceRealtime(.0625)), "realtime retains a partial tick");
    sim.advance(.0625);
    simulationState(sim, 4);
    check(idle(seq.advanceRealtime(.75, 1)) && seq.time() == .75 && seq.scene().entities[0].position.x == 4,
          "realtime sequence consumes full stall without simulation");
    check(idle(seq.advanceRealtime(huge, 1)) && seq.ended() && seq.time() == 1,
          "sequence holds its final pose without debt");
    check(idle(seq.advanceRealtime(.25)), "ended sequence reports zero work");

    auto fast = authored;
    fast.physics.hz = 1000;
    Playback capped(fast, Simulation);
    unsigned calls = 0;
    capped.runtime().beforeStep = [&](Scene&, const Tick&) { ++calls; };
    result = capped.advanceRealtime(.875);
    check(result.ticks == 8 && calls == 8 && capped.time() == .008, "default realtime budget at 1000 Hz");
    check(std::abs(result.droppedSeconds - .867) < 2e-14, "high-rate discarded time");
    check(idle(capped.advanceRealtime(.000999)), "discarded whole ticks do not reappear");
    result = capped.advanceRealtime(.000001);
    check(result.ticks == 1 && result.droppedSeconds == 0 && calls == 9, "fractional 1 ms tick completes");
    capped.restart();
    calls = 0;
    capped.advance(.875);
    check(calls == 250 && capped.time() == .25, "explicit advance has no realtime tick budget");
}

void rateChanges() {
    context = "rate changes during bounded catch-up";
    auto authored = fixture();
    authored.fields.clear();
    authored.physics.hz = 1;
    authored.physics.gravity = {};
    authored.entities[0].velocity.x = 1;
    Playback sim(authored, Simulation);
    auto& r = sim.runtime();
    std::vector<double> starts, periods;
    r.beforeStep = [&](Scene& scene, const Tick& t) {
        starts.push_back(t.time);
        periods.push_back(t.dt);
        if (t.index == 0)
            scene.physics.hz = 64;
        if (t.index == 2)
            scene.physics.hz = 32;
    };
    // Start with 115/128 s accrued against a one-second period. Add 32/128 s.
    // The three accepted ticks use 128, 2 and 2 units. At the new rate the
    // remaining 15 units contain three whole four-unit ticks plus 3/128 s.
    for (double dt : {.25, .25, .25, 19. / 128})
        sim.advance(dt);
    check(starts.empty() && sim.mediaTime() == 115. / 128, "fractional media before first slow tick");
    const auto result = sim.advanceRealtime(.875, 3);
    check(result.ticks == 3 && result.droppedSeconds == 23. / 32, "drop at the next tick rate");
    check(starts == std::vector<double>{0, 1, 65. / 64} &&
              periods == std::vector<double>{1, 1. / 64, 1. / 64},
          "accepted callback schedule only");
    check(sim.time() == 33. / 32 && sim.mediaTime() == 135. / 128 && sim.scene().sampleTime == sim.time() &&
              sim.scene().entities[0].position.x == sim.time() && r.physics.time() == sim.time(),
          "unit-speed body and all clocks exclude dropped time");
    sim.advance(1. / 128);
    check(r.ticks() == 4 && starts.size() == 4 && periods.back() == 1. / 32 && sim.time() == 17. / 16 &&
              sim.mediaTime() == sim.time(),
          "three retained units plus one close the next tick");
    std::cout << "Rate switches 1 to 64 to 32 Hz, ran " << result.ticks << " ticks and discarded "
              << result.droppedSeconds << " s\n";
}

void mediaClock() {
    context = "media clock";
    auto authored = fixture();
    authored.physics.hz = 1;
    Playback sim(authored, Simulation);
    for (int i = 1; i <= 3; ++i) {
        sim.advance(.25);
        check(sim.mediaTime() == i / 4. && sim.time() == 0 && sim.scene().sampleTime == 0 &&
                  sim.scene().entities[0].position == Vec3{0, 0, 7},
              "fractional media advance leaves fixed pose untouched");
    }
    sim.pause(true);
    sim.advance(.25);
    check(sim.mediaTime() == .75 && sim.time() == 0, "pause retains admitted fractional media");
    sim.step();
    check(sim.mediaTime() == 1.75 && sim.time() == 1 && sim.scene().sampleTime == 1,
          "manual step retains three quarters of a pending tick");
    sim.restart();
    check(sim.mediaTime() == 0 && sim.time() == 0, "restart clears media remainder");
    auto stalled = sim.advanceRealtime(1);
    check(stalled.ticks == 0 && stalled.droppedSeconds == .75 && sim.mediaTime() == .25 && !sim.time(),
          "drop reported even before a first completed tick");
    for (double dt : {nanTime, -inf, inf, -1., 0.}) {
        sim.advance(dt);
        check(sim.mediaTime() == .25 && !sim.time(), "invalid intervals do not poison media time");
    }
    const auto atRest = sim.advanceRealtime(.75);
    check(!atRest.ticks && atRest.droppedSeconds == .5 && sim.mediaTime() == .5 && !sim.time(),
          "discarded wall time does not reach media");
    sim.advance(.25);
    sim.advance(.25);
    check(sim.time() == 1 && sim.mediaTime() == 1 && sim.scene().sampleTime == 1,
          "media and fixed clocks rejoin at the tick");
}

void simulationRateBoundary() {
    // Change the actual physics period, not just the host frame cadence.
    // The target is one integer quotient at each tick. Two rounded segment
    // times would select frame 4 after 1/24 + 8/48 instead of frame 5.
    auto authored = fixture();
    authored.physics.hz = 24;
    authored.spriteClips = {{2, "Rate switch", 8, 1, 24, {}}};
    SpriteLibrary clips;
    clips.sync(authored.spriteClips);
    for (const int hz : {48, 120}) {
        context = "physics rate 24 to " + std::to_string(hz);
        Playback sim(authored, Simulation);
        sim.runtime().beforeStep = [hz](Scene& scene, const Tick& t) {
            if (!t.index)
                scene.physics.hz = hz;
        };
        auto direct = authored;
        Physics physics;
        sim.pause(true);
        const int stride = hz / 24;
        for (int i = stride; i <= hz; ++i) {
            sim.step();
            physics.step(direct);
            direct.physics.hz = hz;
            const double time = double(i) / hz;
            const auto& scene = sim.scene();
            const auto& r = sim.runtime();
            const int cell = clips.sample(scene.entities.at(0), scene.sampleTime).cell;
            const bool clocks = sim.time() == time && sim.mediaTime() == time && scene.sampleTime == time &&
                                r.time() == time && r.physics.time() == time && physics.time() == time;
            check(clocks, "canonical time across playback, runtime and direct solver");
            check(cell == (i / stride) % 8, "24 fps cell following a simulation rate change");
            if (!clocks || cell != (i / stride) % 8)
                std::cerr << std::setprecision(17) << "  tick " << r.ticks() << " expected " << time
                          << " measured " << sim.time() << " direct " << physics.time() << " cell " << cell
                          << '\n';
        }
        sim.restart();
        const auto frame = sim.advanceRealtime(5. / 24, 32);
        check(frame.ticks == unsigned(1 + 4 * stride) && !frame.droppedSeconds && sim.time() == 5. / 24 &&
                  clips.sample(sim.scene().entities[0], sim.scene().sampleTime).cell == 5,
              "same cell during a single catch-up frame");
        std::cout << std::setprecision(17) << "Simulation 24 to " << hz << " Hz after " << frame.ticks
                  << " ticks, time " << sim.time() << " s, cell "
                  << clips.sample(sim.scene().entities[0], sim.scene().sampleTime).cell << '\n';
    }
}

void captureOrder(const Scene& authored) {
    struct Pose {
        double time;
        Vec3 position, rotation, size, eye, target;
        float fov, span;
        int cell;
        bool ended;
        bool operator==(const Pose&) const = default;
    };
    Playback seq(authored, Sequence);
    SpriteLibrary clips;
    clips.sync(authored.spriteClips);
    std::array<Pose, 25> reference{};
    // Exact rational cubic Bezier ordinates with duplicated endpoints.
    auto eased = [](int n, int d) { return double(n * n * (3 * d - 2 * n)) / (d * d * d); };
    double peak = 0;
    for (int pass = 0; pass < 3; ++pass) {
        seq.restart();
        seq.pause(pass != 1);
        for (int i = 0; i <= 24; ++i) {
            const int k = pass == 0 ? i : pass == 1 ? 24 - i : (7 * i) % 25;
            context = "capture pass " + std::to_string(pass) + " frame " + std::to_string(k);
            // Use an absolute timestamp even after unrelated running/paused frames.
            seq.advance(.125);
            seq.seek(k / 24.);
            const Scene& s = seq.scene();
            const auto& b = s.entities.at(0);
            const auto& c = s.camera;
            const auto cell = clips.sample(b, s.sampleTime).cell;
            Pose measured{s.sampleTime, b.position, b.rotation, b.size, c.position,
                          c.target,     c.fov,      c.span,     cell,   seq.ended()};
            if (pass) {
                check(measured == reference[k], "identical sampled channels across capture order");
            } else {
                reference[k] = measured;
                const double w = k < 6 ? eased(k, 6) : k < 12 ? 1. : eased(k - 12, 12);
                const double x = (k < 12 ? 8 : -4) + 16 * w;
                const double angle = (k < 12 ? 0 : -720) + 720 * w;
                const double width = (k < 12 ? 1 : 2) + 2 * w;
                const double eye = k < 6 ? 1 : k < 12 ? 11 + 8 * eased(k - 6, 6) : k < 24 ? 19 : 27;
                const int expected = k == 24 ? 0 : k >= 12 ? 3 : k >= 7 ? 2 : k >= 2 ? 1 : 0;
                const double error = std::abs(b.position.x - x);
                if (error > peak)
                    peak = error;
                check(error < 8e-6 && std::abs(b.rotation.z - angle) < 2e-4 &&
                          std::abs(b.size.x - width) < 2e-6,
                      "independent frame pose");
                check(std::abs(c.position.x - eye) < 8e-6 && std::abs(c.target.x - eye) < 8e-6 &&
                          std::abs(c.fov - (45 + eye)) < 2e-5 && std::abs(c.span - (10 + eye)) < 8e-6,
                      "independent camera pose");
                check(cell == expected, "nonuniform 100 Hz clip sampled at 24 fps");
            }
            check(seq.time() == k / 24. && s.sampleTime == seq.time() && seq.ended() == (k == 24) &&
                      seq.paused() == (pass != 1) && !seq.runtime().ticks(),
                  "capture controls and clock");
        }
    }
    std::cout << "25 capture timestamps, 3 request orders, peak horizontal error " << peak << " m\n";
}

void lateCuts() {
    context = "adjacent late cuts";
    auto authored = fixture();
    authored.duration = 3600;
    // These two key times are adjacent binary32 values, 244.140625 us apart.
    constexpr float first = 2048, second = 2048 + 1.f / 4096;
    authored.keys = {{0, lens(1)}, {first, lens(11), true}, {second, lens(19), true}};
    auto& keys = authored.entities[0].keys;
    keys.resize(3);
    keys[1].cut = true;
    keys[1].time = first;
    keys[2].time = second;
    Playback seq(authored, Sequence);
    seq.pause(true);
    for (double t : {double(second), std::nextafter(double(first), 0.), double(first), first + 3. / 16384,
                     std::nextafter(double(second), 0.), double(second)}) {
        seq.seek(t);
        const float x = t < first ? 8.f : t < second ? 24.f : -4.f;
        const float camera = t < first ? 1.f : t < second ? 11.f : 19.f;
        check(seq.time() == t && seq.scene().entities[0].position.x == x &&
                  cameraIs(seq.scene().camera, camera),
              "camera and entity switch only at the exact late key");
    }
}

void steadyState() {
    context = "steady playback";
    auto authored = fixture();
    authored.duration = 20;
    authored.physics.hz = 120;
    Playback seq(authored, Sequence), sim(authored, Simulation);
    constexpr std::array rates{24, 30, 48, 60, 120, 144};
    auto advance = [&](Playback& p, int cycles) {
        for (int i = 0; i < cycles; ++i)
            for (auto hz : rates)
                p.advance(1. / hz);
    };
    advance(seq, 4);
    advance(sim, 4);
    const auto start = allocations;
    advance(seq, 40);
    const auto afterSequence = allocations;
    const double sequenceTime = seq.time();
    advance(sim, 40);
    const auto afterSimulation = allocations;
    for (int i = 0; i < 240; ++i)
        seq.seek((i % 120) / 120.);
    const auto afterSeek = allocations;
    check(afterSequence == start, "no ordinary allocations in 240 sequence advances");
    check(afterSimulation == afterSequence, "no ordinary allocations in 240 simulation advances");
    check(afterSeek == afterSimulation, "no ordinary allocations in 240 absolute seeks");
    // 44 repetitions of the six frame intervals span 253/45 seconds.
    check(sequenceTime == 253. / 45 && sim.runtime().ticks() == 674,
          "mixed-rate elapsed time and tick count");
    std::cout << "Ordinary allocations over 240 calls each, sequence " << afterSequence - start
              << " simulation " << afterSimulation - afterSequence << " seek " << afterSeek - afterSimulation
              << '\n';
}

void focusAndClocks(const Scene& authored) {
    context = "focus and clock";
    Playback p(authored, Simulation);
    auto& r = p.runtime();
    std::vector<int> seen;
    // Bits 4, 2 and 1 mean held, pressed and released at this tick.
    auto edges = [](const ActionInput& input) {
        return 4 * input.held("capture") + 2 * input.pressed("capture") + input.released("capture");
    };
    r.beforeStep = [&](Scene&, const Tick& t) { seen.push_back(edges(t.input)); };
    rejects<std::logic_error>([&] { p.step(); }, "running simulation cannot manually step");
    rejects<std::logic_error>([&] { p.seek(.5); }, "simulation cannot seek");
    p.advance(.0625);
    for (double bad : {nanTime, -inf, inf, -huge, 0.})
        p.advance(bad);
    simulationState(p, 0);
    r.input.set("capture", true);
    p.pause(true);
    check(!edges(r.input), "focus pause clears a pending press");
    r.input.set("capture", true);
    r.input.set("capture", false);
    p.pause(true);
    check(!edges(r.input), "second focus pause clears a queued tap");
    p.advance(huge);
    check(seen.empty(), "no accumulated time while paused");
    p.step();
    check(p.paused() && seen == std::vector<int>{0}, "manual step sees no stale edge");
    r.input.set("capture", true);
    p.pause(false);
    p.advance(.0625);
    check(seen == std::vector<int>{0, 6}, "manual step and focus changes preserve fractional remainder");
    p.pause(true);
    p.pause(false);
    p.advance(.25);
    check(seen == std::vector<int>{0, 6, 0, 0}, "no held key or synthetic release after focus loss");
    r.input.set("capture", true);
    r.input.set("capture", false);
    p.advance(huge);
    check(seen == std::vector<int>{0, 6, 0, 0, 3, 0}, "clamped catch-up consumes tap on first tick only");
    simulationState(p, 6);
    p.advance(.0625);
    simulationState(p, 6);
    p.restart();
    p.advance(.0625);
    simulationState(p, 0);
    p.advance(.0625);
    simulationState(p, 1);
    check(seen == std::vector<int>{0, 6, 0, 0, 3, 0, 0}, "restart drops fractional time and retains binding");
    std::cout << "Focus input trace";
    for (int state : seen)
        std::cout << ' ' << state;
    std::cout << '\n';
}

void callbackRecovery(const Scene& authored) {
    // Throw at each stage on all three entry paths. A contact is dispatched
    // after ticking the solver. A failure before the solver commits no tick.
    struct Fault {};
    for (int path : {0, 1, 2})
        for (int stage = 0; stage < 3; ++stage) {
            const bool single = path == 1;
            context = std::string(single      ? "manual"
                                  : path == 2 ? "realtime"
                                              : "automatic") +
                      " callback " + std::to_string(stage);
            Playback p(authored, Simulation);
            auto& r = p.runtime();
            bool first = true;
            std::string trace;
            auto callback = [&](int index) {
                trace += "BCA"[index];
                if (stage != index || !first)
                    return;
                first = false;
                rejects<std::logic_error>([&] { p.pause(true); }, "reentrant pause");
                rejects<std::logic_error>([&] { p.restart(); }, "reentrant restart");
                rejects<std::logic_error>([&] { p.advance(.125); }, "reentrant advance");
                rejects<std::logic_error>([&] { (void)p.advanceRealtime(.125); },
                                          "reentrant realtime advance");
                rejects<std::logic_error>([&] { p.step(); }, "reentrant manual step");
                check(p.paused() == single, "rejected edits leave state alone");
                throw Fault{};
            };
            r.beforeStep = [&](Scene&, const Tick&) { callback(0); };
            r.onContact = [&](Scene&, const ContactEvent& event) {
                check(event.phase == ContactPhase::Enter, "first contact after restart is fresh");
                callback(1);
            };
            r.afterStep = [&](Scene&, const Tick&) { callback(2); };
            p.pause(single);
            r.input.set("probe", true);
            rejects<Fault>(
                [&] {
                    if (single)
                        p.step();
                    else if (path == 2)
                        (void)p.advanceRealtime(.125);
                    else
                        p.advance(.125);
                },
                "callback exception reaches host");
            check(trace == std::string("BCA", stage + 1), "later callbacks skipped after throw");
            simulationState(p, stage == 0 ? 0 : 1);
            check(r.contactCount() == (stage == 0 ? 0u : 1u), "contact visibility after callback exception");
            r.input.set("probe", false);
            check(!r.input.held("probe") && r.input.released("probe"), "input exits the tick snapshot");
            p.restart();
            check(!p.paused() && !r.input.released("probe"), "restart clears pending callback input");
            trace.clear();
            p.advance(.125);
            check(trace == "BCA", "all callbacks usable after restart");
            r.beforeStep = {};
            r.onContact = {};
            r.afterStep = {};
            p.restart();
            p.advance(.125);
            check(trace == "BCA", "unbound callbacks stay detached");
            simulationState(p, 1);
        }
}
} // namespace

int main() {
    try {
        const Scene authored = fixture();
        const auto original = serializeScene(authored);
        context = "validation";
        rejects<std::invalid_argument>([&] { Playback p(authored, PlaybackMode(77)); }, "unknown mode");
        auto bad = authored;
        bad.duration = .125f;
        for (auto mode : {Simulation, Sequence})
            rejects<std::runtime_error>([&] { Playback p(bad, mode); }, "invalid scene");
        simulationTrace(authored);
        sequence(authored);
        cadence();
        stalledFrames(authored);
        realtime(authored);
        rateChanges();
        mediaClock();
        simulationRateBoundary();
        captureOrder(authored);
        lateCuts();
        steadyState();
        focusAndClocks(authored);
        callbackRecovery(authored);
        check(serializeScene(authored) == original && authored.sampleTime == 42, "authored source unchanged");
        std::cout << checks << " playback checks and " << failures << " failures\n";
        return failures ? 1 : 0;
    } catch (const std::exception& e) {
        std::cerr << "Playback QA stopped in " << context << " with " << e.what() << '\n';
        return 1;
    }
}
