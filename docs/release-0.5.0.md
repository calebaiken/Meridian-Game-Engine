# Meridian 0.5.0

**File > Input actions…** opens the [action editor](actions.md). An action can respond to several keys and controller buttons. Select a dynamic body to set acceleration while held, or a velocity change on press or release. A rename preserves references. The editor, standalone player and command line all use the same fixed-tick runtime.

For a repeatable test, supply [an input trace](input-trace.md) to `meridian-cli step` or `MeridianPlayer --ticks N --snapshot NEW.png`. The CLI returns structured results a person or another program can inspect. No agent or online account is built into the application.

## Windows x64 portable build

| Component | Bytes |
| --- | ---: |
| Editor | 2,397,184 |
| Player | 1,316,352 |
| Command launcher | 4,608 |
| License notices | 3,225 |
| Installed total | 3,721,369 |
| ZIP | 1,851,566 |

The complete installation grew by 270,848 bytes from [0.4.0](release-0.4.0.md). The [archive receipt](evidence/0.5.0/verified.json) includes its digest. Six extracted files matched staging before and after the tests. The launched editor's 1,422 × 853 back buffer matched the build byte for byte.

## Checks on 30 December 2026

- [All 47 Release tests](evidence/0.5.0/ctest.txt) passed with zero skips. A second pass from a Unicode extraction path covered [383 CLI checks](evidence/0.5.0/cli.txt), [118 player checks](evidence/0.5.0/player.txt) and [260 replay checks](evidence/0.5.0/actions.txt) in 148 total process invocations.
- The [editor](qa-workbench.md) passed 390 ordinary checks and 489 in capture mode. Its independent suite passed 1,039. Five new views in the 33-image capture set cover action editing and response values at different scales.
- The [first replay comparison](qa-actions.md) rejected a position differing from the rational value by 0.0000002384 m after three floating-point substeps. The fixture now permits at most 0.000001 m absolute XY error. Velocities, IDs, saved and returned coordinates and corresponding WARP frames must still agree exactly.
- [Native results](evidence/0.5.0/checks.txt) cover 47 keyboard tokens, 12 controller buttons, simultaneous binding changes, focus cancellation and disconnection. [Controller QA](qa-button-devices.md) used a deterministic substitute for the device reader. Keyboard messages went only to a hidden player window. Physical controllers, controller driver latency and sustained interactive rendering were not measured.
- On this shared machine the response pass alone took a median of 0.894 ms for 8,192 bodies with one active response each. Dispatch of 16,384 recorded events over 65,536 ticks took 3.4944 ms per pass. These measurements exclude rendering and general physics. They cannot predict frame rate.
