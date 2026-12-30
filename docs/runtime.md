# Native runtime

`meridian::Runtime` connects host logic to fixed physics ticks. It needs no window, graphics device, audio device or platform input API. The host owns the scene and maps device events or recorded input to named actions. Use one runtime for each active scene.

## Attach a host

Include [runtime.hpp](../engine/runtime.hpp) and link the `meridian` target. CPU simulation uses the scene, physics, sprites, fields, dynamics, input map and response modules. The host can drive named inputs without polling hardware or constructing a renderer.

This host records when a named action fires, when contact pairs first touch and how far simulation has advanced. Replace each log operation with the appropriate application logic.

```cpp
#include "engine/runtime.hpp"
#include <iostream>

struct Host {
    meridian::Runtime runtime;

    Host() {
        runtime.beforeStep = [](meridian::Scene&, const meridian::Tick& tick) {
            if (tick.input.pressed("primary"))
                std::cout << "Action at tick " << tick.index << '\n';
        };
        runtime.onContact = [](meridian::Scene&, const meridian::ContactEvent& event) {
            if (event.phase == meridian::ContactPhase::Enter) {
                const auto& pair = event.contact;
                std::cout << (pair.sensor ? "Sensor " : "Contact ") << pair.a << " / " << pair.b << '\n';
            }
        };
        runtime.afterStep = [](meridian::Scene&, const meridian::Tick& tick) {
            if (tick.input.released("primary"))
                std::cout << "Released after " << tick.time + tick.dt << " s\n";
        };
    }

    int frame(meridian::Scene& scene, double elapsedSeconds, bool active) {
        runtime.input.set("primary", active);
        return runtime.advance(scene, elapsedSeconds);
    }
};
```

All three callbacks are optional. Set them once before entering the host loop. Keep the scene valid and entity IDs unique. The caller decides when to draw, save, pause or discard a simulated scene.

## One fixed tick

1. The runtime snapshots all action states and calls `beforeStep`. Here `runtime.physics.contacts` is still the prior tick's contact list.
2. The runtime applies any [body responses](responses.md) to that snapshot. Then `Physics::step` samples [local force fields](fields.md) at the resulting velocity, applies gravity and damping, and resolves motion and contacts. The runtime records the completed tick and simulated time. A direct call to `Physics::step` bypasses action processing.
3. `onContact` receives each changed or sustained contact pair in ascending ID-pair order.
4. `afterStep` sees the updated scene and current contacts.

`tick.index` is zero-based. `tick.time` is the tick's starting time and `tick.dt` its duration in seconds. Both callbacks receive the same values. `runtime.ticks()` and `runtime.time()` count completed work. A change to `scene.physics.hz` inside a callback applies to the next tick.

`runtime.advance(scene, seconds)` returns the number of ticks run. It retains fractional time and accepts up to 0.25 seconds per frame. A long stall drops excess wall time. For headless execution or replay, use `runtime.step(scene)` once per desired tick. A manual tick leaves accumulated frame time untouched.

The runtime and its physics solver each keep an elapsed clock. Both count completed ticks at the current rate and carry rounding error across rate changes. Advancing through the runtime keeps them aligned. Reset the runtime to restart both together. Resetting `runtime.physics` alone restarts field timing and clears contact state while leaving host time unchanged. The elapsed clocks are transient and loading a scene starts a new run.

## Solver diagnostics

`runtime.physics.stats` describes one tick. `runtime.physicsTotals()` retains cumulative diagnostics since the most recent `reset()`, including earlier ticks inside a single catch-up call. The runtime records them before contact and after-step callbacks. A frame that completes no ticks leaves them unchanged.

* `substepTicks`, `sweepTicks`, `spinTicks` and `angularSweepTicks` count ticks affected by the corresponding [solver limits](native-physics.md#work-limits-and-diagnostics). Several limits may occur during one tick.
* `angularSweeps` totals rotating pair searches, including sensor checks and rejected candidates.
* `firstTick` is the one-based number of the first completed tick with a solver limit. Zero means no limit. Callbacks use zero-based `tick.index`, so the same tick has index `firstTick - 1`.
* `fieldBodies` sums the number of affected targets on each tick. A body reached on two ticks counts twice. `fieldContributions` totals participating source and target pairs.
* `fieldLimited` counts individual contributions clipped by a source's acceleration limit. `fieldAggregateLimits` counts target updates clipped by the global field bound. `firstFieldLimitTick` records the first tick with either type of clipping, starting at 1. Zero means none. Authored acceleration clipping leaves `firstTick` unchanged.

Hosts driving `Physics::step` directly can create `meridian::PhysicsTotals totals` and call `totals.record(solver.stats, completedTick)` once per completed tick, starting at 1. The CLI step report with `--out` exposes these totals under `limits`, using JSON null for an absent first tick.

## Actions

Call `input.set(name, down)` on each transition. Sending the same state repeatedly is safe. Query `tick.input.held(name)`, `pressed(name)` and `released(name)` inside callbacks. Names are case-sensitive, and unknown actions return false.

If a press and release both arrive before a physics tick, their two edge flags survive together with the final held state. Repeated transitions of the same type coalesce. A catch-up frame consumes pending edges on its first tick only. Input submitted inside callbacks waits until the following tick. Outside callbacks, the input queries show pending state.

When the window loses focus, call `devices.reset(runtime.input)` for a device host or `map.reset(runtime.input)` for a direct [input map](input-map.md). For direct named input, use `clear()` to discard all pending events, or `cancel(name)` to forget one action. These calls preserve a running tick's snapshot. Use `releaseAll()` only when the next tick should receive actual release edges.

For repeatable runs, deliver recorded actions at the same tick boundaries. Matching wall-clock event times alone may produce different sampling at different render rates.

## Contacts and lifecycle

`event.tick` identifies the tick. A new pair emits `ContactPhase::Enter`, a continuing pair emits `Stay`, and a missing pair emits `Exit` with its last known geometry. Disabling or removing an entity therefore generates an exit on the next tick. Reordering scene entities preserves identity. Avoid assigning a removed object's ID to a new body while its previous contact is active.

Sensors use this same callback. Test `event.contact.sensor` to identify them. Changing a mask to reject a pair produces an exit on the next step. Changing an overlapping pair between solid and sensor behavior emits an exit with the old status followed by an enter with the new status on that step. `runtime.contactCount()` counts all reported pairs, and `runtime.sensorCount()` counts the sensor subset.

The runtime reports each observed pair once per tick, even if it crosses a volume repeatedly. A complete pass through a sensor during a continuous tick emits an enter on that tick and an exit on the next tick with no observation. An overlap extending into the following tick may first produce a stay. Use `runtime.physics.overlaps(scene, id)` for the instantaneous pose or `runtime.physics.contactsFor(scene, id)` for the latest tick. Both accept an optional `QueryFilter`. Automatic static-static events are skipped. Discrete steps can miss brief crossings.

Contact callbacks process the completed physics result. Changes to scene entities made in those callbacks first affect collision detection on the next tick. Do not retain references to ticks, input snapshots or events. Keep the callback bindings and `runtime.physics` intact while callbacks run. Use `runtime.physics.raycast` for read-only spatial queries, and see [native physics](native-physics.md) for collider behavior and limits.

`runtime.reset()` clears input, elapsed time, fractional time and contact history. It preserves callback bindings and leaves the scene untouched. For a rewind, restore the scene separately. Recursive calls to `step`, `advance` or `reset` from a callback throw `std::logic_error`. Callback exceptions propagate, and preceding scene edits are retained.

Run `ctest --test-dir build -C Release -R runtime --output-on-failure` to check action latching, callback order, contact changes, reset, tick timing and replay.
