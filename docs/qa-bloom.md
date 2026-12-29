# Independent linear bloom checks

**Pass on December 29, 2026.** D3D11 hardware and WARP each passed 123 assertions. The maximum error in the uniform color probes was one code. All 16,384 spatial probes per driver stayed within the packed reference envelope. The peak difference from an ideal full-precision stripe was two codes. Both runs exited successfully.

The [captured output](evidence/graphics/20261229-072512/console.txt) identifies the two drivers and reports their measured red profiles. The [input manifest](evidence/graphics/20261229-072512/inputs.csv) records `test-qa-bloom.exe` with SHA-256 `C004B9785B1C34CB4509FB580FC0B50A8DD22D693055114EB2E6CC1B87FE31BB`. The 07:25 UTC retest produced identical console output for each driver.

## Threshold and composition

The [independent suite](../tests/qa-bloom.cpp) uses a uniform emissive panel. For scene-linear color `C` with peak component `p > 0`, a unit-gain pyramid must return `C × max(0, p − threshold) / p`. The expected display value first adds that result times the bloom amount to the scene color, then applies exposure and the selected display transform.

With a threshold of one, peaks of 0.5 and one produced the same pixels with bloom disabled or enabled at exposure four. At exposure 0.125 a peak of two with bloom amount 1.5 gave a scene peak of 3.5 before exposure. Cycling red, green and blue through the brightest component checks the use of the peak and preservation of hue in Realistic, Cinematic, Clean and Cartoon. Pixel16, Pixel32 and all Flat views bypassed bloom with zero reported bytes and passes.

## Spatial reference

An eight-pixel red stripe on a black receiver is constant along the vertical axis. Its 64-pixel horizontal profile reduces by exact pair averages. At each expansion the left child receives the adjacent coarse values with weights `3/8, 4/8, 1/8`. The right child uses the reverse. Each result contributes 68% alongside 32% from the stored finer level. Bilinear reconstruction adds the final 3/4 and 1/4 weights.

Three scalar calculations give the ideal profile and upper and lower bounds from adjacent representable R11 values at each storage step. The display comparison permits one further code at either bound. The stripe moves from columns 24–31 to the left edge, then to the right edge and back. The original pixels must return exactly. Picking must still distinguish the source from the halo.

## Allocation limits

For each level, both dimensions divide by two and round up. The chain stops at 1 × 1 or six levels. The expected totals are four bytes per intermediate pixel and `2 × levels − 1` passes. Nine target sizes include odd extents and single-pixel axes. At 259 × 131 the measured payload was 45,996 bytes and 11 passes. At 1 × 1 it was four bytes and one pass. Disabling bloom restored the original frame and zero bloom statistics. These figures cover logical target storage and exclude driver overhead.

Run both commands from the workspace root after building Release. A hardware pass requires the first command to identify hardware explicitly.

```powershell
.\build\out\Release\test-qa-bloom.exe
.\build\out\Release\test-qa-bloom.exe --warp
```

The spatial oracle covers the specified one-dimensional pattern. It does not quantify the full two-dimensional response of subpixel emitters or certify performance on other GPUs.
