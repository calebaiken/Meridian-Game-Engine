# Independent native project package review

**The 0.4 Windows development build passed all 526 independent assertions across nine groups.** The central run on 2026-12-30 at 03:24 UTC took 9.18 seconds. All 43 rejected exports preserved the directory inventory, including the overlength destination. The [native package test](../tests/qa-package.cpp) uses an exclusively created Windows scratch directory. The player and two notices are inert byte fixtures. The test never launches the player.

## Original Windows runs

The central CTest run on 2026-12-30 at 02:53 UTC recorded 398 assertions across eight groups, zero failures and 7.36 seconds elapsed.

| Check | Observed result |
| --- | --- |
| Sequence export and retry | Both produced 15 references to 11 files, 50,162 media bytes and 52,979 total bytes. |
| Empty simulation | Zero assets and 1,017 total bytes, with both required folders. |
| Relocated playback | All 46,080 RGBA pixels matched across three WARP frame pairs. All 12 object picks matched. |
| Relocated media | All 24,000 PCM samples matched and the HDR panorama decoded at 4 × 2. |
| Failure containment | All 42 rejected exports preserved the directory inventory. Correcting the sprite grid allowed a retry at the same output path. |

The first restricted run failed during fixture setup. The companion test reported access denied when creating a hard link. Each independent group reported an exception after its first setup assertion, with zero rejected exports exercised. The Windows run retained the hard-link requirement and used the same recorded test binary.

The separate builder test in that Windows run reported a missing GLB animation. The original [skin fixture](../tests/rig-fixtures.hpp) had five channels grouped into four clips. Its final rotation shares the fourth clip with a translation. Selecting zero-based clip 4 was out of range. The independent fixture selected clip 0 of one and separately verified rejection of clip 1. After the builder added an actual fifth clip, the 02:58 UTC run recorded 190 passing builder checks and the same 398 passing independent assertions.

### Build identification

The recorded SHA-256 of `test-qa-package.exe` matched the file checked after the Windows run. The test source matched the copy saved before integration.

| File | SHA-256 |
| --- | --- |
| 02:53 UTC `test-qa-package.exe` | `558672222eb9989a987544bc6600c6ecf32cb4cdf251af5b4c995e29ba70bf7f` |
| Original `tests/qa-package.cpp` | `ee02ac65423c33787d4cfccaff949454ec3a430a6b8a1ae4feb9b8edc999f623` |
| 02:53 UTC CTest log | `b3687ed621a6aa528f029c6a4a3a872f47d81df2e4c18733ac898bdf9d4dcd4d` |
| 02:58 UTC `test-qa-package.exe` | `a486c25b8e51ed1bcfb70e38919120ee5ff9eea52a3a81aa16d15b42a798046a` |
| 02:58 UTC CTest log | `eb20a0bfac01e6bf1a3fddfaef84c370046c9dec5bccf6f7c04f1418d567986a` |
| 03:24 UTC `test-qa-package.exe`, checked after the run | `97386b4607cd2dc6e7237e43a2238d93f2f4106df6bdcee449ebdd7131eb9e4a` |
| Expanded `tests/qa-package.cpp` | `e613702a3d35d0c7e2f86a1a016ff171628d0a9c55fdb63bf5fe24130fb93663` |
| 03:24 UTC CTest log | `9636b4141f5ee2a0c7953e75d3000eb5d727402a9bc452822dc04bac4970c804` |

## Added Windows path boundary

The additional group used a nested, 185-unit absolute parent. All lengths below count UTF-16 code units without the terminating NUL. The folder name includes a supplementary Unicode character, which takes two units. The run repeated all original cases, including the full rendering and audio comparisons.

| Path | Length | Result |
| --- | ---: | --- |
| Previous temporary name and longest notice | 266 | Calculated from the original implementation |
| Requested directory with a redundant `route/..` | 241 | Normalized to 232 before measuring files |
| Finished `licenses/cgltf-LICENSE.txt` | 259 | Published the full sequence, verified every file, then loaded its scene, image and HDR |
| Same notice in a sibling with one extra unit | 260 | Rejected the export, reported both lengths, suggested a shorter path and left the earlier package untouched |

The old temporary name used 53 units. Two separators and a 26-unit relative notice name add 28 more, giving 185 + 53 + 28 = 266. The intended destination name uses 46 units, bringing the final notice to 259.

A separate [builder case](../tests/package.cpp) leaves space for a single-character temporary name. It occupies 34 alphanumeric neighbors and reserves X for the destination. With only Y free, 64 uniform random draws with replacement would miss Y about 16.5% of the time. The revised search visits each candidate once. An independent enumeration checked all 36 starting offsets against the fixture and found Y each time. The 03:24 UTC run recorded 351 passing builder checks, including actual publication under 181- and 230-unit parents.

## Successful package

- Exercise Unicode in source, destination, relocated folder and scene metadata. Require `MeridianPlayer.exe`, two notices under `licenses/`, `main.meridian`, `playback.txt` and an `assets/` directory. Compare the player, notices and all media byte for byte. Reject extra files, extra directories and external paths.
- The primary fixture contains 15 references to 11 separate files. The two visible sprites have the same basename and different pixels. A hard link and repeated references must reuse one copy. An independent file containing the same bytes as another must remain distinct. Every output file must have just one hard link. All reported file and byte counts must match a fresh directory traversal.
- Check names and lowercase extensions in first-reference order. The sky is `a1.hdr`, the first two sprites are `a2.png` and `a3.png`, the GLB is `a5.glb`, and both audio clips use `a7.wav`. The unused albedo is `a11.png` even though its bytes match `a3.png`.
- Restore only the original path strings in a copy of the packaged scene and compare every serialized scene field. The output scene must use package-relative paths. The source scene and input files must remain unchanged. Verify the exact playback mode for both simulation and sequence.
- Move the finished directory, hide the original input and player paths, and load the relocated scene with a new WARP renderer. Require identical RGBA output before and after relocation. Include known sprite colors and pick IDs to reject two equally blank images. Decode the packaged WAV and HDR inputs separately.

## Failure containment

The original 42 rejections below and the additional length case each compare directory names, file contents and file modification times under the private root. Each must throw, preserve that inventory and leave no partial package. Scratch cleanup failure also fails the run.

| Attempts | Condition |
| ---: | --- |
| 8 | Existing project accessed directly and through a parent segment, ordinary file, file as parent, source folder, absent parent, empty directory and complete package |
| 10 | Missing visible and disabled sprites, model, overridden fallback, normal, ORM, emission, unused albedo, audio and sky. Require the owner and filename in each diagnostic. |
| 8 | Missing or empty player and notices, exclusive lock on a notice or an unused map |
| 9 | Five malformed inputs, out-of-range GLB animation, mismatched sprite and material grids, stale path on a primitive |
| 6 | Empty sprite path, relative map, embedded NUL, folder named like a PNG, valid image linked with an unsupported extension and a PNG hard-linked as audio |
| 1 | A disabled sprite with a two-row image and a three-row grid, checked after collecting all the media |

The last attempt places a separate folder that resembles a temporary package beside the target. After the failed export the test retries the same destination with a valid grid. Both attempts must preserve the unrelated folder. The retry uses a parent segment in the destination and a different spelling of a shared map path. The suite never injects a file into the active staging directory. See the separate [publisher interference test](package.md#reproduction) for that case.

## Relocation measurements

The camera spans six world units vertically over 96 rows. The two sprite centers project to columns 48 and 112 at a width of 160. The expected center colors are red and blue at time zero, green and yellow after half a second, then red and blue at one second. The two centers must pick IDs 1 and 2 in all six renders. The three pairs of full images must agree byte for byte.

The independent Media Foundation reader checks 24,000 mono PCM16 samples from the relocated WAV. Only zero-based sample 12,000 may be nonzero, with value 1,024. No speaker is opened. The HDR file must decode to four columns and two rows.

## Reproduction and limits

After building the intended Release target, run `build\out\Release\test-qa-package.exe` on Windows with a local temporary folder that supports hard links. The path test needs room to extend its unique scratch root to exactly 185 UTF-16 units. A root longer than 183 units fails fixture setup. This review does not establish installed-player startup, interactive playback, command-line behavior, arbitrary network volumes or recovery from a power loss.
