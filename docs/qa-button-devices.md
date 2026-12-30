# Independent keyboard and controller review

**The Windows development build passed 199,032 independent assertions.** The 2026-12-30 central CTest run at 03:34 UTC completed this [native test](../tests/qa-button-devices.cpp) in 0.32 seconds. All 59 control names, 44 paired-key orders, 32 replacement cases and 65,536 atomic controller transitions matched. The retry limit held through the final representable millisecond.

The test passes synthetic Windows key parameters and a local controller reader to [ButtonDevices](../engine/button_devices.hpp). Every poll receives that reader explicitly. The test uses an empty scene, a fixed tick and a supplied clock. It sends no operating-system input and needs no physical controller.

The source matched its pre-build SHA-256. The following hashes identify the source, executable and combined test log checked after the run.

| Record | SHA-256 |
| --- | --- |
| `tests/qa-button-devices.cpp` | `869109b0bb2da00ead034b65d3810a0379e14af9492763d30f5885cd6a5bac52` |
| `test-qa-button-devices.exe` | `03c2d77ab19801b097b69f3a55f8a10f19f8acf474e25d4f6888380030aa83fc` |
| Central bindings log | `6995ae0eeba83795efd701f2ecd71869ef144a96950b7803c3ad688fc9526f86` |

## Keyboard and focus

The test assigns a unique action to each of the 47 keyboard and 12 controller names in the [input map review](qa-input-map.md). Each transition is checked against the held, pressed and released flags for the whole table, so an unintended second binding also fails.

- A repeated keydown must be consumed without producing another press. After a focus reset, a repeat and the eventual keyup must produce neither edge.
- Shift uses its scan code. Ctrl, Alt, Enter and the navigation arrows use the extended-key flag. The test mixes generic and explicit left or right modifier codes, plus extended and keypad forms of Enter and the four arrows.
- The test exercises 44 press and release orders. It also holds both sides of all eight logical keys simultaneously. A duplicate release on one side must leave the other side active.
- An invalid remap while a controller button is down must preserve the previous configuration, its selected slot and the pending press. A successful keyboard-only configuration must stop all controller polling.

## Controller sampling

A controller sample changes every button atomically. The test covers the 256 possible states of the four face buttons and four D-pad directions. It visits all 65,536 ordered pairs, including unchanged states and combinations that a particular physical pad may never report. Five overlapping actions independently monitor the face buttons, directions, horizontal directions, a mixed subset and all eight buttons together.

For each transition the expected presses are actions newly present in the second state. The expected releases are actions present only in the first state. A separate set calculation checked this reference for all 65,536 pairs. Exactly 6,050 pairs exchange every held button while keeping the combined action active. Each button can be absent, present only before, or present only after. Excluding empty endpoints gives 3⁸ − 2 × 2⁸ + 1 = 6,050.

## Device changes and polling

| Condition | Required behavior |
| --- | --- |
| No controller bindings | Make zero calls to the reader, including after a device-change notification. |
| No controller found | Probe slots in numerical order once, wait at 999 ms and retry at exactly 1,000 ms. |
| Several controllers present | Retain the first acquired slot while it remains available, even when a lower slot connects. |
| Initial acquisition or focus regain | Ignore each held button until it returns to neutral. Allow a fresh button on the same device immediately. |
| Active controller removed | Cancel its held alternatives silently. A keyboard hold and unrelated script input must survive, including pending edges. |
| Replacement already available | Probe only the other slots in order on the same poll. Check all four previous slots against all eight subsets of the other three. |
| Device-change notification | Wake disconnected polling immediately. Keep a live controller and its holds unchanged. |

The first implementation added 1,000 to the last poll timestamp. Near the largest unsigned 64-bit value this could wrap and trigger an early scan. The revised code measures elapsed time. Two monotonic traces exercise a disconnected search and a controller removal through the last representable millisecond.

## Reproduction and limits

Run `build\out\Release\test-qa-button-devices.exe` after the central build. This test covers conversion of supplied parameters, tick boundaries and slot selection. Actual keyboard layouts, driver enumeration, physical hotplug, focus delivery and end-to-end player behavior require separate host checks.
