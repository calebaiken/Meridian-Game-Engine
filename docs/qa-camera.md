# Independent camera checks

Kepler, Lead Physics QA, Meridian 0.6 development, 30 December 2026.

**The revised 2.5D camera passed all 385 independent CPU checks.** In the 04:04 UTC Windows x64 Release run, moving a layer 1 m along −Z raised it by 73.4847 pixels and reduced its axial depth by 0.57735 m. The [independent suite](../tests/qa-camera.cpp) measured a signed displacement of (190.919, 183.712) pixels for the Layered fixture. The 3D isometric and top-down controls remained at (318.198, 36.7423) and (180, −270) pixels. A separate calculation matched all 1,089 XY grid positions before and after the orientation change.

All 16,384 lookup triples and 96 simulation comparisons matched. The [implementation suite](../tests/camera.cpp) passed 435 checks at 04:03 UTC. The 04:04 UTC run also passed 221 [rendering checks](qa-camera-render.md) and 135 [editor checks](qa-camera-editor.md). The CPU verdict covers camera geometry, storage, sampling and simulation. The CLI has its own test.

| Revised artifact | SHA-256 |
| --- | --- |
| Independent source | `49d2fe8acccd9ca4374af58be0bdc62c6193844bf270cb2b892384ab0ed95762` |
| Independent executable | `24c4156ee4d3e34d637393cbe63ce13e2663fe0461c299242309f7087e9c9221` |
| Central log for the independent suites | `fae8eb2960c3675beedc3356f4d2b7ee7e4784191ce6eb12e45c0616a25ec55e` |

## Earlier native results

Before the 2.5D orientation change, the independent suite passed 378 checks and the [implementation suite](../tests/camera.cpp) passed 420 checks in each of two Windows x64 Release runs. Each independent run matched all 16,384 lookup triples and all 96 simulation comparisons. The three signed offsets printed at console precision were (318.198, 36.7423), (190.919, −257.196) and (180, −270) pixels. The middle result used the previous direction for 2.5D. Separate calculations confirmed ownership of all eleven sample times, single-precision spacing at the large target and the position and sensor references.

The first run at 03:55 UTC passed the two CPU suites and failed both rendering suites on top-down shadows. The 03:56 UTC rerun after the shadow correction passed all four suites. The separate [rendering review](qa-camera-render.md) covers the original zero contrast and the corrected images. The CPU results here count repeated checks once.

| Reviewed artifact | SHA-256 |
| --- | --- |
| Independent source, both runs | `af59b96f921a32cfa42ad3e9f46c785fcde29d326810e076cb5cb3e580f31ee9` |
| Independent executable, first run | `f3cc1bccfa6fe6cea387349d15d09308e76a1cbf5c2b38e451cfe8d318e787f1` |
| Independent executable, rerun | `bf0ed97484dd74dce2b7dae879750f1fdbc94a846044a478837db7b848ffe9a0` |
| First central log | `5f6d7b64da97ed4f11d60df368e69c9169e439691b5e30070921bdae499245f1` |
| Second central log | `caa9d881bf7fcbf9e0754b34464a916a226547b4c594c9c35f1816bbc470f1b3` |

## Projection geometry

The test covers every combination of dimension and stored view. Flat always uses the stored eye and orthographic projection. Layered accepts Isometric and otherwise uses the stored perspective camera. Space accepts both named views. Incompatible stored modes remain available after switching dimensions.

The Space isometric camera looks along $(-1,-1,1)/\sqrt{3}$ with +Y as its up reference. The Layered isometric camera looks along $(1,1,1)/\sqrt{3}$ with −Z as its up reference. The top-down camera looks along −Y with +Z toward the top of the image. For a left-handed view, right is the normalized cross product of the up reference with forward. Screen up is forward crossed with right.

The table uses a 1920 by 1080 image, a 12 m vertical span and a world displacement of (2, −1, 3) m from the target. Pixels increase rightward and downward. The offsets are analytical expectations derived from camera geometry.

| View | Right | Screen up | Expected offset in pixels |
| --- | --- | --- | --- |
| Space isometric | $(1,0,1)/\sqrt{2}$ | $(-1,2,1)/\sqrt{6}$ | (318.198052, 36.742346) |
| Layered isometric | $(1,-1,0)/\sqrt{2}$ | $(1,1,-2)/\sqrt{6}$ | (190.918831, 183.711731) |
| Space top-down | (1, 0, 0) | (0, 0, 1) | (180, −270) |

Each unit axis must project to length $\sqrt{2/3}$ in either isometric frame. The absolute tolerance is $2 \times 10^{-7}$ per basis component or projected length and 0.0001 pixel for each analytical displacement. The test computes those displacements on the CPU. Rendered pixel placement, clipping, editor picking and interactive orbit controls require separate checks.

In Layered, an offset of (0, 0, −1) m must raise the image by $180/\sqrt{6}$ pixels, approximately 73.484692 pixels, with zero horizontal shift. Axial depth decreases by $1/\sqrt{3}$ m, approximately 0.577350 m. On the XY plane the horizontal and upward offsets remain $(X-Y)/\sqrt{2}$ and $(X+Y)/\sqrt{6}$ m. The test checks both individual axes and both diagonals. The comparison grid uses every integer X and Y from −16 through 16 at Z = 0. Equality of projected positions on this plane does not imply identical depth ordering for objects at different X and Y.

## Stored and effective eyes

The normal fixture has stored offset (3, 4, −12) m, hence radius 13 m. Other probes include vertical offsets in either direction, a millimetre offset and an eye tens of kilometres from the target. Each effective eye must equal the target minus the unit forward direction times the stored radius. The per-component tolerance is four single-precision machine epsilons times the greater of the radius and the magnitude of that target component. The original eye, target, lens and view must remain unchanged.

One deliberate exception exercises representability. Place the target at (0, 1,000,000, 0) m and store a 1 mm X offset. Redirecting this offset to Y rounds back onto the target. The next higher representable Y is 1,000,000.0625 m. The effective eye must use this outward step, preserve the authored 1 mm offset and retain −Y as the viewing direction. The transient eye distance in this case differs from the authored distance.

## Inactive named views

Changing `Scene::dimension` keeps the authored camera and its keys. The camera helpers choose Free when a stored mode is unavailable, and the renderer uses the original eye and target. A stored named camera may be vertical. Directly forcing Free through `overrideView` requires a valid horizontal component in the root camera and every key. The whole change is rejected before any edit if that condition fails.

The implementation tests exercised a 6 m vertical offset in each dimension. The independent tests covered vertical poses in the compact and full scene formats, then checked that a rejected Free override preserves every key and cut. Source review also identified a shorter case for the [editor checks](qa-camera-editor.md). A vertical offset of 0.0005 m is valid for a stored named pose. Dividing it by a 0.001 m zoom minimum gives a vector of length 0.5. A test for near-vertical orientation would then miss the need for a different up axis. The renderer normalizes the direction first and chooses +Z when the magnitude of its Y component exceeds 0.999. This protects the basis even when the target is inside the 0.025 m near plane. Visibility of that target still follows normal clipping.

The editor preserves a named root pose across dimension changes while a Free camera adopts the destination dimension's default pose. A vertical named pose that becomes inactive may show the XY work plane edge-on. Adjust the stored position or reset the camera to bring the plane back into view. Explicitly selecting Perspective in the editor uses the dimension's default orbit direction around the current target when the stored direction has insufficient horizontal separation.

The viewport uses the actual stored distance for valid short offsets. The 04:04 UTC editor suite passed both dormant Top-down pan checks with eye offsets of (0, 0.0005, 0) and (0.000003, 0.0005, 0) m. These probes compare target coordinates directly because the target lies inside the near plane.

## Camera cuts and persistence

* One quarter of a smooth interval has weight 5/32. The authored eye must be (4, 12, 1) and the target (6, 3, 8). The fixed camera must use the resulting radius $\sqrt{134}$ m, within 2 µm. The test also checks an exact eye crossing at zero separation and a valid vertical midpoint.
* Let $d$ be the single-precision representation of 0.0001 m. Two valid fixed-view keys with eye positions $4d$ and $-2d$ along X interpolate to exactly $d$ at the midpoint. Validation requires a distance strictly greater than $d$. The guard must cover equality or it will emit a camera the scene cannot store.
* Two adjacent single-precision times, 0.10000000149011612 and 0.10000000894069672 s, separate three stored views. Eleven requests include the double immediately before and after each boundary, the decimal input 0.1, the tiny interval midpoint and the end of the sequence. The incoming key owns its timestamp. A mode change holds the whole previous pose, including lens parameters, even if both modes appear identical in the current dimension.
* Sequence seeks must match direct camera samples and preserve an independent transform cut on the second boundary. No simulation ticks may run. A whole-shot override must retain these former view boundaries, explicit cuts and smooth stretches.
* Vertical offsets qualify for stored fixed views. Switching to Free requires horizontal separation above 0.0001 m. When the root camera or the last key fails that condition, the test compares the entire serialized document before and after rejection, including every key and cut flag.
* Full and compact scene documents must preserve the stored modes and adjacent key times. Omitted views default to Free. The suite challenges unknown native enum values, invalid names or types at root and key level, and both sides of the separation threshold.
* A track containing 16,384 alternating camera keys is read in scrambled order. Each read compares the exact key, the preceding representable double and the exact key again. This checks repeatability across 49,152 reads. No wall-time performance claim is made.

## Physics independence

The control run has a free camera. The comparison adds a fixed camera and a track with multiple mode changes. Both run at 8 Hz with initial velocity (2, 1, 0.5) m/s and gravity (0, −2, 0) m/s². At completed tick $n$, the expected horizontal and vertical positions are $n/4$ and $n/8 - n(n+1)/64$ m. Depth remains 7 m in Flat and Layered and becomes $7+n/16$ m in Space.

The sensor and body have a combined half-width of 1.5 m around X = 2.125 m. They overlap on ticks 3 through 14 inclusive. All 96 comparisons across three dimensions, two fixed views and 16 ticks require exact coordinates, velocities, sensor counts, time and the authored simulation camera.

Repeat the independent CPU run from the project root.

~~~powershell
ctest --test-dir build -C Release -R "^qa-camera$" --no-tests=error -V
~~~
