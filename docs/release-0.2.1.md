# Meridian 0.2.1

Built for Windows x64 on December 29, 2026. This update to [0.2.0](verification.md) introduces [local field sources](fields.md) for 2D, 2.5D and 3D projects. It opens on a blank scene.

## Authoring

Use the [field inspector](workbench.md) to add an inverse-square, radial, directional or vortex source. A negative radial or inverse-square strength gives a fictional repulsor. The onset can travel at a chosen speed and rise smoothly. Each field has a target mask and an acceleration limit. Sources have individual IDs and optional activation delays. The editor displays influence guides independently from the exported image. Planar modes preserve authored Z coordinates while using XY for physics.

C++ callers can sample the effect without advancing the solver. The [command line](automation.md#local-field-sources) exposes the same parameters and reports the first acceleration clamp independently of any collision limits. Existing scenes default to no sources. The writer omits the empty array for legacy readers. A scene with authored fields requires 0.2.1 or later.

## Portable files

| File | Bytes |
| --- | ---: |
| Meridian.exe | 2,032,128 |
| meridian-cli.exe | 4,608 |
| Three license notices | 3,225 |
| Total installed | 2,039,961 |
| Meridian-0.2.1-win64.zip | 1,041,496 |

The installed files grew by 54,784 bytes relative to 0.2.0. These figures exclude the user's project, OS components, build products, test recordings and the separate office. The zip SHA-256 is `439ff358b1b06e00b8a9004b4a86a43fc918ecccae44e9b08b425a3bfd75c7be`.

## Reproduction and limits

- The [release run](evidence/0.2.1/ctest.txt) passed 29 tests with no skips after compiling the final viewport change. The [portable command-line run](evidence/0.2.1/cli.txt) checked 301 assertions in 56 processes. The executable and launcher hashes identify the pair.
- [Independent field QA](qa-fields.md) retains the initial three incorrect test expectations and the controlled comparisons that corrected them. All 747 revised deterministic checks passed. In the circular-orbit fixture, peak position error was approximately 17.25 mm at 160 Hz. That error is specific to the fixture.
- [Editor QA](qa-workbench.md) covers interactions and visual checks. Physical display transitions, native IME composition, long-running editing sessions and a general performance comparison with other engines remain outside the verified scope.

Fields provide a designer-controlled motion model. Delayed activation is a local timing rule. No relativistic field equations are solved. Sampling at body centers once per fixed tick can miss a fast transit through a small volume.
