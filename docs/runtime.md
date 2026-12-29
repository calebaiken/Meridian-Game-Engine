# Native runtime

`meridian::Runtime` connects host logic to fixed physics ticks. It needs no window, graphics device, audio device or platform input API. The host owns the scene and maps device events or recorded input to named actions. Use one runtime for each active scene.

## Attach a host

Include [runtime.hpp](../engine/runtime.hpp) and link the `meridian` target. A standalone C++20 host using only the CPU update loop can compile `engine/runtime.cpp`, `engine/scene.cpp`, `engine/physics.cpp` and `engine/dynamics.cpp` with the repository root on the include path.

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
            if (event.phase == meridian::ContactPhase::Enter)
                std::cout << "Contact " << event.contact.a << " / " << event.contact.b << '\n';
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
2. `Physics::step` advances the scene once. The runtime records the completed tick and simulated time.
3. `onContact` receives each changed or sustained contact pair in ascending ID-pair order.
4. `afterStep` sees the updated scene and current contacts.

`tick.index` is zero-based. `tick.time` is the tick's starting time and `tick.dt` its duration in seconds. Both callbacks receive the same values. `runtime.ticks()` and `runtime.time()` count completed work. A change to `scene.physics.hz` inside a callback applies to the next tick.

`runtime.advance(scene, seconds)` returns the number of ticks run. It retains fractional time and accepts up to 0.25 seconds per frame. A long stall drops excess wall time. For headless execution or replay, use `runtime.step(scene)` once per desired tick. A manual tick leaves accumulated frame time untouched.

## Actions

Call `input.set(name, down)` on each transition. Sending the same state repeatedly is safe. Query `tick.input.held(name)`, `pressed(name)` and `released(name)` inside callbacks. Names are case-sensitive, and unknown actions return false.

If a press and release both arrive before a physics tick, their two edge flags survive together with the final held state. Repeated transitions of the same type coalesce. A catch-up frame consumes pending edges on its first tick only. Input submitted inside callbacks waits until the following tick. Outside callbacks, the input queries show pending state. Call `runtime.input.releaseAll()` on focus loss.

For repeatable runs, deliver recorded actions at the same tick boundaries. Matching wall-clock event times alone may produce different sampling at different render rates.

## Contacts and lifecycle

`event.tick` identifies the tick. A new pair emits `ContactPhase::Enter`, a continuing pair emits `Stay`, and a missing pair emits `Exit` with its last known geometry. Disabling or removing an entity therefore generates an exit on the next tick. Reordering scene entities preserves identity. Avoid assigning a removed object's ID to a new body while its previous contact is active.

Contact callbacks process the completed physics result. Changes to scene entities made in those callbacks first affect collision detection on the next tick. Do not retain references to ticks, input snapshots or events. Keep the callback bindings and `runtime.physics` intact while callbacks run. Use `runtime.physics.raycast` for read-only spatial queries, and see [native physics](native-physics.md) for collider behavior and limits.

`runtime.reset()` clears input, elapsed time, fractional time and contact history. It preserves callback bindings and leaves the scene untouched. For a rewind, restore the scene separately. Recursive calls to `step`, `advance` or `reset` from a callback throw `std::logic_error`. Callback exceptions propagate, and preceding scene edits are retained.

Run `ctest --test-dir build -C Release -R runtime --output-on-failure` to check action latching, callback order, contact changes, reset, tick timing and replay.
