# Scene playback

`meridian::Playback` evaluates one scene on the CPU. A host supplies the authored scene, calls the controls and reads the working scene for rendering. The host also owns focus, input mappings, audio transport, files and graphics. The `Playback` class never opens media or creates a window.

## Start a player

```cpp
#include "engine/playback.hpp"

const auto authored = meridian::loadScene(path);
meridian::Playback player(authored, meridian::PlaybackMode::Sequence);
player.seek(1.25);
const auto& pose = player.scene();
```

Keep `authored` alive and unchanged until the player is destroyed. Temporary scenes are rejected at compile time. Construction validates the scene and starts at zero, running. Each player owns one working scene and one [Runtime](runtime.md). Restart restores the working scene from the original. Reacquire references to individual entities after a restart or a callback that edits the entity list.

| Operation | Simulation | Sequence |
| --- | --- | --- |
| Initial pose | Original camera and entity transforms | Authored tracks evaluated at zero |
| `advance(dt)` | Run fixed ticks, accepting at most 0.25 s per call and retaining fractional time | Add elapsed seconds with compensated summation and sample up to the exact end |
| `advanceRealtime(dt, maxTicks)` | Apply the same time ceiling plus a hard tick budget, default 8 | Sample the same absolute pose as `advance` in one evaluation |
| `time()` | Seconds in completed runtime ticks | Absolute sequence time in seconds |
| `mediaTime()` | Completed ticks plus accepted pending seconds | Same as `time()` |
| `ended()` | Always false | True at the duration, with the final pose held |
| `seek(t)` | Unavailable | Sample a finite absolute time clamped to [0, duration], even while paused |
| `step()` | Run one tick while paused, preserving pause and fractional time | Unavailable |

**Sequence** evaluates the camera and entity tracks without running physics, runtime callbacks or input processing. A cut takes effect at its incoming key. The double scene clock drives [sprite](sprites.md) and rig sampling. Individual clips keep their own loop settings. The sequence itself never loops. Seeking earlier clears the end condition and preserves the pause setting.

For a fixed output rate, pass the exact double expression `1.0 / fps` for each frame. At integer rates from 1 through 1,000 Hz, the player compensates for rounding in this division as well as in the running sum. This puts frame 5 at exactly `5.0 / 24` after five 24 Hz advances or one 24 Hz advance followed by eight at 48 Hz. Other deltas retain their supplied precision. An absolute seek discards prior rounding corrections.

**Simulation** advances physics and the scene's animation clock. Authored camera and entity tracks do not overwrite simulation state. Connect callbacks and named actions through `player.runtime()`. Use the player's controls to advance or reset it, keeping the runtime aligned with its working scene.

The runtime and standalone physics clocks each count ticks at the current rate. When a callback requests a different rate, the current tick finishes at its original rate. The clocks preserve the low-order rounding error from division and addition across rate changes. This keeps a 24 fps sprite on frame 5 after one 24 Hz tick and eight 48 Hz ticks. The clocks still have finite double precision.

## Interactive updates

Feed elapsed seconds from a monotonic clock. When a frame stalls, `advanceRealtime` bounds the number of simulation ticks, including callbacks. The following example budgets at least eight ticks and allows a 30 Hz host to keep up with higher fixed rates under normal load.

```cpp
const auto hz = static_cast<unsigned>(std::clamp(player.scene().physics.hz, 1, 1000));
const auto budget = std::max(8u, (hz + 29u) / 30u);
const auto result = player.advanceRealtime(elapsedSeconds, budget);
```

`PlaybackAdvance::ticks` counts completed simulation ticks. `droppedSeconds` includes incoming time beyond 250 ms and whole pending ticks discarded after reaching the budget. The player uses the next tick rate, including any change requested by a callback. Fractional time survives. A previously accumulated remainder can contribute to the amount dropped. Do not feed discarded time back on the following frame.

At 1,000 Hz, a two-second stall with the default budget advances eight ticks and drops 1.992 s. At 1 Hz, a one-second stall can drop 0.75 s while the remaining 0.25 s waits for the next tick. Check discarded time even when no tick completes. The bound controls tick count. Each tick still costs whatever its physics scene and host callbacks require.

For offline simulation use paused `step()` and an explicit tick count. For frame-accurate sequence capture call `seek(double(frame) / fps)` once per requested frame.

Both advance methods share one simulation remainder and one runtime clock. A budget of zero throws `std::invalid_argument`. With a positive budget, paused, ended and invalid-delta calls report zero work. A sequence always reports zero simulation ticks and dropped seconds, including a jump to its final pose.

## Focus, restart and errors

* On focus loss call `pause(true)`. Each call clears held actions and pending press and release edges. Stop forwarding device events while unfocused. After `pause(false)`, resubmit any held actions the host wants to restore. Pause preserves the clock and its fractional remainder.
* `advance` ignores nonpositive or nonfinite deltas and does nothing while paused or ended. A huge finite delta can finish a sequence in one call. Pause and end are separate states.
* `restart()` plays from zero, clears runtime timing, diagnostics, contacts and input, and retains callback bindings. Reset any external audio clock separately.
* An unknown mode or a nonfinite sequence seek throws `std::invalid_argument`. Unsupported controls, stepping while running and playback changes from inside a runtime callback throw `std::logic_error`. Read-only queries are safe during callbacks. Callback failures propagate according to the runtime's tick order. Restart to recover a clean scene after a host error.

## Synchronizing an external soundtrack

The host can use [Media](native-media.md) to play a snapshot of the audio clips. Stop audio on pause, focus loss, a seek, restart or sequence end. When audible playback resumes, read `mediaTime()` after the update returns. At 1 Hz after three 0.25 s updates, the displayed pose remains at zero while audio resumes at 0.75 s. A manual tick adds one period to both clocks. Restart clears both.

Treat any positive `droppedSeconds` as a discontinuity, including an update with no new pose. The media anchor may move backward if a manual tick changes the rate with a large fraction still pending. For example, after the three updates above, a manual 1 Hz tick requests 1,000 Hz. The media anchor reaches 1.75 s. Advancing 0.001 s with an eight-tick budget then drops 0.743 s and moves the anchor to 1.008 s. Seek audio to the new anchor or suspend it during repeated stalls.

Rebase the monotonic frame timer after startup simulation, pauses or a blocking media start. Meridian Player pauses on focus loss and waits for Space to resume. Snapshots and manual stepping need no audio device. Device latency and the audio API's float start time limit synchronization precision.

Run `ctest --test-dir build -C Release -R playback --output-on-failure` for the CPU playback checks. To inspect individual frame times and sprite cells at four update rates, run `build\out\Release\test-playback.exe --trace`.
