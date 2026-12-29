# Editor workbench

Open **File > Commands** or press **Ctrl + P**. Type one or more words, use the arrow keys to move through matching actions, then press Enter. Commands that cannot run in the current workspace are omitted. The toolbar shows **Commands** on wide displays and a magnifying glass beside Redo on compact displays.

## Displays and readability

The native editor follows Windows display scaling. Controls, spacing and pointer gestures use the same logical coordinates on each monitor. Text is rasterized at the active pixel density. The viewport renders to physical pixels and the **Viewport** still-image preset uses those dimensions. The separate scene rendering scale still controls internal resolution. Moving the window between displays leaves custom export dimensions unchanged.

The normal minimum client area is 904 × 571 logical units. On smaller work areas the interface uses the largest scale that fits, down to 50%. Minimizing pauses frame submission until the window is restored. Losing focus during a viewport drag cancels it.

Hover over a shortened hierarchy row, inspector name or status message to read the full text. Click an inspector name to edit the entire name. The field scrolls with the caret. The footer reports visible objects, geometry draw calls, triangles, internal rendering dimensions and physics tick rate.

## Selection and hierarchy

| Action | Control |
| --- | --- |
| Pick one object | Click its name or rendered surface |
| Toggle one object in the selection | Ctrl + click |
| Select a hierarchy range | Shift + click an end row. Ctrl + Shift + click adds the range. |
| Select projected centers | Press Q and drag a rectangle from empty space. Ctrl or Shift adds to the selection. |
| Find by name, type or exact ID | Ctrl + F, then type a fragment or use #27 for ID 27. Press Enter to select the first match. |
| Select all matching rows | Ctrl + A outside a text field |
| Frame the selection | F |
| Frame one object | Double-click its hierarchy row or press Q and double-click its visible surface |
| Show or hide | H or the eye icon |
| Lock or unlock editing | Ctrl + L or the padlock |
| Duplicate or delete | Ctrl + D or Delete |
| Clear the selection | Esc |

Right-click a row for selection commands. A lock preserves the current object, its visibility and its transform track. Simulation still runs for an enabled, locked body. Hidden objects are excluded from rendering and simulation. Selecting a hidden object in the hierarchy allows editing it. Group edits skip locked members. A lock button on a selected row sets the lock for the whole selection. A visibility button on a selected, unlocked row operates on unlocked selections.

The gold stripe identifies the primary row. Rose stripes mark the remaining selected rows. Hover over an eye or padlock to see how many objects would change.

The marquee uses each object's projected center. It can include objects obscured by nearer surfaces. A single click uses the renderer's visible ID. The primary selection has a gold outline, and the viewport marks up to 256 group centers to limit overlay work. The Cinematic workspace edits one track at a time.

## Transforms and navigation

| Tool | Gesture |
| --- | --- |
| Q, select | Click or drag a marquee |
| W, move | Drag the object or the center handle in the camera plane. Drag a colored handle for a world axis. Shift constrains free movement to Y in perspective. |
| E, rotate | Drag a colored ring for a world axis. Drag the object horizontally for Y in 3D or Z in planar scenes. |
| R, scale | Choose the square with a corner handle. Drag the object for uniform resizing or drag a colored end cap to resize one dimension. |
| X, snapping | Right-click the magnet for move distance, angle and scale step. Hold Ctrl during a drag to invert snapping. |
| Esc | Cancel an active transform without adding an undo step |

Groups use the arithmetic center of editable members. Moving or rotating the group preserves spacing. Axis scaling updates that dimension of each object's local size and the same world component of its position relative to the pivot. A rotated object stays free of shear. Uniform scaling in 2D preserves thickness. In the group inspector, edit the center numerically, align centers on a common coordinate or assign a color. A duplicate offsets its recorded position keys along with its base transform.

The inspector labels X, Y and Z beside each value. Drag the number to adjust it, hover for more digits or Ctrl + click to type. Narrow fields shorten long numbers for display without changing the stored coordinate.

Right-drag to orbit in perspective. Middle-drag to pan. Either drag pans in 2D. The wheel zooms toward the cursor on the target plane. Consecutive wheel input within 350 milliseconds shares one undo step. **G** toggles the grid. The four corners button or **F11** toggles the enlarged viewport.

Each coordinate of the camera and its target stays within ±1,000,000 scene units during navigation. At an outer face, panning can still move along the face and zooming may shift the point under the cursor. Framing an object on the boundary may change the viewing direction to keep the object centered.

## Local force fields

Choose **Physics > + Field** or **Hierarchy > + > Force field**. The editor adds an inverse-square field at the camera target with a 2.5 m radius. Choose a **Type** in the inspector or use **Ctrl + P** and search for a field type to create one directly.

| Type | Strength | Effect |
| --- | --- | --- |
| Inverse square | m³/s² | Positive attracts, negative repels. Softening rounds off the central peak. |
| Radial | m/s² | Constant inward acceleration outside the core. Use a negative value to push outward. |
| Directional | m/s² | Applies acceleration along the normalized direction. Negative values reverse it. |
| Vortex | rad/s | Drives a rotating flow with adjustable response, acceleration and flow speed limits. Zero strength still damps motion. |

Select a field by type and ID in the hierarchy, or click its center ring in **Physics**. **Ctrl + F** searches types and IDs. When an object and field share an ID, the object takes priority on Enter. Search for `field #1` to target the field specifically. **F** frames its region. **H** toggles it, **Ctrl + D** copies it and **Delete** removes it. **Clear all fields** asks before removing multiple sources. Undo restores the complete set.

Drag the center ring to move the field. **X** toggles snapping and **Esc** cancels a drag. In 2D and 2.5D the guide lies on the XY plane through the camera target. Framing and dragging use this plane even when the stored 3D center lies behind the camera. In 3D the ring moves parallel to the screen at the source depth.

The solid boundary shows the radius. The fainter ring marks the start of the feathered edge. Decreasing the radius also bounds the feather width. The field acts on the center of each enabled dynamic body inside the boundary. Expand **Body layers** to choose which body memberships qualify. **None** targets no bodies. The collision mask is independent. Expand **Activation** to set the start, rise time and front speed.

In 2D and 2.5D, **Center** and **Direction** show X and Y. Hover over either row to see the stored Z value. Planar physics ignores visual depth. Returning to 3D makes Z editable again with its original precision and restores the spherical region.

Planar vortices spin around +Z. Expand **Activation > Stored 3D axis** to edit all three components for the next switch to 3D. A dimension change that would leave a direction or axis undefined keeps the original scene and camera. Give directional sources an X or Y component before switching to planar physics. These checks include disabled sources.

Editing guides are hidden during simulation, cinematic playback and clean export. The [field reference](fields.md) explains units, the 64-source limit, acceleration caps and timing assumptions.

## Light sources

Choose **Hierarchy > + > Point light** or **Spot light**. A light starts two scene units above the camera target. Its small source mesh is hidden. Click the wire icon to edit intensity and color, or move the light with the standard tools. **Range** sets its reach. **Radius** limits brightness near the source. Turn off **Hide source mesh** to edit its geometry and surface. If the hidden light has a physics body, **Collider size** remains available.

For a spot, edit **Orientation** to aim the local +Z axis. The beam stays at full strength within **Inner cone** and fades to zero by **Outer cone**. Both values measure half-angles from the axis. The wire guide shows the first 2.2 metres of the outer cone or its shorter configured range. Icons and guides appear only in the editor.

### Check lighting from 2D

Choose **Preview 2.5D** beside **2D is unlit** on a light or in the world inspector. The preview renders a temporary copy with the current camera position, target and field of view. Perspective changes the framing relative to the 2D view span. Place a visible mesh in the beam to see illumination. Imported sprites and materials marked **Unlit** ignore local lights.

Choose **Back to 2D** or press **Esc** to close the preview. The scene, selection, camera keys and undo and redo history stay intact. To author in 2.5D, use the dimension menu above the viewport. That edit resets the scene camera and can be undone.

### Light and shadow counts

In the preview, a 2.5D scene or a 3D scene, the light inspector reports local lights whose range intersects the view and the shadow faces allocated to them. Hover over the counts for details. **World > Cast shadows** and the individual **Local shadows** switch must both be on for a light to request shadows.

The view has 16 faces for local shadows. A spot uses one face and a point uses six. The renderer considers nearer lights first. If a request cannot fit, that light still illuminates surfaces and the inspector reports a skipped shadow. To free space, turn off **Local shadows** on a less important light.

### Bloom

Open **Scene camera > Atmosphere and lens** in 2.5D or 3D. Raise **Bloom** above zero to spread bright highlights into neighboring pixels. Set it back to zero to release the bloom targets. 2D and both pixel styles bypass the effect and retain the saved controls.

**Threshold** uses scene-linear intensity before exposure. The renderer takes the largest of the red, green and blue channels. Only the portion above the threshold contributes to bloom. For a sample of (2, 0.5, 0.25) at a threshold of 1, the peak is 2 and half of each channel feeds the blur. Increasing camera exposure alone does not move this threshold.

## HDR environment

Choose **Scene camera** in the hierarchy, then scroll down the inspector and expand **HDR environment**. Choose **Import HDR** and open a local equirectangular Radiance `.hdr` panorama. For a visible preview, use **2.5D** or **3D** with **Realistic** or **Cinematic** shading. The [Radiance guide](radiance.md) describes supported projections, file limits and color handling.

| Control | Effect |
| --- | --- |
| Sky gain | Multiplies the brightness of the environment. Start at 1×. This is separate from the camera exposure. |
| Rotation | Turns the sky and its lighting together around the vertical axis. Ctrl + click to enter an angle in degrees. |
| Show sky | Turn off to use the backdrop color and retain environment lighting. |
| Replace HDR | Choose a different file, or choose the same path to reload a changed file without creating an undo step. |
| Clear | Removes the link while keeping gain, rotation and visibility. The source file stays on disk. |

Hover over the filename for the full path. The editor checks the complete Radiance stream before replacing a working link. If validation fails, the previous link and undo history remain available. Undo and redo restore the link and controls. Keep the source file with your project because the scene stores a path.

## Model import

Choose **Import asset** or press **Ctrl + I** to select a GLB. The model appears at the camera target and the view frames it. **Ctrl + Z** removes the import and restores the previous camera in one step. **Ctrl + Y** restores them together.

The initial mesh upload and the inspector’s clip list use the same decoded model. An explicit reimport replaces the cached mesh for every object linked to that file. Other asset paths keep their caches. Use **File > Reload linked visuals** to refresh all linked files after editing them elsewhere. Undo restores scene edits and camera movement. It cannot restore earlier versions of an external file.

## Still images and movie editing

Choose **Export > Frame (PNG)** or press **Ctrl + E**. Use a preset, the viewport dimensions or a custom width and height. The limit is 8,192 pixels on either axis and 16,777,216 pixels total.

The preview shows the framing for the selected aspect ratio. Drag a dimension and release to refresh it. The camera retains its vertical field of view, so a portrait image shows less of the scene at the sides. The preview uses a small render and can differ from the final image in fine detail. Extremely narrow sizes can still export when the preview has fewer than two pixels along one axis.

The PNG uses the scene camera or the current working cinematic pose with no editor overlays. The editor redraws its working viewport immediately after the export.

In Cinematic, **K** records the edited pose and **Shift + K** stores an incoming cut. Press Delete to remove the single nearest key within 25 milliseconds of the playhead. Use the audio controls to select and edit clips. **Export > Movie (MP4)** writes the sequence with its recorded keys and audio mix.

## Protecting work

If a viewport draw fails, the editor stops playback or simulation and displays the renderer's message. The previous image and picking controls stay hidden. Save your work, edit through the hierarchy or inspector, undo a change, or choose **Retry**. Edits and viewport size changes request a fresh draw automatically.

The simulation overlay reads the runtime clock for both automatic playback and single steps. It displays elapsed simulated seconds to two decimal places.

Scene edits have up to 64 undo steps. History uses an estimated 48 MiB snapshot budget and can keep fewer steps for large scenes. The most recent undo remains available even when a single snapshot exceeds that estimate. The budget excludes the live scene, current edit baseline, simulation and GPU resources. Undoing back to the saved revision clears the modified indicator.

A direct save checks the last known file size and modification time. If another tool changes either, save under a new name or reload the external version. This check is best effort. It cannot detect all simultaneous writes or a change preserving both attributes. Image and movie export guard against overwriting linked assets. **File > Reload linked visuals** reloads images, models and animation metadata after external editing.

## Reproducing the editor checks

Run the editor CTest after the native Release build. The test uses ImGui input events and the Windows software Direct3D backend. For inspection, the optional capture mode additionally rasterizes the UI and saves PNGs in a new directory.

~~~powershell
ctest --test-dir build -C Release -R '^editor$' --output-on-failure
.\build\out\Release\test-editor.exe --capture qa\editor-review
~~~

Choose a fresh output folder each time. The tests exercise native picking, grouped edits, locks, palette navigation, transform matrices, simulation isolation, adjacent timeline keys, clean PNGs, linked file safeguards, stale saves and large selection handling. They also request a viewport wider than the renderer permits, then exercise Retry, hierarchy selection, Save and Undo. Windows file dialogs, platform accessibility tools and physical input devices require separate checks.

The display checks use one 904 × 572 logical client and the same 44-unit pointer movement. They verify the physical scene target, object pick, movement distance, focus cancellation and return to 100%. The 125% check edits and restores a long UTF-8 name. A first pick after loading another scene must leave the camera and undo history unchanged, even when the preceding drag started at the same logical position. Capture mode writes the following software-rendered images.

| Capture | Monitor density | Client pixels | Viewport pixels |
| --- | --- | --- | --- |
| `dpi-100.png` | 96 DPI | 904 × 572 | 455 × 438 |
| `dpi-125.png` | 120 DPI | 1130 × 715 | 569 × 548 |
| `dpi-150.png` | 144 DPI | 1356 × 858 | 683 × 657 |

These probes feed the layout and the Direct3D backend directly. Separately check native Windows messages by moving the editor across monitors, dragging outside the window, switching applications mid-drag and minimizing and restoring. The command-line `--snapshot` path keeps its original 1440 × 900 outer window and 100% interface scale.

### Editor acceptance checklist

Review the PNGs at their saved sizes. Use the [independent editor suite](qa-workbench.md) to cross-check interaction behavior with keyboard navigation enabled.

| Area | Evidence to check |
| --- | --- |
| Main layout | In `blank.png` and `small.png`, the header, search, simulation, save and export controls have separate hit areas. Check for a readable footer and room to scroll the inspector. |
| Selection | In `group.png`, the primary and secondary outlines match the marked hierarchy rows. Lock and visibility controls stay inside the row. Verify drag, cancel, undo and direct numeric entry for each visible axis. |
| Keyboard | In `commands.png`, check search and shortcut text. Use Ctrl + P, type a command, move with the arrow keys, press Enter, then undo. Ctrl + F with an exact ID and Enter must select the matching row. |
| Lighting | Compare `lights.png` and `lighting-compact.png`. After scrolling a mesh inspector, select a spot and check that intensity, cone and orientation remain in reach. Compare `lighting-preview.png` and `lighting-budget.png` for four visible lights, 13 local shadow faces and one skipped request. Verify that Esc and Back to 2D preserve the camera and redo. |
| Bloom and sky | Check strength and threshold in `bloom.png`. Undo both and verify that 2D and pixel styles retain saved values. In `environment.png`, verify the Unicode filename, gain, degree units and visibility checkbox. Check the failed replacement, same-file reload and undo cases in the editor test. |
| Force fields | In `fields.png`, check the layer grid, field radius and feather guides. In `fields-compact.png`, verify the direction and center controls at 904 × 572. Confirm that picking, copying and removing a field leave an object with the same ID untouched. |
| Animation | In `sequence.png`, the timeline shows the final pose of a generated two-joint clip. The editor test compares every pixel of a PNG at the playhead with the clean viewport, then checks endpoint rewind, the playback clock and return to the rest pose. |
| Recovery and export | In `recovery.png`, verify that the message and Retry fit without covering the hierarchy. Compare `export.png` and `export-portrait.png` for the same shot at different aspects. A saved PNG should match the working pose without overlays. |
| Model import | The editor test removes its temporary GLB before first draw, then checks the rendered mesh, cached clip names and any unexpected asset loads. It covers rejected and successful replacements and one-step undo and redo. |
| Display density | Compare all three DPI frames. The field border must remain visible, names must end at complete glyphs and the selected surface must stay in the same logical position. |

### Builder review, 29 December 2026

The 07:11:49 UTC Release editor test passed 189 checks. Capture mode passed 228, including three Direct3D readback checks per image. I reviewed all 13 PNGs from that run at their native sizes. The compact layouts kept each axis visible, long labels ended at complete glyphs, and the navigation hint remained legible over the bright HDR panorama. The lower inspector controls are reachable by scrolling.

The 07:12:09 UTC independent test passed 810 assertions. Its 320 × 180 landscape and 99 × 176 portrait preview textures matched clean renders pixel for pixel. Cancel preserved the selected viewport and document. See the [independent review](qa-workbench.md) for the test methodology.

| Release executable | SHA-256 |
| --- | --- |
| `test-editor.exe` | `3EEB5A882B622CAC11E99EB2CDB1D8826C1BDEEF95DBDC559CF873E0EE448462` |
| `test-qa-workbench.exe` | `2983AC6028000453E7FC1331260F821CF19BF0AC4DB595171492D5BE207C4BC3` |

The review covers the software-rendered editor and injected input. Native Windows checks remain open for the file picker with a Unicode path and Cancel, moving a live window between displays, input method candidate positioning, minimizing and restoring, and dragging beyond the client before switching applications.

### Lighting review, 29 December 2026

The 07:48:37 UTC Release editor test passed 209 ordinary checks and 260 with capture. Its SHA-256 was `C09F700F8E09CE4F27CE2934CE3B9765440368E0F9B51684C9835D5C0D0A25D4`. Fourteen of the 17 PNGs from the lighting review matched the previous run byte for byte. I reviewed the other three at their native sizes.

- At 904 × 572, selecting a spot from a scrolled surface inspector brought intensity, both cone angles and all three orientation fields into view. A pointer drag edited intensity. After undo, **Back to 2D** preserved the pending redo.
- The 2.5D preview submitted its own texture to ImGui. The four-light fixture used 13 local shadow faces and skipped one request. The 2D viewport matched its original pixels, and Esc preserved its saved revision and selection.
- The bloom caption and shadow warning were readable at 1422 × 1140. Raising bloom in a 2.5D scene activated its render passes. Both pixel styles and flat 2D retained the original values, with zero bloom passes and zero dedicated bloom bytes.

These results use Direct3D's software device and injected input. The physical display and input checks above remain open.
