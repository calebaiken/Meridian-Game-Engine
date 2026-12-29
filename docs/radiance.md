# Radiance HDR environment lighting

Use a linear, equirectangular RGBE panorama. A 2 to 1 width-to-height ratio gives square angular samples. Any supported dimensions cover the same whole sphere. A perspective photograph or a mirror-ball image needs projection to latitude and longitude first.

```cpp
#include "engine/radiance.hpp"

auto image = meridian::loadRadiance("lights/studio.hdr");
auto coefficients = meridian::diffuseSH(image);
```

The image carries the original directional detail. The nine RGB coefficients provide diffuse lighting for a distant environment. Compute them once when the environment changes. A narrow light source or a sharp reflection needs more directional detail than these nine values contain.

## Pixel convention

`image.pixels[y * image.width + x]` is linear RGB. Rows start at the top of the panorama. The loader converts both axis orders and all sign combinations into this layout. At pixel centers use `u = (x + 0.5) / width` and `v = (y + 0.5) / height`. The corresponding direction from the surface to the light is

```text
theta = pi * v
phi   = 2 * pi * (u - 0.5)
d     = (sin(theta) * sin(phi), cos(theta), sin(theta) * cos(phi))
```

The north pole is +Y. The equator faces +Z at the center, +X three quarters across and −X one quarter across. The seam faces −Z. For sky or reflection lookup use `u = 0.5 + atan2(d.x, d.z) / (2 * pi)` and `v = acos(clamp(d.y, -1, 1)) / pi`. Wrap horizontally and clamp vertically. Use a shared environment rotation for sky lookup and surface lighting.

## Diffuse evaluation

For a unit normal `n`, the target is the integral of incident radiance times `max(dot(n, d), 0) / pi` over the sphere. The result already includes the Lambertian division by pi. Multiply by linear diffuse albedo once.

The order is the real orthonormal graphics convention, increasing degree `l` from 0 through 2 and order `m` from `-l` to `+l`. The polynomials are `1, y, z, x, xy, yz, 3z²−1, xz, x²−y²` in world coordinates. The following HLSL evaluates the coefficients in this order for a unit normal in the environment's coordinate frame.

```hlsl
float3 evaluateDiffuseSH(float3 n, float3 c[9])
{
    float x = n.x, y = n.y, z = n.z;
    float3 light = 0.282094792 * c[0];
    light += 0.488602512 * (y * c[1] + z * c[2] + x * c[3]);
    light += 1.092548431 * (x*y * c[4] + y*z * c[5] + x*z * c[7]);
    light += 0.315391565 * (3*z*z - 1) * c[6];
    light += 0.546274215 * (x*x - y*y) * c[8];
    return light;
}
```

Individual coefficients can be negative. Truncating the expansion can also introduce a small negative lobe near a sharp transition. Clamp the final evaluated RGB to zero before shading. Preserve values above one until tone mapping.

The projector treats each pixel as constant over its spherical footprint. It integrates the first two longitude harmonics per row and the polar moments with the `sin(theta)` solid-angle factor. This avoids point-sampling bias near the poles and works for a single row or column. The accumulation uses double precision. The output stores floats after applying the normalized clamped-cosine gains `1`, `2/3` and `1/4` to the three bands. A constant sphere with color `C` produces `c[0] = sqrt(4 * pi) * C`, zero higher coefficients up to rounding and evaluated color `C`. The basis and convolution follow [Ramamoorthi and Hanrahan's irradiance environment map method](https://graphics.stanford.edu/papers/envmap/envmap.pdf).

## File support and limits

- Use a single `.hdr` picture with a `#?RADIANCE` or `#?RGBE` signature, one `FORMAT=32-bit_rle_rgbe` declaration, a blank line and the signed resolution line. Both LF and CRLF are accepted. The decoder reads flat RGBE pixels, legacy pixel repeats and modern per-channel run-length encoding.
- Exponent zero is black. For a nonzero exponent `E`, each channel byte `B` decodes to `(B + 0.5) * 2^(E - 136)`. The bytes `128 64 32 129` therefore give `(1.00390625, 0.50390625, 0.25390625)`. This uses the midpoint reconstruction in the [Radiance reference implementation](https://raw.githubusercontent.com/NREL/Radiance/master/src/common/color.c). The [Radiance format notes](https://radsite.lbl.gov/radiance/refer/Notes/picture_format.html) describe the header and scan order.
- Stored linear RGB is used directly. Exposure history, gamma, color corrections and custom primary metadata do not trigger another color transform. Prepare the source in the intended working color space. XYZE and OpenEXR require conversion.
- Limits are 256 MiB per encoded file, 64 KiB for the header including resolution, 16,384 pixels per side and 33,554,432 pixels total. An 8,192 by 4,096 image uses 384 MiB for its RGB float pixels. Decoding streams through a 32 KiB block and one scanline. Projection uses 32 bytes per column for longitude weights.
- Invalid dimensions, inconsistent scan lengths, truncated data, overlong repeats and trailing bytes raise an exception. `diffuseSH` also rejects negative or nonfinite input, mismatched pixel counts and results outside float range.

## Reproduce the CPU checks

```powershell
ctest --test-dir build -C Release -R '^radiance$' --output-on-failure
```

The tests generate temporary binary patterns locally. They cover all eight scan orientations, the smallest and largest nonzero exponents, legacy repeat counts above 255, the maximum literal packet, malformed data and buffer boundaries. Analytic lighting checks cover constant panoramas, differently colored hemispheres aligned to X, Y and Z, all eight octants and a polar cap. The cap occupies one third of the rows and one quarter of the sphere, making incorrect polar weighting visible. These checks exercise the CPU loader and projector. GPU texture sampling and final tone mapping require separate rendering checks.
