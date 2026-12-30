# Independent digital input review

**The Windows development build passed 25,643 independent assertions.** The 2026-12-30 central CTest run at 03:34 UTC completed this [native test](../tests/qa-input-map.cpp) in 0.44 seconds. All 59 control names, 3,200 ordered event pairs and three 39-tick replays matched. Both entry points rejected all 48 invalid layouts while preserving active holds. The fixture uses synthetic digital events and an empty scene. See the [device adapter review](qa-button-devices.md) for the separate keyboard and controller checks.

An independent calculation using sets of active controls verified the expected values before compilation. The test source matched its pre-build SHA-256. The following hashes identify the source, executable and combined test log checked after the run.

| Record | SHA-256 |
| --- | --- |
| `tests/qa-input-map.cpp` | `878766f8298c389c61299cba0482374dab9c37ab06774cdb2eda36e5dde7643f` |
| `test-qa-input-map.exe` | `6243e631aed98999b6cccd2e5cb9467d5cf62961ff29314f0ddac5dc01b32864` |
| Central bindings log | `6995ae0eeba83795efd701f2ecd71869ef144a96950b7803c3ad688fc9526f86` |

## Action edges

The fixture deliberately mixes uppercase, lowercase and Unicode action names. Layout order, action IDs and the order of the following reference masks differ.

| Action | Output bit value | Physical sources |
| --- | ---: | --- |
| `Gate` | 1 | A, B, PadA, PadB |
| `gate` | 2 | C, PadA |
| `Δ` | 4 | B, PadB |
| `Scope` | 8 | PadB |
| `Script` | 16 | Direct host input only |

For every subset of five held buttons, the test delivers each ordered pair of ten possible down or up events. This gives 32 × 10 × 10 = 3,200 trials. For action sets A, B and C before, between and after the events, the expected held set is C. The pressed set is the union of B minus A and C minus B. The released set is the union of A minus B and B minus C.

An independent enumeration found 1,750 trials with no edge, 818 with a press, 818 with a release and 138 where a single action gets both edges. These counts overlap. Input must match after each event, in both fixed-tick callbacks and after consumption. One held alternative keeps the action active when a different source releases.

## Replay and focus

The second reference is a fixed, independently checked table of 48 events in 16 groups. It covers 39 ticks at 64 Hz. Each group delivers its events before the same tick under three schedules. The first uses manual steps, the second batches ticks, and the third splits off one quarter of a tick before each batch. Only the first tick of a group may receive pending edges.

For example, start with B and PadB held. Releasing the controller leaves `Gate` and `Δ` down through the keyboard while `Scope` releases. A tap may produce both edge flags while ending up released. A down, up, down sequence may produce both flags while ending up held.

Focus reset must clear held actions, unconsumed taps and host-only input without generating a release. If reset occurs during a callback, both callbacks must still see the original tick snapshot. Later events must reach the next tick. A runtime reset attempted inside that callback must still be rejected. Successful remapping is followed by a paired reset between ticks.

## Layout boundaries

- Check all 59 supported names individually, including string views that end before a terminating byte. Unknown, mistyped and unbound controls must have no effect.
- Send every press and release twice through 128 actions sharing eight controls each. Require a single initial press and a single final release per action.
- Keep distinct UTF-8 spellings and leading or trailing spaces intact. Editing the original definitions after configuration must leave the active map unchanged.
- Require both validation and configuration to reject 48 malformed layouts. The cases include duplicate and out-of-range IDs, invalid bindings, capacity overflow, malformed UTF-8, blank names, invisible controls and the 65-byte boundary. After each failure, releasing one of two held keys must leave the other hold and existing pending edges intact.

### Unicode source review

The initial scan let an isolated combining grapheme joiner (U+034F) count as visible and allowed format controls such as U+180E and plane-14 tags. The corrected [input map](../engine/input_map.cpp) requires a visible companion for U+034F and rejects the latter controls even beside letters.

I compared the revised source ranges with the locally installed Unicode 16.0.0 character database. All 65 control characters, 170 format characters and both line and paragraph separators were accounted for. The two intentional format exceptions are U+200C and U+200D in otherwise visible text. All 17 space separators require a visible companion. This static check covers the listed character classes. It cannot establish how every font draws an accepted name.

## Reproduction and limits

Run `build\out\Release\test-qa-input-map.exe` after the central Release build. This suite checks the native map and fixed-tick interface. It does not poll physical devices or exercise operating-system focus events, controller discovery, the editor, the player or scene serialization. A controller disconnect is represented by releasing its held button inputs. Event order and tick assignment must stay fixed during replay.
