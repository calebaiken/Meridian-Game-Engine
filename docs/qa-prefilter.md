# Independent GGX bake checks

**Pass on December 29, 2026.** All 499 assertions passed across five groups. The maximum dipole error was 0.5014% of the input slope, edge mismatch was 0.5519%, and relative source power drift was `6.86e−9`. The constant channel stayed at 27.5. Broad-lobe errors reached 0.6191% of source power. At the nine checked DFG locations the maximum absolute difference was `2.88e−6`, below the reference refinement of `8.62e−6`.

| Roughness | 0 | 0.2 | 0.4 | 0.6 | 0.8 | 1 |
| --- | --- | --- | --- | --- | --- | --- |
| Red mean direction cosine | 0.99978 | 0.98735 | 0.91733 | 0.81379 | 0.72467 | 0.66465 |
| Blue peak | 1004.41 | 813.93 | 355.17 | 148.14 | 81.39 | 56.44 |

The [initial run](evidence/graphics/20261229-070421/console.txt) used an executable with SHA-256 `DDA3C569B2B072BBA128CFA95217BEFD84F7D80F97BC71C842C80A6E34796579`.

The [CPU suite](../tests/qa-prefilter.cpp) uses two synthetic panoramas. Run `build\out\Release\test-qa-prefilter.exe` after building the Release target.

## Reference calculations

The first panorama assigns a different affine function of X, Y or Z to each RGB channel. With the view and surface normal aligned, the normalized GGX reflection kernel depends only on the incident cosine `μ`. For perceptual roughness `r > 0`, constants shared by numerator and denominator cancel.

```text
w(μ) = μ / [1 + r⁴ + (r⁴ − 1) μ]²       for 0 ≤ μ ≤ 1
gain = integral(μ w(μ)) / integral(w(μ))  over [0, 1]
```

Simpson integration with 8,192 intervals gives the expected dipole gain. The mirror limit is one. At full roughness the gain is 2/3. Independent camera frames set face orientation. All twelve edge pairs are checked after subtracting the predicted radiance change between neighboring pixel centers. Each pixel's exact solid angle weights the spherical mean.

The second panorama combines a 4,096-unit single red texel near the +X and +Z boundary, a constant green channel of 27.5 and a blue lobe proportional to `max(0, z)³²`. The red lobe should broaden as roughness rises and the blue peak should fall. At roughness 0.6 and higher we compare the red map with an equal-power point source. An independent 8 × 8 subdivision of the emitting texel put the finite-area correction below 0.08% of input power on those levels.

## Symmetry check

The [optimized build](evidence/graphics/20261229-071448/inputs.csv) had a `test-qa-prefilter.exe` SHA-256 of `BC798BC12BE9FC1564B171176D6C807C623C56436B75E138B261D331A515B88B`. The [07:14 UTC rerun](evidence/graphics/20261229-071448/console.txt) passed all 499 independent checks. Its console output matched the earlier run byte for byte. The builder suite also passed 151 checks and reported zero scaled error under quarter-turns and equatorial reflections for its asymmetric 52 × 27 fixture.

The optimized filter reuses angular weights across quarter-turns about Y and reflections across the horizontal plane. An independent geometry check constructs each destination ray from its cube camera's forward and up vectors. Scaling each ray by the face size before normalization makes all three coordinates integers. Applying the rotation `(x, y, z) → (z, y, −x)` and reflection `(x, y, z) → (x, −y, z)` matched every destination exactly. All 32,736 texels across the five filtered levels were addressed once. This checks the geometry of the permutation. The numerical bake tests separately check the computed radiance.

## Acceptance limits

| Measurement | Limit |
| --- | --- |
| Dipole point, edge and mean errors, divided by input slope | 1.8%, 2.5% and 0.5% |
| Constant green absolute error | 0.0001 |
| Integrated red energy drift and broad-lobe absolute error divided by input power | 0.001% and 2% |
| DFG absolute error at nine table locations | 0.0001 |
| DFG quadrature refinement and mirror-limit errors | 0.00001 and 0.002 |

These are regression thresholds selected for the synthetic cases. The DFG reference integrates incoming directions over the hemisphere with correlated Smith visibility and Schlick weights, refining from 192 × 384 to 384 × 768 samples. It checks the smoothest row separately against the mirror limit. The suite also checks invalid coordinates, image bounds, nonfinite inputs, finite nonnegative output and the roughness-to-LOD schedule. GPU filtering, hardware seam behavior and end-to-end image fidelity require separate rendering checks.
