# Editor workbench

Open **File > Commands** or press **Ctrl + P**. Type one or more words, use the arrow keys to move through matching actions, then press Enter. Commands that cannot run in the current workspace are omitted. The toolbar shows **Commands** on wide displays and a magnifying glass beside Redo on compact displays.

## Selection and hierarchy

| Action | Control |
| --- | --- |
| Pick one object | Click its name or rendered surface |
| Toggle one object in the selection | Ctrl + click |
| Select a hierarchy range | Shift + click an end row. Ctrl + Shift + click adds the range. |
| Select projected centers | Press Q and drag a rectangle from empty space. Ctrl or Shift adds to the selection. |
| Find by name, type or exact ID | Ctrl + F, then type a fragment or use #27 for ID 27. Press Enter to select the first match. |
| Select all matching rows | Ctrl + A outside a text field |
| Frame the group | F or double-click its name |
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

## Light sources

Choose **Hierarchy > + > Point light** or **Spot light**. A light starts two scene units above the camera target. Its small source mesh is hidden. Click the wire icon to select it, then move and rotate it with the standard tools. A selected spot displays the direction and outer cone over its first 2.2 metres or its shorter configured range. The guide is independent of shadow quality. Light icons and handles are editor overlays. For illumination use a 2.5D or 3D scene.

## Still images and movie editing

Choose **Export > Frame (PNG)** or press **Ctrl + E**. Use a preset, the viewport dimensions or a custom width and height. The limit is 8,192 pixels on either axis and 16,777,216 pixels total. A changed aspect ratio changes framing. A PNG contains the scene camera or the current working cinematic pose with no editor overlays. The editor redraws its working viewport immediately after the export.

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
