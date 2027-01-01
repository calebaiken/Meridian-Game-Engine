# Editor workbench

Open **File > Commands** or press **Ctrl + P**. Type one or more words, use the arrow keys to move through matching actions, then press Enter. Commands that cannot run in the current workspace are omitted. The toolbar shows **Commands** on wide displays and a magnifying glass beside Redo on compact displays.

## Displays and readability

The native editor follows Windows display scaling. Controls, spacing and pointer gestures use the same logical coordinates on each monitor. Text is rasterized at the active pixel density. The viewport renders to physical pixels and the **Viewport** still-image preset uses those dimensions. The separate scene rendering scale still controls internal resolution. Moving the window between displays leaves custom export dimensions unchanged.

The normal minimum client area is 904 × 571 logical units. On smaller work areas the interface uses the largest scale that fits, down to 50%. Minimizing pauses frame submission until the window is restored. Losing focus during a viewport drag cancels it.

Hover over a shortened hierarchy row, inspector name or status message to read the full text. Click an inspector name to edit the entire name. The field scrolls with the caret. The footer reports visible objects, geometry draw calls, triangles, internal rendering dimensions and physics tick rate.

## Inspecting viewport performance

Click **Performance** at the right of the footer or press **Ctrl + P** and choose **Show performance view**. The pane takes the inspector's place without resizing the viewport. Profiling starts empty. Move the camera, scrub the timeline or run a simulation to collect samples. An idle viewport can still sleep.

Each successful viewport draw adds one sample. The pane retains the newest 240 draws. Choose **Last 60** or **Last 240** to change the horizontal range. The newest draw is on the right. Each horizontal step represents one draw, so a pause creates no extra samples. The CPU and GPU traces share the selected vertical scale in milliseconds. Triangles along the top mark values above the scale.

When a device timestamp is pending, the visible pane can check on up to three additional interface frames before sleeping. These checks never request a scene redraw. Results that arrive later appear on the next interaction. See [measuring a viewport draw](profiling.md) for repeatable comparisons and the C++ interface.

Hover over the graph to see a draw's timings and workload. Click to pin that draw while the scene changes, or use **Pin latest**. Scroll over the graph to step back or forward one draw at a time, even when several draws share a pixel. Click the graph again or choose **Release pin** to resume. A pin expires when its draw leaves the displayed range. The history means cover the displayed range even when a draw is pinned.

- **CPU draw** includes renderer preparation, command submission and driver waits. **Preparation** is part of that time and includes camera setup, culling, posing and resource uploads.
- **GPU** measures the timestamp interval on the graphics queue, which can include gaps. The CPU and GPU can work concurrently. Adding these numbers will overestimate elapsed time when they overlap. Neither value includes the editor interface or presentation.
- **Pending** means a timestamp has yet to arrive. **Busy** means the query slots were occupied. **Disjoint** means the timestamp interval was invalid. **Unavailable** means the renderer could not collect a timing. These states leave gaps in the trace. **GPU ready** shows how many draws contribute to the GPU mean.
- For an animation spike, compare **Poses** and **Vertex upload** with **Preparation**. **Pose scratch** is retained workspace and **Rig data** is resident animation data. Both can remain allocated across draws.
- For geometry costs, compare camera **Draws** and **Triangles** with **Shadow draws** and **Instance upload**. Scroll the workload list for additional counts on compact screens.

**Clear** starts a fresh history. Opening another scene also resets it. **Close**, the footer button or **Esc** while editing returns to the inspector and releases the history. During playback or simulation, **Esc** stops playback first. Export images and preview thumbnails are excluded. A viewport draw that restores the scene after an export still counts.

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

In 2D, later hierarchy rows draw on top. Select one or more objects in Scene and scroll to **Layer order**. **Back one** and **Forward one** move the selection by one layer. **Send to back** and **Bring to front** move it to the edge or the nearest locked layer. Selected objects keep their order relative to one another. Each move can be undone in one step.

The marquee uses each object's projected center. It can include objects obscured by nearer surfaces. A single click uses the renderer's visible ID. The primary selection has a gold outline, and the viewport marks up to 256 group centers to limit overlay work. The Cinematic workspace edits one track at a time.

## Transforms and navigation

| Tool | Gesture |
| --- | --- |
| Q, select | Click or drag a marquee |
| W, move | Drag the object or center handle in the camera plane in Perspective. In fixed views, drag along XZ in 3D or XY in 2.5D. Colored handles move along world axes. Hold Shift for Y in Perspective or a fixed 3D view. |
| E, rotate | Drag a colored ring for a world axis. Drag the object horizontally for Y in 3D or Z in planar scenes. |
| R, scale | Choose the square with a corner handle. Drag the object for uniform resizing or drag a colored end cap to resize one dimension. |
| X, snapping | Right-click the magnet for move distance, angle and scale step. Hold Ctrl during a drag to invert snapping. |
| Esc | Cancel an active transform without adding an undo step |

Select several objects and choose **Pivot** in the group inspector, or press **Ctrl + P** and type **Pivot**. Both modes keep a shared handle at the arithmetic mean of editable origins. Hidden selected objects still participate. Locked objects stay fixed and do not contribute to the mean.

- **Selection center** is the default. Rotation preserves spacing around the shared handle. Scaling changes both sizes and positions relative to that handle.
- **Individual origins** rotates or scales each object in place. Gold markers identify the individual centers. Use this to resize several parts without changing their spacing.

The choice lasts for this editor session. Translation, snapping and alignment work the same in either mode. An axis scale changes the corresponding local size without introducing shear. In 2D, uniform scaling preserves thickness. Press **Esc** to cancel a drag or **Ctrl + Z** to undo a completed drag. The group inspector also lets you edit the center, align members or assign a color. A duplicate offsets its recorded position keys along with its base transform.

For a single unlocked 3D box, open [**Face taper**](modeling.md) below **Size**. Choose a local face or pick it directly from the viewport. Apply a 5–100% scale to that face while keeping the opposite face and the object transform fixed. Save and export use the committed shape. Primitive physics colliders keep their original dimensions.

The inspector labels X, Y and Z beside each value. Drag the number to adjust it, hover for more digits or Ctrl + click to type. Narrow fields shorten long numbers for display without changing the stored coordinate.

Middle-drag to pan. Right-drag orbits in Perspective and pans in 2D or a fixed view. The wheel zooms toward the cursor on the target plane. Consecutive wheel input within 350 milliseconds shares one undo step. **G** toggles the grid. The four corners button or **F11** toggles the enlarged viewport.

Each stored coordinate of the camera and its target stays within ±1,000,000 scene units during navigation. At an outer face, panning can still move along the face and zooming may shift the point under the cursor. In Perspective, framing an object on the boundary can change the viewing direction to keep the object centered.

## Comparing visual styles

Open the style menu beside **2D**, **2.5D** or **3D** above the viewport. The gold check marks the applied style. Hover over a row or use the arrow keys to preview the current shot. Hold **Space** to see the original style and release it to return to the preview. Click a row or press **Enter** to apply it. Press **Esc** or click outside to cancel.

At 1× rendering scale, **Pixel 16-bit** uses up to 180 rows and 16 levels per RGB channel. **Pixel 32-bit** uses up to 360 rows and 64 levels per channel. These limits affect the internal image. Export dimensions stay unchanged. Flat 2D stays unlit in every style.

Changing style makes one undo step for the whole scene. **Ctrl + S** saves the applied style. Temporary previews never enter saves or exports.

In **Cinematic**, applying, undoing (**Ctrl + Z**) or redoing (**Ctrl + Y**) a style preserves the playhead and any unkeyed camera or object pose. Press **K** to record the selected track before scrubbing or switching tracks. To export the draft as a still, choose **Current pose** in [Export frame](#still-images-and-movie-editing).

## Camera views

Use the view menu beside **Maximize** in Scene or Physics. In Scene or Cinematic, select **Scene camera** in the hierarchy for numeric controls. You can also open **Ctrl + P** and type the name of a view. The choices depend on the scene dimension.

| View | Available in | Behavior |
| --- | --- | --- |
| Perspective | 2.5D and 3D | Right drag orbits the target. Edit **Field of view**, **Position** or **Look at** for exact framing. |
| Isometric | 2.5D and 3D | All three axes share one scale. The XY layers in 2.5D and XZ ground in 3D appear as diamonds. In 2.5D, decreasing Z lifts an object above its XY footprint and brings it closer to the camera. |
| Top-down | 3D | Look straight down on the XZ ground with +X to the right and +Z up. |

Isometric and Top-down use orthographic projection. Objects stay the same apparent size at different depths. **View span** sets the vertical height between 0.01 and 10,000 m. Switching from Perspective uses the height visible at the target, within those limits. Moving **Look at** translates the stored camera with the target. Panning and cursor zoom preserve the Y level in 3D or the Z layer in 2.5D.

Switching back to Perspective restores the orbit angle. If you changed the span, the editor adjusts the camera distance within the normal 0.08 to 3,500 m zoom range. An unchanged span keeps the original eye, even outside that range. A stored vertical eye has no horizontal orbit angle, so switching it to Perspective uses the default angle around the current target.

Changing a view in Scene or Physics is one undo step. **Reset camera** restores the default pose and lens. In a compact inspector the button reads **Reset**. Flat 2D retains its own orthographic camera and layer order.

When the stored view is Perspective, **Position** and **Look at** need more than 0.1 mm of separation in the XZ plane. The inspector keeps the previous value if an edit would remove that separation. For a vertical shot, choose **Top-down**. The [camera rendering guide](camera-rendering.md) explains the projection, world axes and clipping distances. Its `Free` mode corresponds to **Perspective** in 2.5D and 3D.

In Cinematic, select **Scene camera** first. Choose a view and press **K** to store the shot before scrubbing. A change of view holds the previous shot until the incoming key, then cuts to the new one. **Shift + K** marks a cut even between keys in the same view.

The scene camera and camera keys retain their named views when the dimension changes. A Top-down pose uses the stored perspective camera in 2.5D. In flat 2D, both named views use the stored orthographic camera. Return to a compatible dimension to restore the named view. Choosing another view or resetting the camera replaces the saved setting.

## Input actions

Open **File > Input actions…** to name an action, assign keyboard or gamepad buttons and check which objects use it. Apply makes one undo step. A locked object also protects the actions referenced by its responses.

Select a dynamic object in Scene or Physics, press **Ctrl + P** and choose **Show input responses**. Add a response and enter acceleration in m/s² while held or a velocity change in m/s on press or release. **F5** runs a disposable copy, **F6** pauses or resumes and **F7** advances one paused tick. Space also toggles pause when unassigned. The [input actions guide](actions.md) covers multiple buttons, shared actions, units and examples.

## Local force fields

Choose **Physics > + Field** or **Hierarchy > + > Force field**. The editor adds an inverse-square field at the camera target with a 2.5 m radius. Choose a **Type** in the inspector or use **Ctrl + P** and search for a field type to create one directly.

| Type | Strength | Effect |
| --- | --- | --- |
| Inverse square | m³/s² | Positive attracts, negative repels. Softening rounds off the central peak. |
| Radial | m/s² | Constant inward acceleration outside the core. Use a negative value to push outward. |
| Directional | m/s² | Applies acceleration along the normalized direction. Negative values reverse it. |
| Vortex | rad/s | Drives a rotating flow with adjustable response, acceleration and flow speed limits. Zero strength still damps motion. |

Select a field by type and ID in the hierarchy, or click its center ring in **Physics**. **Ctrl + F** searches types and IDs. When an object and field share an ID, the object takes priority on Enter. Search for `field #1` to target the field specifically. **F** frames its region. **H** toggles it, **Ctrl + D** copies it and **Delete** removes it. **Clear all fields** asks before removing multiple sources. Undo restores the complete set.

Drag the center ring to move the field. **X** toggles snapping and **Esc** cancels a drag. In 2D and 2.5D the guide lies on the XY plane through the camera target. Framing and dragging use this plane even when the stored 3D center lies behind the camera. In 3D Perspective the ring moves parallel to the screen at the source depth. In a fixed 3D view it moves along XZ and preserves its height.

The solid boundary shows the radius. The fainter ring marks the start of the feathered edge. Decreasing the radius also bounds the feather width. The field acts on the center of each enabled dynamic body inside the boundary. Expand **Body layers** to choose which body memberships qualify. **None** targets no bodies. The collision mask is independent. Expand **Activation** to set the start, rise time and front speed.

In 2D and 2.5D, **Center** and **Direction** show X and Y. Hover over either row to see the stored Z value. Planar physics ignores visual depth. Returning to 3D makes Z editable again with its original precision and restores the spherical region.

Planar vortices spin around +Z. Expand **Activation > Stored 3D axis** to edit all three components for the next switch to 3D. A dimension change that would leave a direction or axis undefined keeps the original scene and camera. Give directional sources an X or Y component before switching to planar physics. These checks include disabled sources.

Editing guides are hidden during simulation, cinematic playback and clean export. The [field reference](fields.md) explains units, the 64-source limit, acceleration caps and timing assumptions.

## Light sources

Choose **Hierarchy > + > Point light** or **Spot light**. A light starts two scene units above the camera target. Its small source mesh is hidden. Click the wire icon to edit intensity and color, or move the light with the standard tools. **Range** sets its reach. **Radius** limits brightness near the source. Turn off **Hide source mesh** to edit its geometry and surface. If the hidden light has a physics body, **Collider size** remains available.

For a spot, edit **Orientation** to aim the local +Z axis. The beam stays at full strength within **Inner cone** and fades to zero by **Outer cone**. Both values measure half-angles from the axis. The wire guide shows the first 2.2 metres of the outer cone or its shorter configured range. Icons and guides appear only in the editor.

### Check lighting from 2D

Choose **Preview 2.5D** beside **2D is unlit** on a light or in the world inspector. The preview renders a temporary copy with the current camera. It uses the saved Isometric view if present. Otherwise, it uses Perspective, which can change the framing relative to the 2D view span. Place a visible mesh in the beam to see illumination. Imported sprites and materials marked **Unlit** ignore local lights.

Choose **Back to 2D** or press **Esc** to close the preview. The scene, selection, camera keys and undo and redo history stay intact. To author in 2.5D, use the dimension menu above the viewport. That undoable edit resets the default camera for the new dimension and preserves named Isometric or Top-down poses.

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

Choose **Import asset** or press **Ctrl + I** to select a GLB. The model appears at the camera target and the view frames it. Check the footer for any skipped animation channels or unsupported extensions. Hover a shortened message for details. [Inspect the file](rigging.md#inspect-a-glb-before-linking-it) for a per-clip breakdown. **Ctrl + Z** removes the import and restores the previous camera in one step. **Ctrl + Y** restores them together.

The initial mesh upload and the inspector’s clip list use the same decoded model. An explicit reimport replaces the cached mesh for every object linked to that file. Other asset paths keep their caches. Use **File > Reload linked visuals** to refresh all linked files after editing them elsewhere. Undo restores scene edits and camera movement. It cannot restore earlier versions of an external file.

## Sprite sheets

1. Import a PNG, JPEG or BMP using **Ctrl + I**. Select the image in Scene and choose **New clip** under **Sprite animation**.
2. Give the clip a name. Set **Columns** and **Rows** to the number of cells across and down. Each must divide the corresponding image dimension evenly. Enter **FPS** as the number of ticks per second. Ctrl + click a numeric field to type an exact value.
3. Leave the frame list empty to play every cell once in sheet order, starting at cell 0 in the upper left. For a custom order, click a cell, set **Hold ticks**, then press **Add**. At 12 fps a three-tick hold lasts a quarter of a second. Repeat a cell to revisit it later.
4. Select a frame in the list to edit its cell and hold. **Earlier** and **Later** move it with its hold intact. **Remove** deletes a single frame. **Use full sheet** clears the custom order in the draft.
5. **Play clip** loops the draft at its base rate. **Apply** commits the draft and its assignment as one undo step. **Cancel** or Esc discards the draft. **Fit cell** adjusts the sprite's width to match one cell's aspect ratio while preserving its height.

Choose an existing clip in **Clip** to reuse its timing on a different sprite. **Edit sheet** changes the shared clip. The dialog shows how many sprites use it. **Make a copy** gives the selected sprite a private version when you press Apply. If any sprite using the clip is locked, the editor protects the shared original.

**Full image** detaches the clip and keeps the sprite's flip and timing settings. To delete an assigned clip, detach all other users, choose **Edit sheet > Delete clip…**, then confirm. This restores the full image on the last sprite and deletes the clip in one undo step.

In Scene, **File > Unused sprite clips…** lists clips without any bindings, including after the last sprite has been removed. Choose a single row and press **Delete selected clip**. Hidden and locked sprites still count as users. The same dialog is available from **Clip > Unused clips…** and **Ctrl + P**. Undo restores the clip in its original position. The source image remains untouched.

**Flip X**, **Flip Y**, **Loop**, **Speed** and **Offset** apply to one sprite. Offset gives the local clip time in seconds at the beginning of the scene. A speed of zero holds that pose. To play backwards once, disable Loop, set Speed to −1, and set Offset to the clip duration. The [sprite timing guide](sprites.md) explains the sampling rules and limits.

Choose **Cinematic** in the sprite inspector to scrub the scene. **Frame**, **Previous** and **Next** jump by playback order, counting frames from 1. Cell numbers count from 0 and can repeat. When possible, a jump stays in the current repetition. The playhead stays in place if the current speed, offset or sequence length makes that frame unreachable. Store pending transform changes with **K** before jumping.

The sheet preview reuses the image loaded by the renderer. Opening a sheet outside the viewport loads its image once on demand without moving the camera. A missing image leaves an editable grid. Hover over **Image unavailable** to read the error. After restoring the file, reload linked visuals and reopen the sheet.

Assigning a clip checks its sprite sheet. Changing a shared grid also checks hidden and offscreen sprites. For images outside the renderer cache, the editor reads the dimensions once per distinct path during that action, without uploading a texture. An incompatible grid or unreadable image header blocks the new layout and the message identifies the affected sprite by ID. You can still rename and retime an existing clip on its original grid, choose **Full image** to detach, or make a copy for a sprite with compatible artwork.

If the scene assigns a material to a sprite, that material replaces the original surface. Its color, normal, ORM and emission maps must each divide evenly into the grid. The original sprite file must remain available, but its dimensions no longer determine the grid. The sheet and **Fit cell** use the material's color map. Without a color map, the editor shows the grid alone and disables **Fit cell**.

The thumbnail displays the source colors with the sprite's mirror settings. Use the viewport to inspect tint, lighting, material effects and texture scaling. A successful dimension check confirms the header. Rendering still needs to decode the complete files.

## Still images and movie editing

Choose **Export > Frame (PNG)** or press **Ctrl + E**. Use a preset, the viewport dimensions or a custom width and height. The limit is 8,192 pixels on either axis and 16,777,216 pixels total.

The preview shows the framing for the selected aspect ratio. Drag a dimension and release to refresh it. The camera retains its vertical field of view, so a portrait image shows less of the scene at the sides. The preview uses a small render and can differ from the final image in fine detail. Extremely narrow sizes can still export when the preview has fewer than two pixels along one axis.

In Scene and Physics the PNG uses the scene camera. In Cinematic, choose a frame source.

| Source | What the PNG contains |
| --- | --- |
| **Current pose** | Exactly one pose at the playhead, including edits you have not keyed. Every new frame export starts here. |
| **Recorded sequence** | The camera and object tracks at the playhead, including keys added since the last scene save. Motion blur is available. Unkeyed edits stay in the editor. |

Both paths omit editor overlays. The editor restores the working viewport after export. **K** records the edited pose and **Shift + K** stores an incoming cut. Press Delete to remove the single nearest key within 25 milliseconds of the playhead. Use the audio controls to select and edit clips.

**Export > Movie (MP4)** uses the recorded sequence with its audio mix. Store any pending pose with **K** first. Choose a resolution and a rate of 24, 30 or 60 fps. The progress count advances once per completed video frame. While **Cancel render** is visible, click it or press Escape to discard the temporary movie and keep any earlier file. Once **Saving movie…** appears, wait for publication to finish. H.264 and AAC encoder support depends on Windows and the device.

### Motion blur

Motion blur starts off. Movies and recorded PNGs have separate switches, sample counts and shutter angles. **Movie rate** in the PNG dialog and **Frame rate** in the movie dialog share one setting. Changing the rate for a still also changes the next movie's frame rate. These export preferences do not modify scene data.

1. Turn on **Motion blur** to start with eight samples and a 180° shutter.
2. Set **Samples** between 1 and 32. More samples smooth moving edges by rendering the scene at more instants. One sample gives a sharp frame.
3. Set **Shutter angle** between 0° and 360°. A full circle uses one frame interval. Half a circle uses half the interval, up to 20.83 ms at 24 fps or 8.33 ms at 60 fps. Zero degrees gives a sharp frame regardless of the sample count.
4. For a still, release the numeric control to refresh the thumbnail. It uses the same temporal settings as the final PNG at a smaller resolution. Select **Choose destination…** to save.

The milliseconds describe the exposure in the scene. Render time depends on resolution, effects, sample count and hardware. The dialog reports the rendering work per frame and, for a blurred movie, the maximum for the whole sequence. Eight samples over 240 frames can require 1,920 renders.

The exposure is centered on the requested time. The start and end of the sequence, camera cuts, camera view changes and enabled object cuts shorten the interval so consecutive shots stay separate. A frame exactly on a cut belongs to the incoming shot. If a cut falls at the end of the sequence, a PNG at that exact time uses a single sharp sample. See [exposure timing](shutter.md) for the sampling rules.

## Portable projects

Open **Export > Portable project…**, **File > Portable project…** or search for **portable project** with **Ctrl + P**. Stop simulation or playback first. The export includes unsaved scene edits and the files currently on disk. In Cinematic, record any new pose with **K** before exporting. Scrubbing to a particular frame has no effect on the starting pose.

1. Edit **Folder name**. Choose a single new folder name. A saved document starts with its own parent under **Save in**. For a new document, use **Browse…** to choose an existing folder on a local drive. Hover over a shortened path to read it in full.
2. Choose what the included Windows player should run.

   | Mode | What plays |
   | --- | --- |
   | **Simulation** (default) | Runs physics, force fields and input responses with scene audio. Camera keys and object transform tracks stay off. |
   | **Sequence** | Plays the recorded camera and object tracks with the audio mix for the displayed duration. Physics stays off. |

3. Select **Create folder**. The editor checks and copies the linked files in the background. Let it finish before closing Meridian. Existing folders and files cannot be replaced. If a name is taken, edit it and retry. If an asset is missing, restore the linked file and retry, or cancel and repair the link in the editor. Hidden objects and unused materials can still reference files that need to travel with the project.
4. Check the destination, asset count and total size. Use **Copy path** or **Open folder** to find the result. Share the whole folder, including the player, licenses and assets. Open **MeridianPlayer.exe** in that folder to play the project.

Tab and Shift + Tab move between controls. Press Space to select a focused mode. Enter finishes a name edit. Escape cancels an active edit first, then dismisses the dialog. Once copying starts the editor waits for the result before allowing dismissal. Exporting leaves the open document, its saved file and undo history in place. Save separately to keep your local changes.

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
| Camera views | Check the selected view in `camera-menu.png`. Compare the XZ and XY grids in `camera-isometric.png` and `camera-layered.png`. The three markers should rest on their respective grids. In `camera-top.png`, check that the 904 × 572 client keeps both view and Maximize controls reachable. Undo a target edit and check that the perspective angle returns. |
| Input actions | In `actions.png` and `actions-compact.png`, check shared keys, linked objects and locks. In `bindings.png`, look for the filtered gamepad choices. Compare `responses.png` and `responses-compact.png` for the selected action, trigger, vector and units. Verify that keyboard reassignment skips an occupied pair and Undo restores the previous action and signed values. |
| Lighting | Compare `lights.png` and `lighting-compact.png`. After scrolling a mesh inspector, select a spot and check that intensity, cone and orientation remain in reach. Compare `lighting-preview.png` and `lighting-budget.png` for four visible lights, 13 local shadow faces and one skipped request. Verify that Esc and Back to 2D preserve the camera and redo. |
| Bloom and sky | Check strength and threshold in `bloom.png`. Undo both and verify that 2D and pixel styles retain saved values. In `environment.png`, verify the Unicode filename, gain, degree units and visibility checkbox. Check the failed replacement, same-file reload and undo cases in the editor test. |
| Force fields | In `fields.png`, check the layer grid, field radius and feather guides. In `fields-compact.png`, verify the direction and center controls at 904 × 572. Confirm that picking, copying and removing a field leave an object with the same ID untouched. |
| Animation | In `sequence.png`, the timeline shows the final pose of a generated two-joint clip. The editor test compares every pixel of a PNG at the playhead with the clean viewport, then checks endpoint rewind, the playback clock and return to the rest pose. |
| Sprite animation | Check the selected cell and frame order in `sprites.png`, then inspect the 904 × 572 controls in `sprites-compact.png` and `sheet-compact.png`. In `sprite-sequence.png`, frame 2 starts at 0.290 s. The test compares a clean PNG with the playhead and checks that the preceding representable instant still shows frame 1. |
| Recovery and export | In `recovery.png`, verify that the message and Retry fit without covering the hierarchy. Compare `export.png` and `export-portrait.png` for the same shot at different aspects. A saved PNG should match the working pose without overlays. |
| Shutter | Compare `shutter-pose.png` with `shutter-frame.png`. The unkeyed marker is on the right. The recorded marker crosses the center. Check the exposure and source labels, then cancel from the footer at 150% density. In `shutter-movie.png`, check 24 fps, eight renders per frame and the 125% footer. |
| Portable projects | Check `project.png` and `project-compact.png` for folder controls and player modes at full and compact sizes. In `project-error.png`, a collision should leave the draft editable. In `project-created.png`, check the destination and a report of one asset for two references. In `project-moved.png`, the missing-folder error must clear the total size and footer. Verify native Browse, cancellation, clipboard and Open folder separately on Windows. |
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

### Sprite review, 29 December 2026

The 09:05:35 UTC Release editor test passed 274 checks and 340 with capture. Its SHA-256 was `A74D475975D267E3458A458FB33F8FE179C6CBFE154E67AE0B9E2F81BA0DFFFB`. I inspected the three new screenshots and the ten existing screenshots that differed from the previous release. The other nine images matched byte for byte.

The draft displayed the selected cell, matching thumbnail and holds of 29, 13 and 1 ticks at 100 fps. The 904 × 572 inspector kept both mirrors and Loop on one line, with Speed, Offset, Cinematic and Fit cell visible. In Cinematic, 0.290 seconds selected frame 2 and cell 7. A clean PNG matched the viewport and the previous representable instant selected the earlier hold. The [independent suite](qa-workbench.md) passed 927 assertions on the initial sprite build, including copying a clip shared with a locked sprite and checking the colors during reverse playback.

The next build passed the following software-rendered checks. The capture run includes the ordinary editor checks plus three readback checks per image.

| Release executable | Build time UTC | Passed | SHA-256 |
| --- | --- | --- | --- |
| `test-editor.exe` | 09:14:54 | 289 ordinary, 358 with capture | `5BA28E32453DF260A674F0629F272E7DA62561BD417CAB43DF9418C35C3C2ABB` |
| `test-qa-workbench.exe` | 09:15:07 | 927 independent | `FB21F9591E957C4A584C6E3F3304FBA55190D5911F43B900DDD5F00C65EBFA3A` |

All 22 existing PNGs were byte-identical to the first sprite run. The additional `sheet-compact.png` shows the complete dialog at 904 × 572, including the preview, three holds and every footer action.

The editor test opened a sheet that had never entered the camera view. The scene and viewport pixels stayed unchanged. Clearing the renderer cache left the draft's texture available across two more frames without repopulating the cache. A missing file left its grid editable. A hidden, locked sprite kept its clip while the test removed a different unused clip and restored it through undo. The test also crossed a loop boundary in both directions at 1.280 and 1.290 seconds. These checks use Windows software Direct3D and injected input. Physical display and device checks remain separate.

### Sprite grid validation, 29 December 2026

The 09:35:32 UTC integrated run passed all 32 test targets. The 09:33:32 editor binary passed 312 checks, including material overrides. The 09:34:23 independent workbench binary passed 936 assertions, including offscreen assignment and shared-grid rejection. The independent tests used an unseen 16 × 8 image with a three-column proposal and an unseen 10 × 8 partner with a four-column proposal. Both edits were rejected without uploading the unseen image or changing the scene.

The editor test separately checked a 10 × 8 base image with an overriding 256 × 128 color map. Four columns by two rows produced a square cell. The sheet reused the resident material image, and **Fit cell** changed a 4 × 2 sprite to 2 × 2. The test also covered a material without a color map, a path serving as both fallback and active texture, each of the four map types on a hidden sprite, and retiming an existing clip with unavailable artwork.

For 0.3.0, the final capture run passed 381 checks. All 23 PNGs matched the preceding 23-image review byte for byte. I rechecked the sheet and inspector at 904 × 572. The controls, frame holds and footer remained visible. Material overrides were verified through the editor's input, texture and scene-state checks. The screenshot fixture uses a sprite's original image.

| 0.3.0 Release test | SHA-256 |
| --- | --- |
| `test-editor.exe` | `199DCBD9380D1B19EE1ED372EFB0445FFA613FD397AA8E8529DE0FB3F0E980EB` |
| `test-qa-workbench.exe` | `C35D6E2FDFA38F5F2857BD26A3C8CE02F781EC85F2F36000F9E7EDCDCBE2CDA5` |

### Portable project review, 30 December 2026

The initial integrated editor run passed 353 checks, including keyboard mode selection, a Unicode folder collision and retry, exporting unsaved edits without modifying the source file, and sampling a camera one representable instant before a cut. The independent run passed 973 checks. It restored a missing linked file, retried in the same dialog and reproduced the selected sequence frame with the original images offline. The separate audio transport test failed its 24 Hz recovery check in that run. Editor results alone do not verify native player audio.

The subsequent transport and hidden player window checks passed. See the [player review](qa-player.md) for their scope. A separate early capture stopped during export from a deeply nested temporary directory. A console encoding error obscured the exact native failure. The staging license path measured 261 UTF-16 units in the reconstructed fixture. The editor test now uses a shorter private folder. Long destination paths are exercised separately by package tests.

The updated editor run passed 442 checks in capture mode, including 28 software-rendered frames. I inspected all five project screens. Both modes mention audio, the keyboard-selected folder name preserves Unicode, and the 904 × 572 report keeps the missing-folder error clear of the size readout and footer. The compact mode picker also fits at 150% display density. The automated test exercises an unavailable destination without launching Explorer. Native folder selection and successful Explorer launch remain manual checks.

### Input action review, 30 December 2026

The editor passed 390 ordinary checks and 489 with capture, including three Direct3D readback checks per image. I reviewed the five new images at their native sizes. At 904 × 572 the action dialog leaves 27 pixels above and below. The inactive locked user appears first. Both planar axes and the acceleration units fit in the inspector.

Keyboard reassignment skipped an occupied action and trigger pair. Undo restored the previous action, trigger and signed values. Editing X in 2D left the stored Z value of −2.125 unchanged. The editor also rejected adding and duplicating responses past the scene limit without changing the document.

The [independent editor suite](qa-workbench.md) passed 1,039 checks. It measured 1 m/s and 0.0875 m of travel after 20 ticks of +6 m/s² at 120 Hz and checked the final release across overlapping controls. These runs used software Direct3D and injected input. Physical gamepad handling and command-line replay require separate checks.

| 0.5.0 Release test | Build time UTC | SHA-256 |
| --- | --- | --- |
| `test-editor.exe` | 03:40:47 | `463FDE8BF0CF61347212EEEAC1A008BEC00C1E27FBF5BE88DE794B1040E8E38D` |
| `test-qa-workbench.exe` | 03:40:56 | `695855AEFAF80C9EA0294479B4B7480C12114CD95EB3C5C9F2454CD4D67FE8B4` |

### Camera view review, 30 December 2026

The Release editor passed 414 ordinary checks and 525 with capture, including 37 software-rendered screens. The [independent camera editor suite](qa-camera-editor.md) passed 135 checks. These included a 150% compact menu click, a signed target edit, both undo steps, two near-vertical stored poses and selection at different depths. The [general editor suite](qa-workbench.md) passed 1,039 checks.

I reviewed the four camera screens and the 2D Cinematic inspector. At 904 × 572, Top-down, Maximize and Reset have separate controls. In the 2.5D calibration image the box, cylinder and sphere are separated. Their bases rest on XY at Z = 0, with their centers toward negative Z. I checked the projected centers against the midpoints of the visible color bounds in both isometric images and Top-down. The measured coordinates agreed to within one pixel per axis. This image check depends on color thresholds, especially on shaded faces. The independent suite also probes object IDs directly.

The first 2.5D image had touching markers. Reorienting the fixture exposed an incorrect sunlight field name during compilation. The rebuilt capture uses the scene environment's sun. The 2D inspector now omits the unavailable camera view tip. These checks used injected input and software Direct3D. They do not establish physical monitor handoff behavior.

| 0.6.0 Release test | Build time UTC | SHA-256 |
| --- | --- | --- |
| `test-editor.exe` | 04:07:40 | `B2DDCBBEA60A6F1844ED1D5B718DAB48C8B4DBB047065548FE645666AB361404` |
| `test-qa-camera-editor.exe` | 04:07:44 | `D52035A3E73CB70FAEC90A51A345898C846F380BAE0CC9B4B0B9B282FDCEDE89` |
