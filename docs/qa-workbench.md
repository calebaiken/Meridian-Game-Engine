# Independent editor checks

Mae, Lead Editor QA, owns the independent editor verdict. Iris maintains the editor implementation and its test suite. The verdict applies to the stated binaries.

## Editor verdict for 0.2.0

**Pass for the Windows x64 Release binaries below.** On December 29, 2026, the independent retest finished at 07:52:18 UTC and native startup finished at 07:52:37 UTC. All five invocations returned exit code 0. I found no unresolved defect in the workflows exercised. The project version, both Windows version strings and both numeric version resources agreed. The [console output](evidence/workbench/console.txt) records the results. All 80 [recorded inputs](evidence/workbench/inputs.csv) kept the same SHA-256 hashes throughout.

| Executable | Built UTC | Result |
| --- | --- | --- |
| `Meridian.exe` | 07:47:20 | Hidden native startup opened the four-object material inspection scene |
| `test-editor.exe` | 07:48:37 | 209 ordinary checks and 260 checks with 17 captures |
| `test-qa-workbench.exe` | 07:50:05 | 843 independent assertions |
| `test-scene.exe` | 07:50:35 | 100,000 objects saved and reloaded in 1,790,352 bytes |

The two editor test modes overlap. The capture run adds three checks for each image. Fourteen PNGs matched previously inspected captures byte for byte. I inspected the new compact lighting panel and the updated bloom and preview captures at their native sizes.

The separate native startup used `--snapshot` on [the material inspection scene](checks/materials.meridian). The executable exited normally. The 1,422 × 853 back buffer showed the hierarchy, matte platform, gold cylinder, red sphere, blue box, shadows, controls and the **Scene opened** status. Both the project file and application retained their original bytes.

| Artifact | SHA-256 |
| --- | --- |
| `Meridian.exe` | `4ba4c976e1939204c2228f69a14e215f576480da3e1ca87dfec535679d0bac21` |
| `test-editor.exe` | `c09f700f8e09ce4f27ce2934ce3b9765440368e0f9b51684c9835d5c0d0a25d4` |
| `test-qa-workbench.exe` | `eba9c169b66c7afe9ef04ac78b8b1cf700b91dec3e0366e6650f092edaba13ed` |
| `test-scene.exe` | `2c8cf2995328aacdef47df3c3c926d30bee0d908087656c94d3f5f6f43d88ce4` |
| `Meridian-0.2.0-win64.zip` | `5cf9e6d21e1837e33026a3dd04eb0beb2f032ff90e0b65294afbc2989ecae5bf` |

**Portable startup passed.** I verified the 1,016,092-byte ZIP and extracted all five files into a new local directory. Their CRC checks passed. The 1,985,177 extracted bytes matched the staged directory, the two built executables and the three original license files. At 07:55:16 UTC I launched the extracted editor in a separate working directory using a copy of the scene. It exited with code 0 and produced a snapshot identical to the Release back buffer. I verified the executable, archive, extracted files and both copies of the scene again after startup.

**Limits.** The native snapshot uses a fixed layout and the executable can choose either hardware or software rendering. The image does not identify the adapter. Physical mixed-monitor transitions, IME placement, OS file-picker interaction and sustained editing under load remain unverified here.

The [workbench regression executable](../tests/qa-workbench.cpp) exercises the native studio with Dear ImGui keyboard and mouse events, keyboard navigation enabled and a Windows WARP Direct3D 11 device. It uses its own scene fixtures, expected values and event sequences. Its only temporary project is a new process-specific local directory.

## Coverage

- Compare object orientations with scalar plane rotations in double precision. Check each basis vector and group position to a Euclidean tolerance of 0.00002 as the rotation traverses multiple turns. Include hidden objects and exclude locked objects when computing the editable center.
- Verify canceled edits against the original serialized scene. Test duplicate track offsets and cuts, branch replacement after undo and a full 64-step undo and redo chain.
- Save and reopen a Unicode scene filename. Isolate changes to the file timestamp, length and presence. The direct save must preserve an external change and leave the working copy dirty.
- Exercise a group inspector drag, F11, Escape, command palette arrow navigation, a locked transform track and cinematic framing at a compact 904 × 571 client size.
- Submit an exact ID from the hierarchy filter. Check that pan, cursor-centered zoom and framing leave a valid scene at the coordinate limits.
- Keep one document open while the display scale changes. Pick off-center objects, translate the pair, undo and redo, then lose focus during a second drag. Verify that the second gesture is canceled and the authored edit survives.
- Reuse the same object ID and logical pointer position across a document replacement within the double-click interval. Check the first pick, genuine double-click framing, its undo and a pair of clicks separated by a focus change.
- Erase the name of an assigned shared material, press Enter and verify one undoable fallback to the material ID. Restore the Unicode name with undo, then redo, save and reopen the fallback name and object reference.
- Link a local 4 × 2 Radiance panorama in a saved project, drag Sky gain, type a negative Rotation, toggle Show sky and clear the link. Check the viewport RGB values, undo and redo, the saved revision and the original HDR file bytes.
- Compare the landscape and portrait preview textures with separately rendered clean frames. A box at X = 4 should be visible in landscape and outside the portrait crop. Check that cancellation preserves the selected viewport and scene revision.
- Edit a hidden spot light’s intensity, cone angles and orientation. Leave one change available for redo, open the 2.5D lighting preview and compare the submitted texture with a separate draw that changes only the dimension. Check the original 2D camera, two animation keys, selection, history and framebuffer after closing the preview.
- Drag the Bloom and Threshold fields on an emissive box. Confirm that supported styles change their pixels and release the bloom targets on undo. Check that flat and pixel-art modes keep stored values while bypassing both controls and render passes.

## Local lighting and 2D preview

The shader changed on disk during the 07:43 UTC integration run. I repeated the tests and native startup after the rebuild. The 904 × 572 capture shows the hidden light controls at the top after switching from a scrolled surface Inspector. The compact test edited intensity, opened the modal and used **Back to 2D** without losing the pending redo. The 1,422 × 1,140 bloom capture shows the explanation and shadow status without a tooltip covering either.

I entered an intensity of 31.5, half-angles of 17.5° and 31° and a Y rotation of 3.5° on a hidden spot emitter. The Inspector exposed all four inputs without scrolling or changing the source mesh size. I undid the rotation before opening **Preview 2.5D** to leave a redo available.

The modal texture matched a clean draw of a separate scene copy with only the dimension changed. The copy had one local light and active bloom. The original 2D scene retained its camera, two keys, selection, framebuffer bytes, unsaved revision, three undo entries and one redo entry, even after Ctrl + Z inside the modal. After Escape the rotation could still be redone. Four undos returned the original document. A separate four-light fixture reported 13 shadow faces and one skipped shadow request.

| Mode | Bloom and threshold response |
| --- | --- |
| 2.5D High res and 3D Realistic | Both drags committed independently. The emissive box changed the viewport pixels. Undo restored the original frame and released the bloom targets. |
| 2D Realistic, 2.5D Pixel 16-bit and 3D Pixel 32-bit | Both drags left the stored values, frame and history unchanged. No bloom render passes ran. |

## PNG export and bright backgrounds

The editor test built at 07:11:49 UTC passed 189 ordinary checks and 228 with capture enabled. The independent executable built at 07:12:09 UTC passed 810 assertions. I inspected all thirteen captures. Group markers and object outlines agree, the command palette and both export dialogs fit, and the camera and audio labels remain distinct on the one-second timeline. The recovery panel still offers **Retry** and a clear message. The compact layouts require vertical scrolling to reach the lower Inspector controls.

For the independent preview test, Ctrl + E opened the dialog on a two-box scene with the grid enabled and one object selected. Ctrl + click and numeric entry changed the output from 1,920 × 1,080 to 1,080 × 1,920. I checked that ImGui submitted the thumbnail and compared the entire RGBA texture against a separate renderer instance drawing the same scene without overlays.

| Output | Thumbnail pixels | Visible boxes | Differing pixels |
| --- | --- | ---: | ---: |
| Landscape | 320 × 180 | 2 | 0 |
| Portrait | 99 × 176 | 1 | 0 |

Escape canceled the export. Viewport bytes, grid, selection, document content, revision and history remained unchanged. This comparison checks framing and overlay isolation using the same engine renderer. The editor suite used a different five-object scene for its two export captures.

The new dark backing made the navigation hints readable over the bright HDR fixture. The sampled luminance contrast increased from 1.62 to 12.22. I compared the brightest pixel in the first word with the median luminance on the adjacent background row, using linearized sRGB and the ratio of the brighter luminance plus 0.05 to the darker luminance plus 0.05. This is a local measurement on one scene.

## HDR and shared materials

The editor executable for testing built at 07:01:50 UTC passed 172 checks in ordinary mode and 208 with twelve PNGs. The independent test built at 07:02:01 UTC passed 789 assertions. The application executable and the scene suite at that time predated the new release, so this result applies only to the two editor tests.

The independent HDR fixture looks along +Z at equal red and blue halves of a panorama with a uniform green channel. The grid is off. These are actual 8-bit RGB values read at the viewport center on WARP.

| Input | R | G | B |
| --- | ---: | ---: | ---: |
| Open the linked scene | 197 | 96 | 197 |
| Drag Sky gain 38 logical pixels to the right | 213 | 118 | 213 |
| Enter −37.5° for Rotation | 152 | 118 | 230 |
| Turn off Show sky | 35 | 107 | 42 |

Gain increased all three channels. Rotation favored blue and kept green unchanged. Hiding the sky restored the green backdrop. Undo and redo restored the corresponding RGB triples exactly. This checks the inspector and redraw path at one pixel. It does not measure lighting accuracy on surfaces.

I also verified that erasing the assigned material name produced **Material 42**, undo restored the Unicode name and redo preserved the reference across save and reload. The 07:02 capture of the animated mesh showed the raised pose at 1.00 s. The HDR panel fit the 1,422 × 1,100 client, including the Unicode filename, visibility checkbox and both numeric fields. The white navigation text was hard to read against the bright panorama. I reported this to Iris.

The three compact captures retained the centers below to the same precision. The rendered red channel of the box changed by one byte, from 194 to 193. I checked the center color against the authored RGB within one byte per channel and measured the contiguous fill using that capture’s exact color.

## Display scaling review

On December 29, 2026, the 06:33 UTC Release binaries passed 177 editor checks with capture enabled and 726 independent assertions. The editor rendered ten PNGs. I inspected them at their native sizes. The 904 × 572 logical client kept the toolbar, row controls, colored XYZ labels and footer visible at each scale. The hierarchy and footer shorten long Unicode names with an ellipsis. In this build, the inspector’s single-line name field can clip part of the final visible glyph. The full hierarchy name remains available on hover.

| Display scale | Client pixels | Viewport pixels | Selected surface center in logical units |
| --- | --- | --- | --- |
| 100% | 904 × 572 | 455 × 438 | (422.50, 323.00) |
| 125% | 1,130 × 715 | 569 × 548 | (422.40, 322.80) |
| 150% | 1,356 × 858 | 683 × 657 | (422.67, 323.00) |

I measured each PNG along the horizontal and vertical lines through the expected box center. For each axis I took the midpoint of the first and last pixel centers matching the fill color `#C26B7A` and divided by the display scale. The largest per-axis difference from the expected (422.5, 323) was 0.2 logical units. This checks the placement of the rendered geometry independently of the event assertions.

### Input regression found during the review

The 06:40 build passed 744 independent assertions, including the new live-document test through 100%, 150%, a 200% display constrained to 125%, full 200% and back to 100%. The 125% capture showed the corrected inspector name with an ellipsis. Editing and undo restored the full Unicode string.

That edit exposed a separate timing issue in the editor suite. A drag at 125% began at logical position (424, 324). The first pick in the next document at 150% landed at the same logical point approximately 217 ms later, inside ImGui’s 300 ms double-click interval. The combined selection and clean-state assertion failed twice with capture enabled and once without. The independent `viewportClicks` regression separates selection from the camera’s state and exercises the interval directly.

**Resolved in the 06:46 UTC retest.** The editor passed 183 checks with capture enabled. The independent executable passed 759 assertions. A fresh document and a focus change each broke the click sequence. Two ordinary clicks on the same object within one document still framed the object in both the viewport and the hierarchy. Ctrl + Z reversed the viewport framing without clearing the selection. The refreshed captures show the full Inspector field border and an ellipsis following the last complete glyph at 150%.

These tests use simulated framebuffer scaling and ImGui events. They do not exercise OS monitor transitions, native IME positioning or hardware pointing devices.

## Earlier file and navigation retest

**Passed on December 29, 2026.** At 06:16 UTC I ran the Release editor test built at 06:13:59 UTC and the independent test built at 06:15:10 UTC. Both returned exit code 0. The editor reported 142 checks with capture enabled, and the independent suite passed all 726 assertions. The previously failing Enter, pan, zoom and framing cases all passed.

I inspected the seven native WARP captures. The gold primary and rose secondary outlines are visible on the objects and match the hierarchy row markers. The inspector labels X, Y and Z individually. At 920 × 610, the header, tool icons, numeric values and navigation hints remain legible. The lower inspector settings require scrolling. The command palette, export dialog and light controls fit their panels.

The recovery test deliberately asked the renderer for a 16,385 × 64 viewport. The captured panel identifies the viewport failure, offers **Retry** and explains that scene editing remains available. The suite verified that clicks cannot hit stale geometry, an explicit retry restores drawing, hierarchy edits and undo still work, and a failing preview preserves the unsaved scene.

The separate Release scene test also passed. Its mostly default 100,000-object fixture saved and reloaded in 1,790,264 bytes, including the tested material, light, transform key and Unicode overrides. A reduced byte budget forced a refused write and verified that the old file remained byte-for-byte intact. At that point I had inspected the material-name fallback in source. The 07:02 retest exercised it through the Inspector.

## Reproduction

After building the Release tests, run these commands from the repository root. Choose a fresh capture folder for each run.

```powershell
.\build\out\Release\test-editor.exe
.\build\out\Release\test-editor.exe --capture qa\editor-retest
.\build\out\Release\test-qa-workbench.exe
.\build\out\Release\test-scene.exe
$release = 'build\out\Release'
(Get-Item "$release\Meridian.exe").VersionInfo | Select-Object ProductVersion, FileVersion
Get-FileHash -Algorithm SHA256 -LiteralPath "$release\Meridian.exe", "$release\test-editor.exe", "$release\test-qa-workbench.exe", "$release\test-scene.exe"
```

## Initial findings

The initial review used the December 29 integration libraries built before 05:18 UTC. The original editor suite passed 108 checks with UI capture enabled. The independent suite passed its first 725 assertions. The final navigation assertion exposed four regressions.

| Action | Observed on the initial build |
| --- | --- |
| Ctrl + F, type #3, press Enter | The single matching row stayed unselected. |
| Right-drag 200 pixels left from a flat camera at X = 999999 | The camera exceeded the allowed coordinate range. |
| Wheel up off center at X = 1000000 with a span of 10000 | Camera and target exceeded the coordinate range. |
| Frame a selected object at Z = −1000000 in the flat view | Camera and target coincided. |

Each camera fixture passed scene validation before the gesture. The final assertion collects all four results so one failure cannot hide the others. Physical input devices, OS file dialogs, hardware GPU behavior and long editing sessions require separate evaluation.

## Force fields and portable editor for 0.2.1

**Passed on Windows x64 on December 29, 2026.** The final editor retest finished at 08:48:36 UTC. All 84 recorded inputs retained their SHA-256 hashes. The product and file versions agreed with the project version, including the numeric Windows resources. This check covers the 0.2.1 targets and excludes later sprite work.

| Executable | Built UTC | Result | SHA-256 |
| --- | --- | --- | --- |
| `test-qa-workbench.exe` | 08:46:26 | 871 independent checks | `bc4f5cda1562407c0e4c11e739e121f7af56358863269a4e19943076835cf895` |
| `test-editor.exe` | 08:46:21 | 245 ordinary checks and 302 checks with 19 captures | `eb859312813f8ba903d9b2f326e58b1eca3a24298541a9eca90f8a46ceac6555` |
| `Meridian.exe` | 08:46:19 | Both native startup checks passed | `21dea8d9870b2aeb17de45aa02f5d80b8a23840bbf607df8917772687d447920` |

All 19 PNGs decoded and matched the run manifest. I inspected the revised 1422 × 853 and 904 × 572 field views. The planar center and direction controls now show only X and Y. The guide measurements below still agree within 0.8 pixels. The editor regressions cover retained depth during planar picking, framing, dragging, cancellation and undo, and restoring depth editing in 3D.

The SHA-256 of `Meridian-0.2.1-win64.zip` was `439ff358b1b06e00b8a9004b4a86a43fc918ecccae44e9b08b425a3bfd75c7be`. CRC verification and fresh extraction passed. All five files matched the staged folder. Both executables matched the Release build and the three licenses matched the cgltf, ImGui and JSON originals.

At 08:49 UTC the build and freshly extracted editor each opened a copy of `docs/checks/materials.meridian` in hidden snapshot mode. Both returned 0 and produced byte-identical 1422 × 853 BMPs with SHA-256 `e162b8f626c0c8097ce0234e1ef02700f63ff1b6b27b58fcf66867abd43f76c6`. The scene bytes remained unchanged. Physical monitor scaling, hardware GPU behavior and a long interactive session remain unverified.

### Earlier field checks and findings

**Passed on the December 29, 2026 development build.** Both Windows x64 Release processes returned 0 at 08:31 UTC. The results below apply to this pair of test binaries and are separate from the archived 0.2.0 results above.

| Test | Built UTC | Result | SHA-256 |
| --- | --- | --- | --- |
| `test-qa-workbench.exe` | 08:29:03 | 871 independent checks | `4490ddf628a8eb33a32021cf0c4e49117eceeecc75820dcce968b9854946ec64` |
| `test-editor.exe --capture` | 08:28:55 | 278 checks and 19 PNGs | `ddbd44325166cbacc6652610a1e18a6934505af9c9cc199e878aaeb922d71be5` |

The native ImGui checks use keyboard and pointer events at 1422 × 853. They exercise the Physics tab, field creation, signed strength entry, radius and feather adjustment, enable and disable, duplication, deletion, search and saving to a Unicode path. A field and an object share ID 1 so that an incorrect shortcut target changes a measurable result. Undo and redo restored the saved values and the corresponding dirty state.

Source review found that a matching field could leave a “No matches” message in the hierarchy and Enter ignored field results. Iris corrected the filter before this run. Searching for `InVeRsE` selected the matching field. Searching for `#1` with a shared ID retained object priority.

The simulation check edits a directional field in 2.5D with global gravity and damping set to zero. Two input frames at 240 Hz followed by a pause should produce one 120 Hz physics tick. The direction (3, 4, 12) projects to (3/5, 4/5). At −15 m/s² the eligible body should gain (−0.075, −0.1) m/s within 0.000001 m/s per component. A second body lies inside the same disk but belongs to a different category. Its position and velocity should remain unchanged. Both bodies have a zero collision mask. The test also checks depth preservation, blocked edits while paused, Escape and subsequent undo.

A separate call to the editor's dimension change handler checks that a 3D direction with no XY component cannot silently change the scene, camera, selection or history when switching to 2D.

All 19 WARP captures decoded and matched their recorded hashes. Twelve matched the earlier reference byte for byte. I inspected the other seven, including both new field views. With a 10 m camera span, the 2.5 m radius and 1.5 m inner feather boundary should project to 179.75 and 107.85 pixels in the 719-pixel-high viewport. At 438 pixels high they should measure 109.5 and 65.7 pixels. Sampling ring crossings above and below the center on a line 15 pixels to the right gave a maximum absolute error of 0.8 pixels. The compact inspector displayed a Z component beside the planar direction controls. The solver correctly ignored it. I recommended a hint explaining when Z applies.

The final 0.2.1 retest above confirms the revised planar controls and portable startup.

## Sprite sheet authoring under development

**Passed on the December 29, 2026 development build.** The Windows x64 Release retest finished at 09:25:07 UTC. All 936 independent checks passed in 6.62 seconds, including 65 sprite checks. The process returned 0 and all 14 monitored files retained their SHA-256 hashes throughout. This result applies to the native WARP editor test harness and is separate from the verified 0.2.0 and 0.2.1 packages above.

| File | Modified UTC | SHA-256 |
| --- | --- | --- |
| `test-qa-workbench.exe` | 09:23:00 | `e1c144912665b11b2e0eb04edc93e3f4ccf9acdb70aed17fc2ae1b6d781c7b77` |
| `tests/qa-workbench.cpp` | 09:18:14 | `17c4d30009c5d7f265864f88109f6313e6394114cc3156c7d6957babe59cd2c1` |

### Initial sprite build

At 09:05:17 UTC the first Windows x64 Release test returned 0 in 5.25 seconds. All 927 independent checks passed, including 56 new sprite checks. The twelve monitored files retained their SHA-256 hashes throughout.

| File | Modified UTC | SHA-256 |
| --- | --- | --- |
| `test-qa-workbench.exe` | 09:04:19 | `da72c9951915ed301ba01d8852fb3fdeacb5e7b1997f506e78ac3b2e46a1142c` |
| `tests/qa-workbench.cpp` | 09:03:18 | `ac3687944f9209c1d5b2110c55eb12c3002e40955ce4fe4c37fab740c9437c14` |

The scene uses two sprites, a shared clip and a 16 × 8 PNG generated in the test directory. The eight colored quadrants distinguish cell changes from horizontal and vertical flips. Applying three columns to a 16-pixel sheet displayed an error and left the scene, history and file intact. Escape discarded the draft. A valid edit lengthened the first hold for both sprites in a single undo step.

Locking the other sprite blocked an indirect timing change. **Make a copy** preserved the draft on the editable sprite and left the locked sprite unchanged. Undo removed the copy and restored the shared binding without unlocking the other sprite.

Typing a speed of −1,000 bounded it to −100. Undo restored the original speed. The second sprite then received both mirrors, a speed of −1, an offset of 0.75 seconds and a disabled loop. Each action produced a separate undo record. Saving and reloading preserved both bindings and left the source PNG bytes unchanged. Detaching kept the mirror flags. Reassignment reused the clip and undo restored the saved revision. An unused clip with 128 frames confirmed the undo budget includes the name and frame storage.

At four ticks per second the edited sequence holds cell 0 for two ticks and cell 1 for one tick. The left sprite loops forward. The right sprite starts at 0.75 seconds and runs backward once. The top-left quadrant of each sprite in the cinematic viewport matched these colors within two display codes per RGB channel.

| Playhead in seconds | Left | Right |
| --- | --- | --- |
| 0 and 0.25 | Red | White |
| The nearest double below 0.5 | Red | Yellow |
| 0.5 | Cyan | Yellow |
| 0.75 and 1 | Red | Yellow |
| Back to 0.25 | Red | White |

### Native sprite controls

I verified that all 22 PNGs supplied by the separate editor run decoded successfully. The 1422 × 853 sheet showed three holds of 29, 13 and 1 ticks at 100 Hz. The highlighted cell and its frame 3 thumbnail had the same most common RGB value, (237, 163, 100). At 0.290 seconds the cinematic viewport showed frame 2, cell 7, with the expected (81, 143, 136) color.

At 904 × 572 the inspector kept both mirror controls and Loop on one line, with Speed, Offset and Fit cell visible. Its first cell matched the expected color within one display code per channel. The compact sheet footer had an interaction test. This capture set showed the compact inspector and the full-size sheet. Hardware display scaling and portable startup remain outside this development check.

### Compact sheet and image handling

The next Windows x64 build of `test-qa-workbench.exe` at 09:15:07 UTC had SHA-256 `fb21f9591e957c4a584c6e3f3304fba55190d5911f43b900ddd5f00c65ebfa3a`. It passed the same 927 checks at 09:16:04 UTC. The separate editor run passed 289 ordinary and 358 capture checks. All 23 PNGs decoded. The 22 existing views matched the previous run byte for byte. The added 904 × 572 sheet showed all eight cells, the selected thumbnail, all three holds and the four footer actions without clipping. The selected first cell and its thumbnail both measured RGB (178, 89, 111).

The editor suite covered opening a sheet outside the camera view, retaining its preview across cache eviction, reporting a missing image and removing an unused clip while protecting a hidden locked binding. Source review found a gap in the assignment path. The editor could accept an incompatible grid when the renderer had never loaded the image.

### Corrected offscreen assignments

Iris added an image dimension check on assignment and shared grid edits. Nine additional assertions passed on the 09:23:00 UTC binary.

- An offscreen 16-pixel image rejected three columns, accepted two and stayed out of the GPU texture cache. Undo restored the full image.
- A visible 16-pixel image and an unseen 10-pixel image shared a two-column clip. The editor rejected a change to four columns, displayed an error inside the draft and preserved the camera, selection, history and authored scene. The second texture remained outside the GPU cache.
- With no sprites left, the command palette opened the unused clip dialog. Deleting its sole entry created one undo record. Undo restored all 128 frames, the clip name and the clean document state.

The 23 visual captures above preceded the metadata correction. The final retest exercised the correction through native editor interactions and state checks.

## Portable project export for 0.4

**Editor signoff for 0.4.0 on Windows x64 Release.** The central run completed at 03:27:02 UTC on 30 December 2026. All 39 suites passed. The editor recorded 358 regular checks, 442 checks in a separate capture run and 976 independent checks. The capture count includes regular checks. The independent result includes the long destination and both Escape cases below. No unresolved editor defect remained in the tested paths.

I checked the command paths and results in the release log and computed these SHA-256 hashes from the test binaries after the run.

| Executable | Built UTC | Regular run | SHA-256 |
| --- | --- | --- | --- |
| `test-qa-workbench.exe` | 03:24:38 | 976 checks in 6.21 s | `c14acb52223ef54b302b4a44ce32a3e0424cef64a8e0f7a81653ff93ba55a197` |
| `test-editor.exe` | 03:21:32 | 358 checks in 5.34 s | `b322159d038f5e93d6b9cd7ed6beb07828b42e08d611a3f4ff8d60088a27b9f6` |

**Archive identity.** I verified the 1,727,739-byte `Meridian-0.4.0-win64.zip` against its staging record. Its SHA-256 was `01da7820abedc28b507e3339e15bca57c2aab6a326cf2b868a4e330c5573706d`. All six entries were unique and matched the staged files. The three executables matched the build and the player suite’s release hashes. The three license texts matched the vendor originals. Both the editor and player reported file and product version 0.4.0. This was a read-only archive check.

### First integrated editor run

**Both native editor suites passed on Windows x64 Release.** I reviewed Astra’s central CTest log from 30 December 2026 at 02:58:46 UTC and verified both executable hashes against the run manifest. The independent suite added 37 assertions to the earlier 936.

| Executable | Built UTC | Result | SHA-256 |
| --- | --- | --- | --- |
| `test-qa-workbench.exe` | 02:57:18 | 973 checks in 5.35 s | `94f52735bf8e0d62985499a6322b8567620f9415e5e59ea4fd6a8edc60f61a7d` |
| `test-editor.exe` | 02:57:09 | 353 checks in 5.09 s | `e393c65b24cdc0cdf62ef05d7f817c9fc5f9f894cb3b635b9ecf927f9a1bf205` |

The independent test in `tests/qa-workbench.cpp` opened Portable project from the command palette in a 1422 × 853 editor. Its saved source had an unsaved clip assignment and mirror, a redoable edit and a paused timeline.

- A 16 × 8 displayed sheet accepted a two-column clip. An inactive 9 × 8 fallback travelled with the project without constraining that grid.
- The test entered a Unicode name and selected Sequence. Undo, Save and a simulated PNG drop left the open document unchanged. Both submissions rejected a second request before the result was polled.
- Moving the fallback offline produced an inline error naming the sprite and file. Only the original scene and two images remained in the test directory. Restoring the image allowed a retry in the same dialog.
- The report counted two images across three references. The asset and total byte counts matched the published files. The player and both licenses were present, and the mode marker contained exactly `sequence` followed by LF.
- After accounting for relocated paths, the bundled scene matched the unsaved authored document. The original document’s bytes, modification time, revision, history, selection and paused pose survived. Redo and Undo still worked.
- With both original images offline and the editor texture cache cleared, `Playback` started the right sprite at x = 1.5 and put it at x = 1.75 after 0.25 seconds. The cyan and magenta samples matched, and the entire WARP frame matched the paused editor frame byte for byte.

The broader run passed six of seven suites. The separate `qa-transport` audio recovery test failed after 125 checks. At 03:13:12 UTC a separate retest passed 3,127 transport checks and both hidden player window modes. The independent editor test itself covers the editor and playback library in one process. The Windows folder picker, clipboard, opening Explorer and launching the standalone player are outside its scope.

### Escape during export

Both timing assertions passed in the final run. The test waited up to 30 seconds for the real export worker without consuming its result. It then sent Escape on the first frame able to display the result. The editor received the key and kept the dialog open. The missing-image error and the successful report each remained available after key release.

### Preliminary dialog captures

Two capture runs on 30 December 2026 produced different outcomes.

- At 03:08:17 UTC the preview stopped after `project-error.png`. The console could not print Ω with code page 1252, so the underlying native diagnostic was lost. The success and moved-folder views were absent. The 122-character temporary root and the process ID in the capture put the original staged license path at 261 UTF-16 units. That is consistent with a path-length failure. The traceback alone cannot confirm it.
- At 03:08:58 UTC the shorter local run completed 442 editor checks and produced 28 PNGs. I compared them with the earlier 23-image set. Twenty-two were byte-identical. The updated command menu showed Portable project. I inspected the five new views. The normal dialog and 150% compact view kept the folder controls, both modes and the footer visible. The collision message left the name selected for correction. The report showed one asset from two references. The compact moved-folder error fitted below the totals and above the buttons.

The Simulation explanation in the first successful capture incorrectly grouped audio with disabled animation tracks. Iris corrected the text to reflect scene audio in Simulation and shortened the builder’s temporary path.

### Revised dialog review

At 03:21:55 UTC the release editor test passed all 442 capture checks in the original test environment with the shorter builder fixture. All 28 captures were present. The 23 views outside the project dialog matched the previous complete run byte for byte.

I reviewed all five changed views. The Simulation text correctly includes scene audio. The radio controls had visible outlines in both modes. Their selected centers measured RGB (225, 155, 173), with the other center at (21, 19, 25). These colors switched sides when Sequence was active, including in the 1356 × 858 capture of a 904 × 572 layout at 150% scale. The folder collision, success report and compact moved-folder warning were legible. Unicode names stayed intact, and the controls fit without overlap. These images verify the wording and layout. They do not establish audio output on a physical device.

### Long destination parent

The independent retry passed with a parent of 181 UTF-16 units. At that length the old staging name took the first license path to 262 units, while the published license path measures 218. The editor preserved the complete parent behind the shortened label. The first attempt identified the missing image, and restoring it allowed the same dialog to publish the project. No editor test folder remained. Separately, the package suite read back a 259-unit license path and rejected a 260-unit path without leaving files.

## Input actions for 0.5

### First integrated run

The two Windows x64 editor suites passed on 30 December 2026. The broader six-suite run ended at 03:41:57 UTC with one separate failure. The command-line action replay test rejected a four-tick tap result. It expected position (0.5, 1.75) m and velocity (6, 2) m/s. The first log omitted the observed values.

| Executable | Built UTC | Result | SHA-256 measured after the run |
| --- | --- | --- | --- |
| `test-qa-workbench.exe` | 03:40:56 | 1,039 checks in 5.35 s | `695855aefaf80c9ea0294479b4b7480c12114cd95eb3c5c9f2454cd4d67fe8b4` |
| `test-editor.exe` | 03:40:47 | 390 checks in 5.06 s | `463fde8bf0cf61347212eeeac1a008bec00c1e27fbf5be88de794b1040e8e38d` |

The independent suite added 63 assertions to the 0.4.0 baseline. It exercised the editor with a software Direct3D device, injected virtual key events, ImGui input and a local gamepad reader. The editor had no native window. The test did not poll a physical controller, send system input or change desktop focus.

- **Authoring.** The command palette opened the action catalog. Escape dismissed the nested picker, and F5 left the draft intact. Right arrow, Space and D-pad right applied as one undoable edit. The renamed action `Drive ## Δ` retained its numeric ID, bindings and response through Undo, Redo, save and reopen.
- **Locks and conflicts.** A disabled, locked object protected its shared action and response. Selecting a conflicting action or trigger preserved both the acceleration units and the document history. A valid choice in each menu committed one edit and retained the stored Z component.
- **Motion.** A body started at rest without gravity, damping or contacts. Holding +6 m/s² along X for 20 ticks at 120 Hz produced 1 m/s and 0.0875 m of travel. The displacement follows from summing the 20 updated velocities over the fixed time step. Each result was checked within 0.000001 in its stated units.
- **Transitions.** One press added 2 m/s. An overlapping binding, a keyboard repeat and the first release left that velocity unchanged. The final release subtracted 0.5 m/s. A complete tap between ticks delivered both edges once. Focus loss cleared a pending press without a release impulse. A held pad needed to return to neutral, and disconnecting it produced no impulse.
- **Shortcuts.** Bound Space drove the simulated body. F6 paused and resumed, and F7 advanced one paused tick. Help blocked simulation shortcuts. Space still controlled Cinematic playback, where the action did not move the body. Stopping the simulation left the authored document unchanged.

### Action controls and captures

At 03:44:01 UTC the central capture run passed 489 checks and produced 33 PNGs. I inspected all five new views, the revised command menu and the lighting inspectors affected by the additional response section.

The Gamepad search highlighted D-pad right above Right bumper. The action dialog showed the shared key, the other action’s name and the F6 and F7 shortcuts. At 904 × 572 the dialog left 27 pixels above and below. The locked inactive reference appeared first with an unlock instruction. Both response inspectors showed the action, trigger, acceleration units in m/s² and separate X and Y fields without clipping. The captures cover the editor layout. They provide no evidence of input from physical devices.

### Final editor signoff for 0.5.0

**Pass for the tested Windows x64 editor workflows.** The release run completed at 03:49:48 UTC on 30 December 2026. All 47 suites passed. The 1,039 independent checks took 6.65 s, and the 390 regular editor checks took 5.14 s. Both binaries retained the SHA-256 values above. The separate capture run’s 489 checks include the regular checks.

The replay fixture retained the same expected poses. It now allows up to 0.000001 m of planar position error from floating-point substeps and still checks velocity and depth exactly. It also checks numeric types, finite values, stored IDs and response references. All 260 replay checks passed across 50 launches.

I read all six entries of the 1,851,566-byte `Meridian-0.5.0-win64.zip`. Its SHA-256 was `15622300c08e95fd10111b6e6afe52a88cdfc792a7de3a9a3de02384ecdc00e2`. Every entry matched the staging record and installed file. Executables matched the build and release log hashes. License texts matched the vendor sources. The staged editor and player reported file and product version 0.5.0. I did not launch the archived executables.
