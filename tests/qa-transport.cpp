// Drive the same commands as the window without opening a window, device or audio stream.
#include "player/transport.hpp"
#include <iostream>
#include <stdexcept>

namespace {
using namespace meridian;
using player::Command;
using player::Transport;

unsigned checks = 0;
void check(bool ok, const char* what) {
    if (!ok)
        throw std::runtime_error(what);
    ++checks;
}
void resetOnce(Transport& controls, const char* what) {
    check(controls.consumeReset() && !controls.consumeReset(), what);
}
void command(Transport& controls, Command key, const char* what) {
    check(controls.apply(key), what);
    resetOnce(controls, what);
}

void simulation() {
    Scene scene;
    scene.physics.hz = 8;
    Playback p(scene, PlaybackMode::Simulation);
    Transport controls(p, PlaybackMode::Simulation, false);
    check(controls.running() && !controls.sequence() && !controls.muted(), "simulation launch");
    resetOnce(controls, "simulation initial reset");
    check(!controls.apply(Command::Back) && !controls.apply(Command::Forward) &&
              !controls.apply(Command::Mute) && !controls.muted() && !controls.consumeReset(),
          "running simulation ignores arrows and has no audio to mute");

    // Lose focus after half a tick with both a held action and a queued tap.
    auto& input = p.runtime().input;
    input.set("held", true);
    input.set("tap", true);
    input.set("tap", false);
    check(!controls.advance(1. / 16) && !controls.consumeReset(), "subtick should keep accumulating");
    controls.loseFocus();
    controls.loseFocus();
    resetOnce(controls, "focus events coalesce until the host consumes the reset");
    check(!input.held("held") && !input.pressed("held") && !input.pressed("tap") && !input.released("tap"),
          "focus loss clears held actions and queued edges");
    check(p.paused() && !controls.running() && !controls.advance(20) && p.time() == 0 &&
              !controls.apply(Command::Back) && !controls.consumeReset(),
          "paused simulation stays still");
    command(controls, Command::Forward, "paused simulation advances one tick");
    check(p.paused() && p.time() == .125 && p.runtime().ticks() == 1, "manual tick keeps pause");
    command(controls, Command::Toggle, "explicit resume after focus loss");
    check(controls.advance(1. / 16) && p.time() == .25 && !controls.consumeReset(),
          "manual tick leaves the two half ticks intact");
    check(!controls.advance(1. / 16), "another half tick");
    command(controls, Command::Restart, "simulation restart");
    check(controls.running() && p.time() == 0 && p.runtime().ticks() == 0 && !controls.advance(1. / 16),
          "restart clears the fractional tick");
    command(controls, Command::Toggle, "user pauses simulation");
    input.set("queued", true);
    controls.loseFocus();
    resetOnce(controls, "focus loss while user-paused");
    check(p.paused() && !controls.running() && !input.held("queued") && !input.pressed("queued"),
          "already paused simulation clears stale input");
}

void sequence() {
    Scene scene;
    scene.duration = 12.5f;
    scene.audio.push_back({"transport.wav"}); // Metadata only. The controls never decode this file.
    Playback p(scene, PlaybackMode::Sequence);
    Transport controls(p, PlaybackMode::Sequence, true);
    check(controls.sequence() && controls.running() && controls.muted(), "muted sequence launch");
    resetOnce(controls, "sequence initial reset");
    command(controls, Command::Mute, "unmute a scene with audio");
    check(!controls.muted() && controls.running() && p.time() == 0, "unmute preserves playback");
    for (unsigned i = 1; i <= 6; ++i)
        check(controls.advance(1. / 24) && p.time() == double(i) / 24 && !controls.consumeReset(),
              "24 Hz fractional frame clock");
    command(controls, Command::Forward, "running seek");
    check(p.time() == 5.25 && controls.running(), "seek retains fractional seconds");
    controls.loseFocus();
    resetOnce(controls, "sequence focus loss");
    check(p.paused() && !controls.advance(20) && p.time() == 5.25, "paused sequence ignores wall time");
    command(controls, Command::Back, "paused backwards seek");
    check(p.time() == .25 && p.paused(), "backwards seek keeps pause");
    command(controls, Command::Back, "seek clamps to start");
    check(p.time() == 0 && p.paused(), "start reached while paused");
    for (int i = 0; i < 3; ++i)
        command(controls, Command::Forward, "paused forward seek");
    check(p.time() == 12.5 && p.ended() && p.paused(), "paused seek clamps to end");
    command(controls, Command::Toggle, "replay after seeking to end");
    check(p.time() == 0 && controls.running(), "replay returns to zero and plays");
    command(controls, Command::Mute, "mute before natural end");
    check(controls.advance(12.25) && p.time() == 12.25 && !controls.consumeReset(),
          "sequence follows elapsed time without the simulation cap");
    check(controls.advance(.25) && p.ended() && !controls.running() && p.time() == 12.5,
          "natural sequence end");
    resetOnce(controls, "natural end reset");
    check(!controls.advance(1) && !controls.consumeReset(), "idle at end without repeated resets");
    command(controls, Command::Toggle, "replay after natural end");
    check(controls.running() && controls.muted() && p.time() == 0 && !p.ended(), "replay retains mute");
    command(controls, Command::Toggle, "pause for restart");
    check(!controls.running() && p.paused(), "toggle pauses sequence");
    command(controls, Command::Restart, "restart from pause");
    check(controls.running() && controls.muted() && p.runtime().ticks() == 0,
          "restart plays muted and sequence never ticks physics");
}

void simulationBudget(int hz, unsigned expected) {
    Scene scene;
    scene.physics.hz = hz;
    Playback p(scene, PlaybackMode::Simulation);
    Transport controls(p, PlaybackMode::Simulation, false);
    resetOnce(controls, "stall initial reset");
    check(controls.advance(.25) && p.runtime().ticks() == expected, "bounded ticks after a stall");
    resetOnce(controls, "discarded simulation time requests a reset");
}

void fractionsAfterStall() {
    Scene scene;
    scene.physics.hz = 64;
    Playback p(scene, PlaybackMode::Simulation);
    Transport controls(p, PlaybackMode::Simulation, false);
    resetOnce(controls, "fraction initial reset");
    // 9.5 ticks arrive. Eight run, one is discarded and half stays pending.
    check(controls.advance(19. / 128) && p.time() == .125, "eight tick work ceiling");
    resetOnce(controls, "one dropped tick");
    check(controls.advance(1. / 128) && p.time() == 9. / 64 && !controls.consumeReset(),
          "only the retained half tick carries over");
}

void stallWithoutTick() {
    Scene scene;
    scene.physics.hz = 1;
    Playback p(scene, PlaybackMode::Simulation);
    Transport controls(p, PlaybackMode::Simulation, false);
    resetOnce(controls, "slow simulation initial reset");
    check(!controls.advance(1) && p.time() == 0, "one second stall admits only a quarter second");
    resetOnce(controls, "discarded time needs resynchronization even without a completed tick");
    check(!controls.advance(.25) && !controls.advance(.25) && controls.advance(.25) && p.time() == 1 &&
              !controls.consumeReset(),
          "one complete tick after three more frames");
}

void changingRate() {
    Scene scene;
    scene.physics.hz = 64;
    Playback p(scene, PlaybackMode::Simulation);
    Transport controls(p, PlaybackMode::Simulation, false);
    resetOnce(controls, "changing rate initial reset");
    p.runtime().beforeStep = [](Scene& world, const Tick& tick) {
        if (tick.index == 0)
            world.physics.hz = 1000;
    };
    check(controls.advance(.25) && p.runtime().ticks() == 8, "rate increase retains current frame budget");
    resetOnce(controls, "first frame drops time");
    check(controls.advance(.25) && p.runtime().ticks() == 42, "next frame admits 34 more ticks");
    resetOnce(controls, "second frame drops time");
}

void audioRecovery() {
    player::AudioRecovery audio;
    check(!audio.suspended() && !audio.update(.5, false), "stable playback needs no recovery");
    check(!audio.update(.125, true) && !audio.suspended(), "first stall allows immediate audio resync");
    check(!audio.update(1, false) && !audio.suspended(), "an isolated stall expires silently");
    check(!audio.update(.125, true) && !audio.suspended(), "a full clean second separates stalls");
    check(!audio.update(.5, false) && !audio.update(.125, true) && audio.suspended(),
          "second stall within a second suspends audio");
    check(!audio.update(.75, false) && !audio.update(.125, true) && audio.suspended(),
          "a further stall restarts the clean interval");
    check(!audio.update(1023. / 1024, false) && audio.suspended(), "one fraction short of recovery");
    check(audio.update(1. / 1024, false) && !audio.suspended(), "one clean second requests resync");
    check(!audio.update(.25, false) && !audio.suspended(), "resync is requested only once");

    check(!audio.update(.125, true) && !audio.update(.125, true) && audio.suspended(),
          "consecutive stalls suspend again");
    audio.reset();
    check(!audio.suspended() && !audio.update(.125, true) && !audio.suspended(),
          "explicit reset clears suspension and stall history");
    check(!audio.update(.125, true) && audio.suspended(), "fresh pair after explicit reset");
    for (int frame = 1; frame < 24; ++frame)
        check(!audio.update(1. / 24, false) && audio.suspended(), "fractional cadence recovers too early");
    check(audio.update(1. / 24, false) && !audio.suspended(), "24 clean frames at 24 Hz recover audio");
    check(!audio.update(1. / 24, false), "fractional cadence recovery only once");
    for (int hz = 1; hz <= 1000; ++hz) {
        check(!audio.update(.25, true) && !audio.suspended(), "new stall is isolated");
        check(!audio.update(.25, true) && audio.suspended(), "repeated stall suspends");
        int first = 0;
        for (int i = 1; i <= hz; ++i)
            if (audio.update(1. / hz, false) && !first)
                first = i;
        check(first == hz && !audio.suspended(), "one stable second at each supported rate");
    }
}
} // namespace

int main() {
    try {
        simulation();
        sequence();
        simulationBudget(240, 8);
        simulationBudget(241, 9);
        simulationBudget(1000, 34);
        fractionsAfterStall();
        stallWithoutTick();
        changingRate();
        audioRecovery();
        std::cout << checks << " player transport checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Transport failed after " << checks << " checks. " << error.what() << '\n';
        return 1;
    }
}
