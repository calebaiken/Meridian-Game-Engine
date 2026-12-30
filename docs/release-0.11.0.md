# Meridian 0.11.0

For a sphere or cylinder, choose **Surface → Detail → Automatic** and start with a pixel error of 1. As the object grows on screen or in a shadow map, Meridian can select a finer mesh. A smaller or more distant shape can use fewer triangles. The inspector reports the active count. **Fixed** restores the original segment count.

The [projection bound](curve-detail.md) applies to geometry before rasterization. It cannot certify the color of a pixel or the appearance of a shadow. If the shape intersects a clipping plane or the error bound is still too high at 128 segments, the inspector reports the limitation. Existing scenes retain their authored meshes. Physics colliders and imported model topology stay unchanged.

## Portable Windows x64 build

| Component | Bytes |
| --- | ---: |
| Editor | 2,539,008 |
| Player | 1,390,592 |
| Command launcher | 4,608 |
| License notices | 3,274 |
| Installed total | 3,937,482 |
| ZIP | 1,943,883 |

The installed footprint grew by 19.5 KiB over [0.10.0](release-0.10.0.md). The clean Windows checkout accounts for 49 bytes of that increase in license line endings. The [extracted ZIP](evidence/0.11.0/verified.json) matched staging before and after tests. The opening 1,422 × 853 editor frame matched the clean build byte for byte. A separate blank hidden editor used 41.70 MiB working set and 36.07 MiB private bytes, with 0.00 seconds of process CPU measured over 6.01 seconds after settling.

## Verification on 30 December 2026

- The initial build logged an I/O exception while the host volume was full, despite returning success. The clean rebuild ran in a separate folder. Its first test pass completed 77 of 78 suites successfully. One rig fixture found an existing folder named after its process ID. Fixture creation now checks and retries new names. The editor and player hashes were unchanged across this test-only correction.
- The [final 78 Release suites](evidence/0.11.0/ctest.txt) passed in 178.84 seconds. Separate native editor captures passed 651 checks. Independent inspector testing covered 242 assertions including undo, reload, selection changes and offscreen shadow casters.
- The independent geometry check sampled 246 native meshes, 7,120,930 point pairs and 20,160 silhouette directions. The largest measured ratio to the analytic bound was 0.9999922435. Those finite checks complement the derivation. On each of AMD Radeon Graphics and Windows WARP, 320 checks over 68 frames included 27 exact fixed-mesh frame matches and 30 ID probes.
- The extracted ZIP passed 5,314 checks over 481 launches. The [detail tests](evidence/0.11.0/detail.txt) observed 284, 436 and 1,052 triangles at image heights of 64, 128 and 256 pixels in the same calibration. Fixed, adaptive and packaged PNGs matched at each size.
- All six camera modes placed landmarks within 0.08 pixels of independent predictions on WARP. All 36 previous calibration frames matched on AMD and another 36 matched on WARP. Three movie exports preserved packet timing and decoded audio across shutter settings. See the [recorded checks](evidence/0.11.0/checks.txt).
