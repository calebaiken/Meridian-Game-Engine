# Replaying digital input

An `InputTrace` stores changes to named [actions](input-map.md) at fixed simulation ticks. Use it to repeat a physical test or compare the same input across builds. A recording contains no scene, device state, wall clock or saved physics state.

## Trace file

The following UTF-8 JSON array assumes a scene action named `Thrust` and a run of at least five ticks.

```json
[
  {"tick": 0, "action": "Thrust", "down": true},
  {"tick": 2, "action": "Thrust", "down": false},
  {"tick": 2, "action": "Thrust", "down": true},
  {"tick": 4, "action": "Thrust", "down": false}
]
```

The first press affects tick zero. The action stays held on tick one. Tick two receives a release followed by a press, so both edge flags are set and the final state is down. Tick four releases the action. The [response rules](responses.md) determine the velocity changes.

| Field | Required value |
| --- | --- |
| `tick` | Unsigned integer from zero through `ticks - 1`, in nondecreasing order. Signs, fractions and exponents are invalid. |
| `action` | Exact scene action name after JSON escape decoding. Names are case sensitive and Unicode normalization is preserved. |
| `down` | JSON boolean. Use `true` to press and `false` to release. |

Each object must have these three keys exactly once, in any order. Duplicate keys are rejected even if their escapes differ. Repeated events are valid and count toward the limit. A repeated down on an already held action adds no new edge.

## Running a trace

```cpp
#include "engine/input_trace.hpp"
#include "engine/runtime.hpp"

meridian::Scene run = authored;
meridian::Runtime runtime;
constexpr uint32_t ticks = 120;
const auto trace = meridian::InputTrace::load(run, tracePath, ticks);
for (uint32_t tick = 0; tick < ticks; ++tick) {
    trace.apply(runtime.input, tick);
    runtime.step(run);
}
```

Use `InputTrace::parse(run, jsonText, ticks)` for in-memory text. Both entry points validate the scene's action declarations. The trace copies names and stores events in file order. The original scene, file and text can be released. If action names change, update the recording to match.

Call `apply` immediately before each [runtime](runtime.md) step. Input submitted inside a callback goes to the next tick because the current snapshot has already been captured. Use one input source per action and avoid live device writes during replay. For a fresh run restore the same initial scene and reset the runtime and any state owned by callbacks.

`apply` dispatches only the requested tick. It never clears held state, fills skipped ticks or rewinds a simulation. A tick with no events leaves input untouched, including calls past the last event. An immutable trace can feed independent runtimes in different orders. Replaying a scene still depends on its starting state, tick rates, callbacks and engine build. This API makes no cross-platform guarantee of bitwise-identical physics.

## Bounds and cost

* The input may contain up to 1,048,576 bytes, including whitespace and an optional initial UTF-8 byte order mark, and up to 16,384 events. The empty array is valid for any tick count, including zero.
* The API accepts a 32-bit unsigned tick count. Its largest possible event index is 4,294,967,294. The trace allocates no array indexed by duration.
* `load` reads a local file through the engine's bounded file reader. Malformed JSON, raw NUL bytes, invalid records and out-of-range inputs throw `std::runtime_error`. An invalid recording returns no partial trace.
* `size()` counts recorded events. Lookup uses binary search, then visits matching events in order. The first press of a new name can allocate in `ActionInput`. Repeated dispatch reuses those entries.

## Native verification

The 0.5 Release logic run passed 74 input trace checks and 2,746 independent checks. The independent tests covered 1,022 ordered input histories within a tick and found all 16,384 events in scrambled order while checking the empty ticks beside each one. Manual input and replay agreed across eight simulation ticks, ending at X = 7 m and Y = 3.125 m. The allocation counter recorded zero ordinary C++ allocations over 1,024 warmed changes.

The separate 0.5 command-line and player replay test passed 260 checks across 50 process launches. The tap and hold cases both matched their expected velocities exactly and positions within 0.000001 m. Each player snapshot matched the corresponding command-line render. The position tolerance accounts for floating-point rounding across collision substeps.

Run `ctest --test-dir build -C Release -R input-trace --output-on-failure` to repeat both suites. The optional `test-input-trace.exe --bench` times seven warmed passes at the event limit. On the local 0.5 Release build, dispatching 16,384 events took a median 0.480 ms in one tick and 3.49 ms spread over 65,536 ticks. These machine-specific times exclude parsing and physics.
