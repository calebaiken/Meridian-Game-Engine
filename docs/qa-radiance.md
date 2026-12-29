# Independent Radiance lighting checks

**Pass on December 29, 2026.** All 461 CPU assertions passed in the Release build. All seven groups completed and the executable exited with code 0. The maximum scaled quadrature change was `1.84733e−8`. The maximum scaled error in the reconstructed lighting was `3.05829e−7`, below the `2e−6` limit. Measured red values were 8,097.31 facing the bright source and 453.827 facing away.

The [CPU suite](../tests/qa-radiance.cpp) creates its own RGBE byte streams and mathematical skies. It exercises all eight scan orientations, mixed literal and repeat packets, 128-byte literals, legacy counts of 256 and 257, and twelve malformed streams. The numerical tests cover uniform spheres, three colored hemisphere pairs, a 7 × 5 arbitrary RGB panorama and an isolated bright texel in a 17 × 9 panorama.

## Independent reference

For surface normal **n** and incident direction **d**, write `t = dot(n, d)`. Keeping degrees zero through two in the Legendre expansion of `max(t, 0) / π` gives

```text
K(t) = [1 + 2t + (5/8)(3t² − 1)] / (4π)
```

The test integrates this kernel directly over each texel with the solid-angle factor `sin(theta)`. It compares a 32 × 32 Simpson grid against a 64 × 64 grid per texel and uses Richardson extrapolation for the final reference. Each refinement difference and reconstruction error must stay within `2e−6 × max(1, |reference|)`. Eleven surface directions exercise the full nine-term basis on arbitrary RGB. Constant sky color must reproduce itself after the Lambertian division by π.

## Bright-source limitation

The isolated source is pixel (11, 2), counted from the upper left, with RGBE bytes (240, 57, 13, 146). Direct integration of the degree-two kernel predicts red responses of 8,097.31 toward the source and 453.83 opposite it. Separately integrating the full clamped cosine on a 128 × 128 Simpson grid gives 7,643.48 and zero. The degree-two approximation overestimates the facing response by about 5.94% for this fixture and adds light on the far side. This comparison distinguishes projection error from arithmetic error.

Run `build\out\Release\test-qa-radiance.exe` from the project root. The [reviewed executable](evidence/graphics/20261229-070421/inputs.csv) had SHA-256 `3EC03761EA19D727941CAB87D50AE484B7E78CFB3D032FBB7FCD6CB2359A6173`. The [console output](evidence/graphics/20261229-070421/console.txt) covers the file decoder and diffuse coefficients. This suite does not assess GPU sampling, tone mapping, reflections or a screen-space glare effect.
