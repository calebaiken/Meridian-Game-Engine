# Face taper verification

The [modeling guide](modeling.md) defines the edit. These checks use self-contained measurements and small synthetic meshes.

## What survives a shape edit

For the unit box with +Y scaled to 50%, the upper corners have X and Z components ±0.25. The lower corners stay at ±0.5. The heights are unchanged. Integrating the square cross section gives a volume of (1 + 0.5 + 0.25) / 3 = 7/12. The 12 triangles must agree at the 8 shared positions, with distinct UV and normal data at face seams.

[Newton's tests](../tests/box.cpp) cover generated faces, tangents, outline corners and ray hits. The outline and mesh share one corner calculation. [Kepler's independent test](../tests/qa-box.cpp) checks 48 meshes and 115,276 ray pairs, including 36,864 exact integer rays at three magnitudes. The 30,500 hits in that reference set include 629 starts on a boundary. Its allocation counter observed zero ordinary allocations in the measured ray loop.

Early tests exposed two ways a plane comparison could fail. Re-centering before intersection could lose the small offset that distinguishes a grazing miss. Two distinct crossing times could also round to the same double. The [local picker](../engine/box.cpp) now compares the original unshifted plane terms and resolves close cases with the residuals of sums and products. Thirty-eight targeted witnesses keep the exact expected face or miss. The algorithm assumes precise floating-point evaluation and gradual underflow for subnormal inputs. The renderer and world-to-local transform still use single precision.

## Rasterization and picking

[Vega's GPU suite](../tests/qa-taper-render.cpp) compares the rendered masks to independently projected convex outlines. The native runs used AMD Radeon Graphics and Microsoft WARP. Each passed 587 checks over 172 frames with 1,145,649 coverage samples and 122 ID probes. Samples on a boundary are tallied separately. Additional probes check side lighting, depth order, shadows, per-selection preview and recovery on the following draw.

Fifteen boxes with five distinct effective shapes took five draw calls and five first-frame loads. Warm draws needed zero loads. After expiry the five loads returned. A 122-edit sequence reached 175,208 bytes of reported mesh payload. This excludes driver overhead. The same test checks that every full-scale choice reuses the default mesh and two distinct stored scales retain their own geometry.

## Editing and playback

[Mae's editor suite](../tests/qa-taper-editor.cpp) checks three camera views, rotated and scaled boxes, an occluder, selection changes, two-stage cancellation, the history stack and an independent saved file. The [native editor suite](../tests/editor.cpp) additionally checks that a PNG export of an unapplied draft matches the authored scene and that the viewport returns to the draft. These tests inject ImGui input through the Windows WARP harness.

[Orion's CLI test](../tests/box.ps1) writes six face variants and checks compact saves in all three dimensions. It measures 240 image locations, verifies explicit and relocated player snapshots, rejects malformed input and repeats a physics step with the same primitive collider. The two bodies came to rest at identical coordinates with identical velocities. The visible mesh is the only geometry affected by this operation.

## Repeat on Windows

```powershell
ctest --test-dir build -C Release -R 'box|taper|^editor$|^qa-workbench$' --output-on-failure -V
.\build\out\Release\test-qa-taper-render.exe --warp
.\build\out\Release\test-qa-taper-render.exe --hardware
```

Choose `--amd` for an explicit AMD device check. The [native results](evidence/0.9.0/checks.txt) and [packaged CLI checks](evidence/0.9.0/box.txt) record this release. Real mouse hardware, stylus pressure and live monitor switching were outside these tests.
