# Independent sprite sheet checks

**Passed on D3D11 hardware and WARP on December 29, 2026.** Each driver passed 5,334 assertions across all 16 groups in the [native suite](../tests/qa-sprites.cpp). The [08:56 UTC run](evidence/graphics/20261229-085607/console.txt) used the [recorded development candidate](evidence/graphics/20261229-085607/inputs.csv). The tested executable’s SHA-256 was `DA2ABC43C43BA1580F4331705D65DC552B8A0F316319250673CDC54640C0F9D3`. All images were temporary numerical calibration patterns.

The [run summary](evidence/graphics/20261229-085607/README.md) links both captures. All 50 recorded hashes remained stable during the retest. A subsequent check at 09:00 UTC found a later edit to `CMakeLists.txt`. The tested executable, library and engine source still matched the retest manifest at that check.

| Measurement per driver | Observed |
| --- | --- |
| Playback with rational times | 4,632 samples passed. Tick 3,480 gave exactly 29 seconds. |
| Before, at and after boundaries | Zero mismatches at 2,175 sequential and 1,164 transformed samples |
| Filtering and cell isolation | No incorrect pixels among 113,922 checked. No wrong corner IDs. |
| Flat layers | Three draws, center ID 2,147,483,647 and RGB (187, 188, 0) |
| Batch reuse | 64 instances in one draw with 6,144 uploaded bytes, including after a seek and a clip edit |
| Material controls | Red values 202 and 8 for front and tangent normals, 0 and 196 for blocked and open ambient light |
| Motion export | 14 H.264 frames at 24 fps. Peak error was one code for preview RGB and two codes for decoded luma across 350 positions. |

## Initial failures

The [first executable](evidence/graphics/20261229-085315/inputs.csv) reproduced [two failing cases](evidence/graphics/20261229-085315/console.txt) on each driver. Its SHA-256 was `414F3DAAFF09B3B081190E121C586361B6FF9782105362687360417E50635160`. The acceptance bounds below were set before this run.

1. The Flat pass submitted entities in scene order but still used a depth buffer. A red plane at Z = −1 blocked the later translucent sprite at Z = +2. The renderer now omits the depth target in Flat. The fixture and assertion stayed the same, with extra logging for draw count, pick ID and center RGB.
2. The original movie reference incorrectly assumed constant velocity. [Transform keys](animation.md) ease between endpoints. The center goes from 44 to 236 pixels over 24 frames with zero endpoint velocities, so its exact X coordinate at frame `i` is `44 + i²(36 − i)/36`. The corrected test compares pixel centers with the projected rectangle in integer units of 1/36 pixel. All 350 screen positions, the 48-pixel square and the original RGB, luma and timestamp limits stayed fixed.

An independent rational Bézier calculation with control points 44, 44, 236, 236 reproduced [all nine reported peak errors](evidence/graphics/20261229-085315/expectation.csv). It found six misclassified pixels on each of frames 2 through 10, or 54 of 350. For the five remaining frames the log establishes only that the error was at most three codes. The sprite clock and cell schedule stayed unchanged between runs. Other renderer and shader changes landed between the two builds, so this comparison does not isolate the runtime cost of the Flat correction.

## Timing and validation

- A three-column, two-row clip has an eight-tick schedule. A fixed table gives cells 4, 4, 1, 1, 1, 4, 0, 0 and distinguishes the repeated visits to cell 4. Playback uses integer arithmetic in units of 1/64 second for forward, reverse, slow, paused, offset, loop and hold cases. Negative times and offsets must obey the same rule.
- Sequential clips use the rounded double value of `k / fps` as the start of tick `k`. The adjacent representable value below the boundary belongs to the previous tick. Test both signs and rates including 24 fps at tick 5. Check exactly representable samples near ±2⁴⁰ seconds. A 4,096-frame clip with one million ticks per frame must survive the signed 32-bit boundary without truncation.
- A one-second offset at 24 fps places tick `k` at scene time `(k − 24) / (24 × speed)`. For negative speed the exact boundary and its left neighbor both belong to tick `k`. Its right neighbor belongs to tick `k − 1`. This includes reverse playback at 17/24 seconds. The suite also uses known integer residues modulo six for ±2⁶⁰ and the largest finite positive and negative double values.
- Frame, cell and grid indices must match exactly. Normalized top-left row-major UV bounds must agree within 0.000001, including independent horizontal and vertical flips.
- Reject invalid IDs, missing references, duplicate clips, bad UTF-8 and control characters, invalid clock inputs, bad grid sizes, out-of-range cells, noninteger fields and counts above the clip and scene limits. Accept the declared endpoints. Check an old scene with no sprite controls, edits under an existing clip ID and a scene round trip.

## Rendered output

- Place opaque red beside transparent cyan in a 27 × 14 atlas of six 9 × 7 cells. Check every covered pixel during magnification and minification. Also check single-texel cells and all four corners of a 256 × 256 grid. No neighboring color may enter the image. A transparent region must preserve the lower object's pick ID.
- Check distinct colors and a transparent quadrant for all four flip combinations. Clean must interpolate an interior transition in linear light. Pixel16 and Pixel32 must return the exact primary color on each side. Interior linear and alpha-over probes allow three display codes per channel for interpolation and intermediate target precision.
- A material scale must repeat within the chosen cell. Exercise alpha masking, albedo, emission, normals and packed material channels. Reject a nondivisible image with a renderer warning for the base sprite or any supplied map, then recover on a valid draw.
- Verify Flat insertion order independently of Z, masked and partial-alpha picking, outlines and group IDs. Adjacent instances sharing a sheet must occupy a single draw at 96 uploaded bytes per instance across different frames and flips. Reordering across an intervening surface must preserve the visible result.
- Project a rotated sprite using an analytical perspective camera. Compare the computed quadrant positions with readback and picks.

## Movie

At 24 fps a moving grayscale rectangle changes cells according to a fixed list of integer frame indices. Render 14 frames and decode the resulting H.264 file. Check preview RGB within three codes, interior and exterior decoded limited-range luma within twelve codes, timestamps within 0.1 ms and exact frame count. Duplicate frames in the authored clip are intentional. Frame 5 must display its own cell even when a single-precision time would round down.

The device runs cover D3D11 hardware and WARP separately. The movie exercises native rendering, sampling and encoding with generated input. It cannot establish interactive editor behavior, other encoders or playback over a long production sequence.

## Reproduce

With the intended Release candidate built, run both commands from the project root.

```powershell
.\build\out\Release\test-qa-sprites.exe
.\build\out\Release\test-qa-sprites.exe --warp
```
