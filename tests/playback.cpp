#include "engine/playback.hpp"
#include "engine/sprites.hpp"
#include <array>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <type_traits>

namespace {
using namespace meridian;
using enum PlaybackMode;
static_assert(!std::is_constructible_v<Playback, Scene&&, PlaybackMode>);
static_assert(!std::is_constructible_v<Playback, const Scene&&, PlaybackMode>);
static_assert(!std::is_copy_constructible_v<Playback>);
constexpr double huge = std::numeric_limits<double>::max();
constexpr double inf = std::numeric_limits<double>::infinity();
constexpr double nanValue = std::numeric_limits<double>::quiet_NaN();

int checks = 0;
void check(bool ok, const char* message) {
    ++checks;
    if (!ok)
        throw std::runtime_error(message);
}
template <class Error> void rejects(auto&& call) {
    try {
        call();
    } catch (const Error&) {
        ++checks;
        return;
    }
    throw std::runtime_error("Playback accepted an invalid operation");
}

Scene tracks() {
    Scene s;
    s.duration = 1;
    s.sampleTime = .875;
    s.physics.hz = 8;
    s.physics.gravity = {};
    s.physics.damping = 0;
    s.spriteClips.push_back({3, "Clock", 4, 1, 4});
    // CPU evaluation only. Nothing opens these media paths.
    s.audio.push_back({"timing.wav"});
    auto& e = s.entities.emplace_back();
    e.id = 1;
    e.shape = Shape::Sprite;
    e.spriteClip = 3;
    e.path = "timing.png";
    e.body = Body::Dynamic;
    e.position.x = 9;
    e.velocity.x = 2;
    for (int i = 0; i < 3; ++i) {
        Camera c = s.camera;
        c.fov = 50.f + 20.f * i;
        setKey(s, .5f * i, c, i == 1);
        TransformKey k;
        k.time = .5f * i;
        k.position.x = 4.f * i;
        k.cut = i == 1;
        e.keys.push_back(k);
    }
    return s;
}

void sequence(const Scene& seed) {
    Playback p(seed, Sequence);
    p.runtime().beforeStep = [](Scene&, const Tick&) { throw std::runtime_error("Simulated a sequence"); };
    const Scene& s = p.scene();
    SpriteLibrary clips;
    clips.sync(s.spriteClips);
    const auto frame = [&] { return clips.sample(s.entities[0], s.sampleTime).frame; };
    check(&s != &seed && !p.paused() && !p.ended() && !p.time(), "sequence startup");
    check(s.entities[0].position.x == 0 && s.camera.fov == 50 && frame() == 0, "initial evaluation");
    const double left = std::nextafter(.5, 0.);
    p.advance(left);
    check(p.time() == left && s.sampleTime == left && s.entities[0].position.x == 0 && s.camera.fov == 50 &&
              frame() == 1,
          "premature cut or sprite frame");
    p.advance(.5 - left);
    check(p.time() == .5 && s.entities[0].position.x == 4 && s.camera.fov == 70 && frame() == 2,
          "cut boundary");
    p.pause(true);
    p.seek(.75);
    p.advance(huge);
    check(p.paused() && p.time() == .75 && s.entities[0].position.x == 6 && s.camera.fov == 80,
          "paused seek and interpolation");
    rejects<std::logic_error>([&] { p.step(); });
    for (double bad : {inf, -inf, nanValue})
        rejects<std::invalid_argument>([&] { p.seek(bad); });
    check(p.time() == .75, "failed seek changed time");
    p.seek(std::nextafter(1., 0.));
    check(!p.ended() && frame() == 3, "premature sequence end");
    p.seek(huge);
    p.pause(false);
    p.advance(.25);
    check(p.ended() && !p.paused() && p.time() == 1 && s.entities[0].position.x == 8 && s.camera.fov == 90 &&
              frame() == 0,
          "end pose or independent clip loop");
    p.seek(-huge);
    for (double dt : {-1., 0., inf, nanValue})
        p.advance(dt);
    check(!p.time() && !p.ended() && !p.paused() && s.camera.fov == 50, "rewind and invalid deltas");
    for (int i = 0; i < 10; ++i)
        p.advance(.1);
    check(p.ended() && !p.runtime().ticks() && !p.runtime().time(), "compensated sequence clock");
    p.pause(true);
    p.restart();
    check(!p.paused() && !p.time() && !p.ended() && frame() == 0, "restart did not rearm sequence");
    p.advance(huge);
    check(p.ended() && p.time() == 1, "huge sequence delta");
}

void cadence(Scene seed, bool trace) {
    auto& clip = seed.spriteClips[0];
    clip.columns = 8;
    clip.fps = 24;
    const SpriteTimeline strip(clip);
    Playback p(seed, Sequence);
    for (int hz : {24, 60, 120, 1000}) {
        p.restart();
        for (int i = 1; i <= hz; ++i) {
            p.advance(1. / hz);
            const auto frame = strip.sample(p.scene().sampleTime, {}).frame;
            if (trace)
                std::cout << "Frame " << hz << ' ' << i << ' ' << std::setprecision(17) << p.time() << ' '
                          << frame << '\n';
            if (p.time() != double(i) / hz || frame != (24 * i / hz) % 8)
                throw std::runtime_error("Fixed-rate clock slipped a sprite frame");
        }
        check(p.ended(), "fixed-rate duration");
    }
    p.seek(0);
    for (int i = 0; i < 6; ++i)
        p.advance(1. / 24);
    for (int i = 0; i < 15; ++i)
        p.advance(1. / 60);
    check(p.time() == .5, "mixed frame rates");
    for (int hz : {48, 120}) {
        p.seek(0);
        p.advance(1. / 24);
        for (int i = 0; i < hz / 6; ++i)
            p.advance(1. / hz);
        if (trace)
            std::cout << "Switch " << hz << ' ' << p.time() << ' ' << strip.sample(p.time(), {}).frame
                      << '\n';
        check(p.time() == 5. / 24 && strip.sample(p.time(), {}).frame == 5,
              "frequency change skipped a sprite boundary");
    }
    p.seek(0);
    p.advance(1. / 60);
    check(p.time() == 1. / 60, "seek retained a previous frame count");
    for (double neighbor : {std::nextafter(1. / 24, 0.), std::nextafter(1. / 24, 1.)}) {
        p.seek(0);
        p.advance(neighbor);
        check(p.time() == neighbor, "rounded a neighboring delta to a frame boundary");
    }
}

void tickRateChanges(Scene seed) {
    seed.physics.hz = 24;
    seed.spriteClips[0].fps = 24;
    seed.spriteClips[0].columns = 8;
    const SpriteTimeline strip(seed.spriteClips[0]);
    for (int rate : {48, 120}) {
        Playback p(seed, Simulation);
        p.runtime().beforeStep = [rate](Scene& s, const Tick&) { s.physics.hz = rate; };
        p.pause(true);
        p.step();
        Physics direct;
        Scene comparison = seed;
        direct.step(comparison);
        comparison.physics.hz = rate;
        for (int frame = 2; frame <= 24; ++frame) {
            for (int i = 0; i < rate / 24; ++i) {
                p.step();
                direct.step(comparison);
            }
            const double expected = frame / 24.;
            check(p.time() == expected && p.mediaTime() == expected && p.scene().sampleTime == expected &&
                      p.runtime().physics.time() == expected && direct.time() == expected &&
                      strip.sample(p.time(), {}).frame == frame % 8,
                  "simulation rate switch missed a sprite boundary");
        }
    }
    // A complete cycle sums to 23/180 seconds. Every segment has a
    // different rate, so this exercises the carried correction repeatedly.
    Playback mixed(seed, Simulation);
    mixed.runtime().beforeStep = [](Scene& s, const Tick& tick) {
        constexpr std::array rates{24, 30, 48, 60, 120, 144};
        s.physics.hz = rates[(tick.index + 1) % rates.size()];
    };
    for (int pass = 0; pass < 2; ++pass) {
        mixed.restart();
        mixed.pause(true);
        for (int cycle = 1; cycle <= 44; ++cycle) {
            for (int i = 0; i < 6; ++i)
                mixed.step();
            const double expected = cycle * 23 / 180.;
            check(mixed.time() == expected && mixed.runtime().physics.time() == expected &&
                      mixed.scene().sampleTime == expected,
                  "mixed-rate clock drift or stale correction after restart");
        }
    }
}

void stalls(Scene seed) {
    seed.physics.hz = 1000;
    Playback p(seed, Simulation);
    unsigned calls = 0;
    p.runtime().beforeStep = [&](Scene&, const Tick&) { ++calls; };
    p.advance(.0005);
    check(!p.time() && p.mediaTime() == .0005, "media clock missed a partial tick");
    const auto stalled = p.advanceRealtime(2.);
    check(stalled.ticks == 8 && calls == 8 && p.time() == .008 &&
              std::abs(stalled.droppedSeconds - 1.992) < 1e-14,
          "one long stall exceeded the interactive tick budget");
    for (double bad : {-huge, 0., inf, nanValue}) {
        const auto idle = p.advanceRealtime(bad);
        check(!idle.ticks && !idle.droppedSeconds, "invalid delta consumed an interactive tick");
    }
    rejects<std::invalid_argument>([&] { (void)p.advanceRealtime(1, 0); });
    p.pause(true);
    const auto paused = p.advanceRealtime(huge, 1);
    check(!paused.ticks && !paused.droppedSeconds && calls == 8, "pause counted a stall");
    check(std::abs(p.mediaTime() - .0085) < 1e-14, "dropped time entered the media clock");
    p.step();
    check(std::abs(p.mediaTime() - .0095) < 1e-14, "manual step discarded pending media time");
    p.pause(false);
    p.advance(.0005);
    check(calls == 10 && p.time() == .01, "fractional tick lost across advance methods");
    p.restart();
    check(!p.mediaTime(), "media clock survived restart");
    p.advance(huge);
    check(p.runtime().ticks() == 250 && p.time() == .25, "ordinary catch-up policy changed");

    // The initial 4 Hz rate alone would suggest only one tick. The first
    // callback switches to 1 kHz with 125 ms of accepted time still pending.
    auto slow = seed;
    slow.physics.hz = 4;
    Playback shifted(slow, Simulation);
    shifted.runtime().beforeStep = [](Scene& s, const Tick&) { s.physics.hz = 1000; };
    shifted.advance(.1875);
    const auto burst = shifted.advanceRealtime(.1875, 4);
    check(burst.ticks == 4 && shifted.time() == .253 && std::abs(burst.droppedSeconds - .122) < 1e-14,
          "rate switch bypassed the tick budget");
    const auto next = shifted.advanceRealtime(.001, 4);
    check(next.ticks == 1 && !next.droppedSeconds, "stale catch-up work after a stall");

    auto coarse = seed;
    coarse.physics.hz = 1;
    Playback idle(coarse, Simulation);
    const auto silent = idle.advanceRealtime(1.);
    check(!silent.ticks && !idle.time() && silent.droppedSeconds == .75,
          "lost time must be visible even when no tick completes");
    idle.pause(true);
    check(idle.mediaTime() == .25, "slow-rate media pause rewound to the last completed tick");
    idle.pause(false);
    for (int i = 0; i < 3; ++i)
        idle.advance(.25);
    check(idle.time() == 1 && idle.runtime().ticks() == 1, "slow tick lost its accepted time");

    // A paused manual tick can change rates while preserving old pending
    // time. Consuming the new budget may move the audio anchor backward.
    Playback jumpRate(coarse, Simulation);
    for (int i = 0; i < 3; ++i)
        jumpRate.advance(.25);
    jumpRate.pause(true);
    jumpRate.runtime().beforeStep = [](Scene& s, const Tick&) { s.physics.hz = 1000; };
    jumpRate.step();
    check(jumpRate.mediaTime() == 1.75, "manual tick consumed pending media time");
    jumpRate.pause(false);
    const auto trim = jumpRate.advanceRealtime(.001);
    check(trim.ticks == 8 && std::abs(trim.droppedSeconds - .743) < 1e-14 &&
              std::abs(jumpRate.mediaTime() - 1.008) < 1e-14,
          "retained media time survived dropping a backlog at the new rate");

    Playback seq(seed, Sequence);
    const auto jump = seq.advanceRealtime(.75, 1);
    check(!jump.ticks && !jump.droppedSeconds && seq.mediaTime() == .75 && seq.time() == .75 &&
              seq.scene().camera.fov == 80,
          "sequence lost time to a simulation budget");
    const auto end = seq.advanceRealtime(huge);
    check(seq.ended() && !end.ticks && !end.droppedSeconds, "sequence stall did not hold the end");
}

void runtimeParity(Scene seed) {
    Playback player(seed, Simulation);
    Scene reference = seed;
    reference.sampleTime = 0;
    Runtime runtime;
    auto rate = [](Scene& s, const Tick& tick) {
        if (tick.index % 7 == 0)
            s.physics.hz = s.physics.hz == 120 ? 61 : 120;
    };
    runtime.beforeStep = player.runtime().beforeStep = rate;
    constexpr std::array deltas{1. / 144, 1. / 60, .004, .11, .25, .53, .002};
    for (int i = 0; i < 250; ++i) {
        const double dt = deltas[i % deltas.size()];
        const int count = runtime.advance(reference, dt);
        if (i % 2) {
            const auto update = player.advanceRealtime(dt, 64);
            if (update.ticks != unsigned(count))
                throw std::runtime_error("Realtime tick count diverged from Runtime");
        } else
            player.advance(dt);
        if (player.time() != runtime.time() || player.runtime().ticks() != runtime.ticks() ||
            player.scene().entities[0].position != reference.entities[0].position ||
            player.scene().sampleTime != reference.sampleTime)
            throw std::runtime_error("Alternating advance methods diverged from Runtime");
    }
    check(player.time() > 0, "empty runtime parity trace");
}

void simulation(const Scene& seed) {
    Playback p(seed, Simulation);
    const Scene& s = p.scene();
    const auto& run = p.runtime();
    int calls = 0;
    p.runtime().beforeStep = [&](Scene&, const Tick& tick) {
        ++calls;
        check(!tick.input.pressed("tap") && !tick.input.released("tap") && !tick.input.held("held"),
              "focus pause leaked stale input");
    };
    check(!s.sampleTime && s.camera.fov == seed.camera.fov && s.entities[0].position.x == 9,
          "simulation evaluated authored tracks");
    rejects<std::logic_error>([&] { p.seek(0); });
    rejects<std::logic_error>([&] { p.step(); });
    auto& input = p.runtime().input;
    input.set("tap", true);
    input.set("tap", false);
    input.set("held", true);
    for (double dt : {-1., 0., inf, nanValue, .0625})
        p.advance(dt);
    check(!run.ticks() && !calls, "incomplete frame advanced simulation");
    p.pause(true);
    input.set("held", true);
    p.pause(true);
    p.advance(huge);
    p.step();
    check(p.paused() && calls == 1 && p.time() == .125 && s.sampleTime == .125 &&
              s.entities[0].position.x == 9.25f,
          "single paused tick");
    p.pause(false);
    p.advance(.0625);
    check(calls == 2 && run.ticks() == 2, "manual step consumed a partial tick");
    p.advance(huge);
    check(calls == 4 && p.time() == .5, "simulation catch-up limit");
    for (int i = 0; i < 3; ++i)
        p.advance(.25);
    check(!p.ended() && p.time() == 1.25 && s.entities[0].position.x == 11.5f, "simulation duration");
    p.advance(.0625);
    p.pause(true);
    input.set("held", true);
    p.restart();
    p.advance(.0625);
    check(!p.paused() && !p.time() && !run.ticks() && !input.held("held") && s.entities[0].position.x == 9,
          "restart retained mutable state");
    p.advance(.0625);
    check(calls == 11, "restart lost a callback");
    p.runtime().beforeStep = [&](Scene&, const Tick&) { p.pause(true); };
    rejects<std::logic_error>([&] { p.advance(.125); });
    p.runtime().beforeStep = {};
    p.restart();
    p.advance(.125);
    check(run.ticks() == 1 && p.time() == .125, "exception left the player locked");
}
} // namespace

int main(int argc, char** argv) {
    try {
        const Scene seed = tracks();
        const auto original = serializeScene(seed);
        sequence(seed);
        cadence(seed, argc == 2 && std::string_view(argv[1]) == "--trace");
        simulation(seed);
        tickRateChanges(seed);
        stalls(seed);
        runtimeParity(seed);
        check(serializeScene(seed) == original && seed.sampleTime == .875, "authored scene mutated");
        rejects<std::invalid_argument>([&] { Playback invalid(seed, PlaybackMode(-1)); });
        auto bad = seed;
        bad.duration = 0;
        rejects<std::runtime_error>([&] { Playback invalid(bad, Sequence); });
        std::cout << checks << " playback checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Playback test failed. " << e.what() << '\n';
        return 1;
    }
}
