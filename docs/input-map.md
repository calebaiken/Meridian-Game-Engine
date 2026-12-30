# Digital input actions

An action gives a name to a group of digital controls. One action can use both keyboard and gamepad buttons. A button can also feed several actions. The [fixed-step runtime](runtime.md) exposes the result through `held`, `pressed` and `released`.

## Configure a map

```cpp
#include "engine/input_map.hpp"
#include "engine/runtime.hpp"

using namespace meridian;

Runtime runtime;
InputMap mapping;
mapping.configure({
    {1, "Primary",   {"Space", "PadA"}},
    {2, "Secondary", {"PadA"}},
    {3, "Script cue", {}}
});
mapping.reset(runtime.input);

// Host events before the next fixed tick
mapping.set(runtime.input, "Space", true);
mapping.set(runtime.input, "PadA", true);
runtime.input.set("Script cue", true);
```

Pair each `InputMap` with one `ActionInput`. Keep the map alive across events and ticks. The host delivers events on the runtime thread. `bound("Space")` asks whether the current layout uses that button. A name with an empty binding list is available to scripts through `runtime.input.set`. Use one writer for each action name. A script and a button writing directly to the same name can overwrite each other's state.

## How edges work

A button going down presses an action only if none of that action's other buttons are held. The last button going up releases it. Repeated down or up messages are harmless. In the example above, advancing one tick per event produces these snapshots.

| Event | Primary | Secondary |
| --- | --- | --- |
| Space down | Pressed and held | Idle |
| PadA down | Held | Pressed and held |
| Space up | Held | Held |
| PadA up | Released | Released |
| No event | Idle | Idle |

A tap between ticks sets both edge flags and leaves the held flag off. A down, up, down sequence sets both edges and leaves the held flag on. A partial simulation step preserves pending events. During catch-up, only the first tick consumes the pending edges. Events submitted inside a callback take effect on the next tick. For an input replay, preserve event order and the fixed tick at which each event was submitted.

## Available buttons

`supportedBindings()` returns a read-only span of 59 case-sensitive tokens with program lifetime.

| Group | Tokens |
| --- | --- |
| Logical letters | `A` through `Z` |
| Top-row digits | `0` through `9` |
| Navigation | `Space`, `Left`, `Right`, `Up`, `Down`, `Enter`, `Tab`, `Backspace` |
| Modifiers | `Shift`, `Ctrl`, `Alt` |
| Gamepad face | `PadA`, `PadB`, `PadX`, `PadY` |
| Gamepad directions | `PadUp`, `PadDown`, `PadLeft`, `PadRight` |
| Other gamepad buttons | `PadLB`, `PadRB`, `PadStart`, `PadBack` |

The host translates its device events to these logical tokens. If two physical keys share one token, such as the two Shift keys, the host combines their states first. Unknown and unbound events have no effect. The map handles digital transitions only. Device polling, controller selection, analog axes and platform shortcuts belong to the host.

## Controller loss

For a normal button release, call `mapping.set(runtime.input, "PadA", false)`. For a controller that disappears, call `cancel` for each of its held tokens. This prevents a disconnected controller from firing a release response.

```cpp
// Using the example above, Space and PadA are both held.
mapping.cancel(runtime.input, "PadA");
// Primary is still held by Space. Secondary is idle. Script cue is unchanged.
```

If another binding keeps an action down, its held state and pending edges survive. Canceling the final held binding clears that action and both of its pending edges. This includes earlier edges waiting on the same action in the current tick interval. Canceling a button already up leaves a completed tap intact. Repeating a cancellation is harmless. During a tick callback the current snapshot stays fixed and cancellation affects the next tick.

## Focus, restart and edits

Use `mapping.reset(runtime.input)` for focus loss or a silent pause. This clears remembered buttons, held actions and queued edges, including direct script input, without generating releases. Inside a callback the current tick stays frozen. Its pending state is cleared. The next button event can press the action again. Send fresh logical button states when resuming if the host should restore physical holds.

`runtime.input.releaseAll()` queues releases for direct action input. It leaves the map's button history intact. For a mapped action that should receive a normal release, send the up events through `mapping.set`. Pair a runtime restart with a map reset before delivering new input.

To edit a layout between ticks, first call `mapping.configure(newActions)`, then `mapping.reset(runtime.input)`. Configuration owns a snapshot and starts with every physical button up. A rejected configuration preserves the prior layout and holds. Delaying reset until configuration succeeds keeps those holds on a failed edit.

## Validation and cost

`validateActions(actions)` and `configure(actions)` throw `std::runtime_error` for malformed layouts. An empty layout is valid.

| Field | Rule |
| --- | --- |
| Actions | Up to 128 |
| ID | Unique integer from 1 through 2,147,483,647 |
| Name | Unique, nonblank, printable UTF-8 up to 64 bytes |
| Bindings per action | Zero through eight distinct catalog tokens |

Names use exact byte equality. Case and spaces around a visible name are preserved. Validation rejects malformed UTF-8, C0/C1 controls, DEL, line and paragraph separators, noncharacters and Unicode 16 format controls except joining characters within visible text. Whitespace, fillers, joiners and variation selectors alone do not make a name. Validation does not perform Unicode normalization or check installed font coverage.

The map stores a 64-bit button mask per bound action and a compact list of targets for each token. The maximum layout uses 1,024 one-byte target indices. Dispatch visits only the targets of the changed button. The first press of a new action name can allocate its state in `ActionInput`. Warm button events, cancellations and silent resets reuse that storage.

`tests/input-map.cpp` exercises the catalog, rejected edits, alternative buttons, shared buttons, fixed ticks, cancellation, moving a map with active holds, callback resets and a maximum-layout ordinary allocation counter after warm-up. Those inputs are synthetic. A device integration test must separately verify host key translation, controller polling and focus changes.
