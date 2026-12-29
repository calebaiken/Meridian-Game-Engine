# Glossy environment lighting

One [Radiance HDR panorama](radiance.md) supplies the visible sky, diffuse irradiance and glossy reflections. The sky stays separate from the reflection cube so its detail survives even when the reflecting material is rough.

```cpp
#include "engine/prefilter.hpp"

auto sky = meridian::loadRadiance("lights/studio.hdr");
auto diffuse = meridian::diffuseSH(sky);
auto reflections = meridian::prefilterGGX(sky);
const auto& response = meridian::ggxDFG();
```

The panorama, diffuse coefficients and filtered cube use linear RGB. The response table stores two dimensionless weights. Exposure, tone mapping, material occlusion and the decision to show a background belong to the caller. The [split-sum approach](https://cdn2.unrealengine.com/Resources/files/2013SiggraphPresentationsNotes-26915738.pdf) separates angular filtering of the scene from the material's response to incident light.

## Cube layout

`reflections[mip].faces[face][y * size + x]` contains a `Vec3`. Coordinates start at the upper left. For a texel center use `u = (x + 0.5) / size` and `v = (y + 0.5) / size`. `cubeDirection(face, u, v)` returns the normalized vector below, with `a = 2u − 1` and `b = 2v − 1`. Face indices follow [Direct3D cube order](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/ne-d3d11-d3d11_texturecube_face). Invalid face indices or coordinates outside the closed unit square raise `std::invalid_argument`.

| Face | Direction before normalization |
| --- | --- |
| 0, +X | (1, −b, −a) |
| 1, −X | (−1, −b, a) |
| 2, +Y | (a, 1, b) |
| 3, −Y | (a, −1, −b) |
| 4, +Z | (a, −b, 1) |
| 5, −Z | (−a, −b, −1) |

| Mip | 0 | 1 | 2 | 3 | 4 | 5 |
| --- | --- | --- | --- | --- | --- | --- |
| Face size | 128 | 64 | 32 | 16 | 8 | 4 |
| Perceptual roughness | 0 | 0.2 | 0.4 | 0.6 | 0.8 | 1 |

`reflectionRoughness(mip)` and `reflectionLod(roughness)` clamp to these ranges. A roughness between two entries selects a fractional LOD for trilinear filtering. Each level is baked directly from the input pyramid. Generating ordinary GPU mipmaps would overwrite the GGX response.

## Angular integration

The CPU treats each source texel as constant over its angular rectangle. It integrates linear interpolation weights against `dφ sin(θ) dθ`, wraps longitude and includes both polar endpoints. The finest grid has 1,024 longitudes and 513 polar samples. Four coarser grids halve the number of intervals on both axes. The nodes carry RGB integrated over solid angle and the same integral for a unit input. Even a light much smaller than a grid cell contributes its power.

The mirror level distributes each node through a tent filter. A footprint crossing an edge or a corner shares its weight among the affected faces. The other levels approximate normal incidence with view, normal and reflection direction equal. For incoming direction `L`, reflection direction `R` and perceptual roughness `r > 0`, the normalized kernel is proportional to the GGX normal distribution times the incident cosine.

```text
μ = dot(R, L)                 only the hemisphere μ > 0 contributes
α = r²
t = 1 − μ
b = (1 − α²) / (2α²)
K(t) = (1 − t) / (1 + b t)²
output = integral(radiance K dΩ) / integral(K dΩ)
```

The coarsest grid integrates the broad part of the kernel. Near the peak, a tangent replaces the convex kernel below a cutoff `max(0, (8Δ)² / 2 − 1/b)`, where `Δ` is the angular grid step. Each finer grid adds only the remaining difference inside the previous cutoff. At full roughness `b = 0`, the kernel reduces to the cosine and the coarse integral suffices. This deterministic decomposition keeps the broad tails of sharp reflections while bounding the expensive fine-grid work.

Every grid width is divisible by four. A quarter-turn around +Y shifts the longitude index by exactly one quarter of the row. Reflection across the equator reverses the row order. Both transformations preserve solid angle and the dot product `μ` when applied to the lookup direction and the incoming direction together. The filter therefore evaluates each angular weight once and gathers the eight corresponding input colors. It accumulates each result independently. The source itself can be completely asymmetric.

The upper half of +Z supplies the four side faces under these transformations. One quadrant of +Y supplies both polar faces. On +Y the pixel rotation is `(x, y) → (y, size − 1 − x)`. Crossing the equator reverses the image row. The method requires even face sizes at the filtered levels and a uniformly spaced periodic longitude grid. It uses the original 64-bit accumulators, one CPU thread and no extra grid copies.

A normalized rotationally symmetric filter preserves integrated light. The finite output cube introduces quadrature error. Each mip receives a final per-channel scale using the exact solid angles of its texels. For the rectangle on a face, take the alternating sum of `atan2(ab, sqrt(1 + a² + b²))` at its corners. This correction preserves spherical power within floating-point precision. Angular detail still depends on the grid resolution. Extremely small or large values can underflow or saturate.

## Material response

`ggxDFG()` caches a 64 × 64 table of two 32-bit floats. The horizontal coordinate is `N·V` and the vertical coordinate is perceptual roughness. Texel centers use `(index + 0.5) / 64` with no additional roughness floor. The table integrates the two Schlick Fresnel weights with [height-correlated Smith visibility](https://google.github.io/filament/main/filament.html). At each texel a 24 × 24 Gauss–Legendre rule integrates the half-vector slopes, with angular changes of variables to resolve grazing directions and narrow lobes. Each renderer uploads this table without recomputing it.

For normal-incidence specular reflectance `F0`, multiply the filtered RGB by `F0 * response.r + response.g`. This already includes the Fresnel and visibility terms. A white constant sphere returns its input color at every cube level. The material response subsequently attenuates it. The model approximates isotropic single scattering under a distant environment. It omits local parallax, occluders, multiple scattering and the full elongation of grazing reflections.

## D3D11 integration

`meridian::d3d::Sky::bind` takes the immediate device context, scene environment, per-frame statistics and a warning string. The first bind of a path decodes, filters and uploads it synchronously. Binding the same path reuses the GPU textures. Changing `skyGain` or `skyYaw` updates only a 160-byte constant buffer. A positive 90-degree yaw moves a feature from +Z to +X. All three shader lookups use the same inverse rotation. The renderer enables this path in realistic and cinematic 2.5D and 3D scenes. Hiding the background leaves its lighting active.

| Pixel shader slot | Binding |
| --- | --- |
| b3 | Rotation, gain, maximum reflection LOD and nine RGB diffuse coefficients |
| t12 | Single-level panorama in R11G11B10_FLOAT, up to 4,096 × 2,048 |
| t13 | Six-level reflection cube in R11G11B10_FLOAT |
| t14 | Material response table in R32G32_FLOAT |
| s8 | Linear sampling with horizontal wrap and vertical clamp for the panorama |
| s2 | Existing clamped trilinear sampler for the cube and response table |

The shader include exposes `skyBackground(direction)`, `skyDiffuse(normal)` and `skySpecular(reflection, NdotV, roughness, F0)`. Pass unit world directions. The diffuse result includes division by π and clamps residual negative SH lobes to zero. The three functions include `skyGain`. The renderer decides whether to use them based on the bind result and scene settings.

The direct panorama uses spherical area averaging only on axes that exceed the upload cap. The CPU computes both lighting products from the full source before panorama reduction. The GPU import path caps pathological source values at `1e12` before lighting integration to keep the float lighting and tone mapping calculations finite. Texture packing then saturates red and green at 65,024 and blue at 64,512. Very dim values can round to zero. The high-precision CPU checks do not measure this packing error.

An empty sky path or a failed import returns `false`. A failure retains its diagnostic until the path changes, `reload(path)` invalidates the matching entry, or `clear()` releases it. Reloading a different asset leaves the sky resident. `skyLoads` counts successful cold loads. Each active frame includes the logical sky payload in both `skyBytes` and `assetBytes`. Count it once when budgeting memory.

## Costs and reproduction

The CPU cube stores 131,040 RGB samples in 1,572,480 bytes. Filtering scratch is under 22 MiB, excluding the source image, returned cube and allocator overhead. Source bounds match the [Radiance loader](radiance.md). The largest accepted source occupies 384 MiB decoded. A separate panorama upload buffer is bounded at 32 MiB. GPU payload is `4 × min(width, 4096) × min(height, 2048) + 557088` bytes, including the cube, response table and constants. Physical driver allocations can be larger.

```powershell
ctest --test-dir build -C Release -R '^((qa-)?prefilter|qa-sky)$' --output-on-failure
.\build\out\Release\test-prefilter.exe
.\build\out\Release\test-qa-sky.exe --warp
```

The builder checks include a unit-power source at a cube edge, a second source near the pole, a 52 × 27 asymmetric panorama with a differently transformed pattern in each channel and a direct hemisphere reference for the response table. The [independent checks](qa-prefilter.md) use separate analytical and numerical references.

The [D3D11 readback suite](qa-sky.md) tests polar reduction, texture packing, orientations, gain, yaw, materials, failed imports and cache recovery. An additional width check used the 07:03 UTC Release CLI on WARP. The input was a 6,144 × 1 panorama with RGBE bytes (191, 95, 47, 128) in the first column, (31, 127, 223, 128) in the last and black elsewhere. The 4,096-column upload should preserve two thirds of each bright texel at its respective endpoint. The two endpoint colors measured (206, 164, 114) and (87, 183, 213) after the filmic display transform, matching the rounded reference. At the wrapped seam and the adjacent black texel, the maximum difference was two display codes per channel. The reported logical sky payload was 573,472 bytes. This width test covered four center-pixel lookups on the earlier renderer before the optimized CPU bake.

### Production timing

On December 29, 2026 a local comparison linked the engine's Release `prefilter.obj` directly into a harness alongside the previous scalar implementation. Each pair used the same 2,048 × 1,024 panorama and alternated which implementation ran first. Five pairs per input gave the following medians. Thread CPU time includes kernel and user time for the calling thread. It excludes time waiting for the scheduler.

| Nonuniform panorama | Elapsed before | Elapsed after | Thread CPU before | Thread CPU after | CPU speedup |
| --- | ---: | ---: | ---: | ---: | ---: |
| Compact sources at a cube edge and a pole | 1,947 ms | 1,364 ms | 1,641 ms | 1,078 ms | 1.52× |
| Directional gradients, two lobes and isolated bright samples | 1,840 ms | 1,142 ms | 1,672 ms | 1,094 ms | 1.53× |

The production comparison reduced median CPU time by about 34% on both inputs. Elapsed speedups were 1.43× and 1.61× under the system load at measurement time. Every one of 3,931,200 compared RGB components matched the previous output exactly. The integrated Release test passed 151 checks, with zero measured error between rotated and reflected versions of the asymmetric pattern.

### Isolated development profile

The following local comparison used MSVC C++20 with `/O2 /MT` on December 29, 2026. Both versions ran in one process in alternating order, three times each. The 2,048 × 1,024 test image combined directional color gradients, two lobes and isolated high-intensity samples near an edge and both poles. Timings include allocation and spherical normalization. They exclude file I/O, SH projection, DFG initialization and GPU upload.

| Stage | Original median | Eight-direction median |
| --- | ---: | ---: |
| Angular projection | 23.09 ms | 23.12 ms |
| Mirror level | 31.87 ms | 28.37 ms |
| Coarser grids | 6.35 ms | 4.96 ms |
| Roughness 0.2 | 1,000.31 ms | 398.50 ms |
| Roughness 0.4 | 112.09 ms | 43.58 ms |
| Roughness 0.6 | 11.73 ms | 4.68 ms |
| Roughness 0.8 | 2.60 ms | 1.12 ms |
| Roughness 1.0 | 0.64 ms | 0.28 ms |
| Whole bake | 1,191.39 ms | 505.79 ms |

This earlier instrumented trial measured a 2.36× median speedup. Use the production measurements above when estimating CPU savings. Per-stage medians need not add up to the median of the whole bake. Individual whole-bake times ranged from 915 to 1,449 ms before and 448 to 552 ms after the change. System load affects these observations. The optimized result matched all 1,965,600 compared float channels across those three runs and two further images of 373 × 211 and 1 × 3,072. Exact matching on these fixtures does not guarantee bitwise identity on every machine or input. The original and optimized code both use finite grids and retain the same angular resolution.

In the isolated optimized run, first table generation cost 84.1 ms. The maximum DFG difference at the five sampled positions was `2.76e−6`. The separate 499-check suite measured relative source energy drift of `6.86e−9` and an edge mismatch of `0.00552` relative to the input slope. These CPU results precede the lower-precision GPU texture conversion.
