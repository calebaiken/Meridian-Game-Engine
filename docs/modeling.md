# Shape a box face

Use **Face taper** to narrow one side of a box while its base stays fixed. The six faces refer to the box's own axes. Rotating the object also rotates those axes.

1. In a **3D** scene, choose **Scene** and select one visible, unlocked box. Open **Face taper** below **Size** or press **Ctrl + P** and choose **Edit box face taper**.
2. Choose a **Local face** or click **Pick face**. Move over the model until the gold outline surrounds the intended face. Click to select it. Pick from the list to work on the far side without orbiting.
3. Drag **Face scale**, or **Ctrl + click** to type a percentage from 5 to 100. On a sharp box, 50% halves both edge lengths on the selected face and leaves one quarter of its original area.
4. Select **Apply** to save the edit in the current scene. The whole change takes one undo step. Select **Cancel** to discard it. **Reset** previews the original full box and the default +Y face. Apply that preview to remove the saved taper.

**Esc** first exits face picking. A second press cancels the open draft. Closing the section or switching to a different selection also discards the draft. Until Apply, saves and exports use the last committed shape. Ordinary transforms, camera movement and viewing the opposite face do not bake the mesh.

The default box has a +Y face at 100%. At full scale you can keep a chosen face for later. Sharp boxes at full scale share the same GPU mesh regardless of the selected face. Each box supports one local taper. Selecting a different face reassigns the operation. Imported GLB meshes stay linked to their source files.

**Physics stays independent.** A bevel or taper changes the visible surface. The box collider keeps its full dimensions and sharp corners, so a cast or contact may hit outside the visible surface. A sphere collider also keeps its original radius.

## Round box edges

Use `bevel` on a box in 2D, 2.5D or 3D. For example, this entity requests a 0.4 m radius with three steps per 45° arc.

```json
{"id": 1, "shape": "box", "size": [3, 2, 0.5], "bevel": {"radius": 0.4, "segments": 3}}
```

The renderer rounds the box **before** tapering it. The effective radius is the smaller of the requested radius and 49% of the shortest full side, including depth in planar scenes. Here the depth limits the radius to 0.245 m. Increasing the depth to 1 m restores the requested 0.4 m without editing the bevel.

`meridian-cli schema` reports the bounds in `boxBevel` and defaults in `entityDefaults.bevel`. The radius accepts 0 to 49,000 metres. Zero leaves the edges sharp. The integer `bevel.segments` accepts 1 to 8 and defaults to 3, giving six steps across a 90° corner. This setting is independent of the entity's `segments` field.

Compact saves omit the default pair (0, 3). A different segment count survives even at radius zero. Inspect and patch expand both fields. To convert the box to another shape, clear both bevel and taper in the same edit or beforehand.

## Scene data and automation

The native scene format accepts a `taper` property on boxes in 2D, 2.5D and 3D. The interactive face picker is available in the 3D Scene workspace. This complete scene narrows the top of a three-metre-wide box to 1.5 metres.

```json
{
  "version": 1,
  "dimension": "3D",
  "entities": [
    {
      "id": 1,
      "shape": "box",
      "size": [3, 2, 2],
      "taper": {"face": "positiveY", "scale": 0.5}
    }
  ]
}
```

Use `meridian-cli schema` to read `boxTaper.faces`, `minimumScale` and `maximumScale`. The face strings are `negativeX`, `positiveX`, `negativeY`, `positiveY`, `negativeZ` and `positiveZ`. The scale is a fraction. Inspect and patch expand defaults, so the following [guarded edit](automation.md) works even on a box saved before face editing was introduced.

```json
[
  {"op": "test", "path": "/entities/0/id", "value": 1},
  {"op": "test", "path": "/entities/0/shape", "value": "box"},
  {"op": "replace", "path": "/entities/0/taper", "value": {"face": "negativeZ", "scale": 0.75}}
]
```

Compact saves omit the entire default value. A nondefault face at scale 1 remains authored. Clear the taper before converting a box to a different shape. Older editors cannot read a file with a saved taper, so keep a separate copy if the file must open there.

## Geometry and picking

The local box spans ±0.5 on each axis. For an axial coordinate `a`, signed face direction `d` (−1 or +1) and scale `s`, the transverse half-width is

```text
h(a) = (1 + s) / 4 − d (1 − s) a / 2
```

At the selected end this gives `s/2`, at the opposite end `1/2`. With zero bevel radius the shape keeps eight connected positions and twelve outward-facing triangles. Twenty-four render vertices preserve UV seams and the six sharp normal directions. The original box bounds both tapered and beveled geometry.

The face picker checks the visible object ID, then tests the six planes of the sharp taper cage. Rounding the edges adds no selectable faces. The picker casts through the center of the same ID pixel, using the view's near plane. From inside the shape the first exit wins. The six face names above also give the tie order for a point exactly on an edge or corner. Close crossings use floating-point residuals to distinguish planes whose parameters round to the same double. This improves the decision for the supplied local ray. It cannot restore precision lost during the earlier conversion from world coordinates.

See the [geometry and editor tests](qa-box.md), [Blender study](blender-modeling.md) and [release verification](release-0.9.0.md).
