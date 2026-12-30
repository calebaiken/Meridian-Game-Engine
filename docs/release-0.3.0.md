# Meridian 0.3.0

Windows x64, December 29, 2026. This release adds the [sprite sheet editor](workbench.md), [per-sprite animation](sprites.md), explicit 2D layer order and precise sprite timing in [command-line exports](automation.md#sprite-sheets). It opens on an empty scene.

## Authoring

Import a PNG, JPEG or BMP and choose **New clip**. Enter the sheet layout, select cells and set the number of ticks for each hold. Use **Play clip** to inspect the order. A shared clip can be copied before editing. Individual sprites support reverse playback, loops, independent offsets and horizontal and vertical mirroring. A clip can be assigned from the hierarchy when its image is outside the camera. Layout checks use the active maps, including unseen surfaces.

For flat 2D scenes, later hierarchy rows appear in front. **Back one**, **Forward one**, **Send to back** and **Bring to front** preserve selection and stop at locks. 2.5D and 3D use projected depth. Sprite cells use top-left row-major numbering. An omitted clip keeps the full image. Older scenes remain readable. Earlier editors do not preserve the new animation data.

## Portable files

| Component | Bytes |
| --- | ---: |
| Meridian.exe | 2,136,576 |
| meridian-cli.exe | 4,608 |
| Three license notices | 3,225 |
| Complete folder | 2,144,409 |
| Meridian-0.3.0-win64.zip | 1,091,855 |

The folder grew by 104,448 bytes relative to [0.2.1](release-0.2.1.md). These sizes exclude projects, operating system components, build products and the local office. The archive SHA-256 is `78fe9f2191db60f2d120c373d93e0f5cc2b5d1567f275dad06feb417c1a74e96`.

## Verification

- The [Release suite](evidence/0.3.0/ctest.txt) passed all 32 tests with zero skips. An extracted archive in a Unicode path passed [383 checks in 73 command-line invocations](evidence/0.3.0/cli.txt). Every extracted file matched the staged build. Two native 1,422 × 853 startup back buffers from the build and extracted editor had SHA-256 `4db76ac5fca35e7b4f0299ed02d8eabff36d85d4a89672561f316c7cad77c34d`.
- The CPU fixture passed 15,625 sprite checks. On both the AMD integrated adapter and Windows WARP, 5,334 [sprite assertions](qa-sprites.md) passed. Among 113,922 covered pixels the cell-bleed check found no mismatch. The 14-frame H.264 probe measured peak decoded luma error of two codes. The [first failures and controlled retest](evidence/graphics/20261229-085607/README.md) remain available.
- An [additional regression](evidence/0.3.0/coverage.txt) showed translucent solid boxes could contribute both faces after removing flat depth. Hardware back-face culling now applies to the convex primitives in flat scenes. A separate two-part, two-instance GLB fixture checks internal occlusion, layer isolation and object IDs. Each driver passed 77 image and material checks and 59 surface and lighting checks.
- All 19,321 layer assertions passed across 4,096 five-row selection, lock and ordering cases. The editor suite passed 312 ordinary checks and 381 in capture mode. All 23 native screenshots matched the prior visual review byte for byte. The [independent workbench suite](qa-workbench.md) passed 936 assertions. Coverage includes offscreen sheet compatibility, clip sharing, undo, keyboard entry and timing. Physical input, cross-monitor transitions and long editing sessions remain outside these tests.

Flat 2D views of sprites and built-in shapes save four bytes of logical depth storage per internal pixel. At 1,920 × 1,080 that is 8,294,400 bytes. If an imported model needs its own depth, the view reserves the normal 3D budget. [Target accounting](shading.md) excludes driver allocation and alignment. Atlas cells use the base image level to avoid sampling neighbors. Distant subpixel cells can still alias. No sustained frame rate or visual parity with a production engine is claimed.
