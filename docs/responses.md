# Action responses

An entity can translate named input into world-space changes in linear velocity. Each response references a scene action by its stable numeric ID. The host can feed action names directly or use an input map. A script-only action can have an empty binding list.

| Kind | Trigger in the current tick | Vector units | Velocity change |
| --- | --- | --- | --- |
| `Accelerate` | Held when the tick starts | m/s² | Vector multiplied by the fixed tick length |
| `OnPress` | At least one up-to-down transition | m/s | Vector added once |
| `OnRelease` | At least one down-to-up transition | m/s | Vector added once |

## Fixed-tick example

```cpp
#include "engine/runtime.hpp"

meridian::Scene scene;
scene.physics.gravity = {};
scene.physics.damping = 0;
scene.physics.hz = 120;
scene.actions.push_back({7, "Test axis", {}});
auto& body = scene.entities.emplace_back();
body.id = 1;
body.body = meridian::Body::Dynamic;
body.responses = {{7, meridian::ResponseKind::Accelerate, {12, 0, 0}},
                  {7, meridian::ResponseKind::OnPress, {0, 2, 0}}};
meridian::validate(scene);

meridian::Runtime runtime;
runtime.input.set("Test axis", true);
runtime.step(scene); // Approximately (0.1, 2, 0) m/s.
runtime.step(scene); // Approximately (0.2, 2, 0) m/s.
```

The [runtime](runtime.md) captures input before `beforeStep`. It resolves action names and response lists from the scene after that callback, then applies responses once before physics. A rate change inside the callback takes effect next tick. Input set inside the callback also waits for the next snapshot. When renaming actions, keep their IDs and reconfigure external bindings. Existing responses will still refer to the same actions.

A tap that starts and ends between ticks triggers both edges with no held acceleration. Down, up, down within one tick triggers each edge once plus held acceleration. A catch-up frame can contain several ticks. Only the first receives the pending edges. `ActionInput::releaseAll()` produces release events for held actions. A [playback](playback.md) focus pause clears input silently. Sequence playback and direct `Physics::step` calls do not sample actions.

## Motion and limits

* Only enabled dynamic bodies respond. Editing locks, sensor status, mass and orientation have no effect on the requested change. Other body types can retain dormant responses.
* Flat and layered scenes apply X and Y, leaving Z untouched. Space applies all three components. Responses do not rotate a body or change its position directly.
* The engine sums accelerations and edge deltas separately in double precision. It adds their combined change once per axis. A nonzero change clamps the resulting component to ±1,000,000 m/s. Exact cancellation leaves the original component untouched. Subsequent fields, gravity, damping and collision impulses can change the result.
* Scene validation permits at most 32 responses per entity and 65,536 per scene, including dormant entries. Each pair of action ID and kind must be unique on its entity. Every vector component must be finite and within ±10,000 in its stated units, including unused Z. Zero vectors are allowed.

## Integration

`engine/responses.hpp` declares `validateResponses(const Scene&)` and `applyResponses(Scene&, const Tick&)`. Use scene validation to check action declarations and all response references before starting. Invalid response records throw `std::runtime_error`. The runtime already calls `applyResponses`. Calling it again with the same snapshot repeats the changes.

An empty action list returns immediately. With no held actions or edges, the module skips entity traversal. On active ticks it builds a bounded stack index for up to 128 actions, checks all response records and finite target velocities on simulated axes, then checks any [local fields](fields.md) and their targets. A failure during these checks leaves velocities unchanged. Callback edits and failures in later systems are outside this guarantee. The module retains no scene pointers between ticks. Active ticks require a finite step in (0, 1] seconds.

## Native verification

The 0.5 Release logic run passed 240 response checks and 236 independent checks. In a one-second hold, an initial 2 m/s change followed by 8 m/s² acceleration produced 10 m/s at 8, 32 and 128 Hz. With end-of-tick velocity integration, the measured X positions of 6.5, 6.125 and 6.03125 m follow the expected `6 + 4 / hz` m. This position error decreases as the tick rate rises.

After warm-up, the independent allocation counter recorded zero ordinary C++ allocations during 256 runtime ticks and 512 direct calls. These counts cover the tested input and physics paths. Run `ctest --test-dir build -C Release -R responses --output-on-failure` to repeat both suites.

The optional `test-responses.exe --bench` reports median elapsed time across seven batches for direct response calls. It excludes scene construction, rendering and physics. A local 0.5 Release run measured 0.894 ms per call for 8,192 dynamic bodies with one held response each and 2.10 ms for 2,048 bodies with 32 held responses each. With the same 8,192 bodies and no active input, the median was 42 ns per call. These results depend on the test machine and workload.
