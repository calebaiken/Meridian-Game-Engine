# Meridian 0.15.0

## Compare a style before applying it

Open the menu next to **2D**, **2.5D** or **3D**. Point to a style or move with the arrow keys. Hold **Space** to compare it with the current style. **Enter** applies the preview as one undo step. **Esc** cancels. A preview leaves scene saves, exports and pose edits alone. See the [workbench guide](workbench.md#comparing-visual-styles).

## Probe a path through the scene

[Sphere casts](cast.md) find the first contact for a moving radius against frozen colliders. The 2D and 2.5D solvers use an XY disk and keep the original Z. The 3D solver sweeps a sphere. Zero radius follows raycast behavior. In either the C++ API or the command line you can filter out a body or sensor and distinguish an initial overlap from a later impact.

## Keep direct light out of contact shading

[Cinematic lighting](lighting.md#cinematic-contact-shading) now blocks a fraction of the incident environment at each visible contact. The correction happens before translucent layers, exposure averaging and bloom. It preserves direct light, emission and unlit art up to rounding. Depth and ray displacements now use the same pixel at the viewport boundary. On a tilted plane the worst error fell from 13 codes to zero on both tested adapters. Narrow bands remain possible near an isolated edge at 1×. This screen-space technique cannot account for hidden surfaces.

The [archived image comparisons](evidence/0.15.0/contact.json) cover 28 images per adapter. In the 1× step test on AMD, direct red changed by at most one code, down from 16. The RMS difference along the step fell from 2.786 to 1.282 green codes. For the sphere and wheel in the 1.5× studio, the horizontal difference fell from 3.586 to 0.297 and from 1.986 to 0.234. [Image regions and tolerances](qa-contact.md) are fixed in the comparison script.

Each single-view Cinematic pixel uses four more bytes internally when contact shading is active. Sampled exports reuse the space normally reserved for picking. The internal 96 MiB working limit is unchanged. At a requested scale of 2 on a 1469 × 1450 output, the test drew 2524 × 2492 internally with contact shading and 2914 × 2878 without. The output surface, shadow maps and bloom are counted separately.

## Timing and size

The first [six paired timings](evidence/0.15.0/lighting-cost.json) at 1280 × 720 on AMD Radeon Graphics showed a slowdown on the studio scene. The medians of six run medians were 17.77 ms for 0.14 and 34.68 ms for 0.15. The sparse case measured 2.42 and 2.55 ms. The [repeat with reversed roles](evidence/0.15.0/lighting-controls.json) gave 31.65 ms for 0.14 and 37.92 ms for 0.15. Across both sets the median paired 0.15/0.14 ratio was 1.148, ranging from 0.79 to 2.65. Comparing the exact same executable against itself gave ratios from 0.60 to 1.78. A separate comparison to the build just before the frame-edge correction gave a median paired ratio of 0.973.

Treat the studio result as a possible performance regression. Variation on this shared host prevents a precise cost estimate. The [24-frame installed check](evidence/0.15.0/profile.json) also had CPU stalls. The timings exclude presentation. For editing on a constrained GPU, try **Realistic** and reserve **Cinematic** for the final view.

| Windows x64 | Bytes |
| --- | ---: |
| Editor | 2,648,576 |
| Player | 1,404,928 |
| Console launcher | 4,608 |
| Notices | 4,539 |
| Installed | 4,062,651 |
| ZIP | 2,023,733 |

The [seven-file package](evidence/0.15.0/verified.json) is 2,048 bytes larger installed than 0.14. It excludes projects, build tools, system libraries and codecs. Over a six-second idle measurement the editor used 31.66 MiB working set. The short sample provides no bound on peak memory with a scene open.

## Verification

Source `87ad525cf947f854658f4e03c9064702d71e633b` passed [92 Windows suites](evidence/0.15.0/ctest.txt). Repeated [native checks](evidence/0.15.0/checks.txt) covered style navigation at 150% display scale, 507 sphere cast assertions and 2,909 independent collision checks. The extracted ZIP passed 5,314 checks over 481 launches in a Unicode path. Additional checks covered 60 command-line cast calls, 45 lens calls, 240 complete GPU timing queries per adapter, a 16-frame focus pull and matching decoded stereo audio across three shutter settings.

On each adapter, 31 of 36 reference PNG pairs matched 0.14 byte for byte. All five differences used Cinematic shading in 2.5D or 3D. Linux build definitions and shader data were updated. Linux execution for this revision remains unverified. The latest tested Linux package is [0.14.0](release-0.14.0.md).
