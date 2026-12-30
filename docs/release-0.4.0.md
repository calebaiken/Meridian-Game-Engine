# Meridian 0.4.0

The editor can now export a scene to its own Windows folder. Open **File > Portable project…**, choose a new folder and select **Simulation** or **Sequence**. Launch the included [player](player.md) from the exported folder. A simulation advances fixed-step physics. A sequence follows the recorded camera and object transforms. Both can play timed audio.

The [packager](package.md) reads the current scene, validates the linked files and copies only its dependencies. The original project stays in place. The [automation commands](automation.md) support the same export from disk and the player can capture a PNG at a precise tick or sequence time.

## Footprint

| Windows x64 Release component | Bytes |
| --- | ---: |
| Editor | 2,238,464 |
| Standalone player | 1,204,224 |
| CLI launcher | 4,608 |
| Three license notices | 3,225 |
| Installed total | 3,450,521 |
| Meridian-0.4.0-win64.zip | 1,727,739 |

The editor grew by 101,888 bytes over [0.3.0](release-0.3.0.md). The rest of the increase is the standalone player. An exported project omits the editor, its interface library and the CLI. Project media, the development build, Windows libraries and the local office are outside the installed total. The [archive receipt](evidence/0.4.0/verified.json) records the SHA-256 digest and startup image dimensions.

## Verification on 30 December 2026

- All [39 Release tests](evidence/0.4.0/ctest.txt) passed without skips. After extracting the ZIP into a Unicode folder, all six files matched the stage before and after testing. The [CLI](evidence/0.4.0/cli.txt) passed 383 checks in 73 calls and the [player](evidence/0.4.0/player.txt) passed 118 checks in 25 launches. The two 1,422 × 853 native editor startup images matched byte for byte.
- The [editor](qa-workbench.md) passed 358 ordinary checks, 442 in capture mode and 976 independent checks. Review of 28 captures covered both player modes, long paths, retry and result visibility. A failed early capture exposed a Unicode reporting error and an overly long temporary path. The revised packager passed with parents of 181 and 230 UTF-16 units. It accepted a 259-unit license path and refused 260 before copying.
- The [native test excerpts](evidence/0.4.0/checks.txt) record 351 package checks and 526 independent assertions. All 43 negative export cases preserved their test inventory. A separate `test-package.exe --interference` run repeated the baseline with 17 extra checks. Adding or editing a staged file prevented publication and preserved the outside edit.
- The two playback suites passed 209 and 1,539 checks. Mixed 24/48 Hz and 24/120 Hz updates reached the same frame boundary. A 24 Hz recovery error in the first [transport tests](qa-player.md) prompted a compensated clock correction. All 3,127 checks passed on retest. A hidden software-rendered Win32 player exercised both modes through synthetic window events.

These tests cover timing, media decoding, Windows graphics, packaging and automated interaction. They leave audible synchronization on physical hardware, sustained frame rates, physical controls and general-purpose scripting open.
