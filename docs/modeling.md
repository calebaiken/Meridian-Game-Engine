# Shape a box face

Use **Face taper** to narrow one side of a box while its base stays fixed. The six faces refer to the box's own axes. Rotating the object also rotates those axes.

1. In a **3D** scene, choose **Scene** and select one visible, unlocked box. Open **Face taper** below **Size** or press **Ctrl + P** and choose **Edit box face taper**.
2. Choose a **Local face** or click **Pick face**. Move over the model until the gold outline surrounds the intended face. Click to select it. Pick from the list to work on the far side without orbiting.
3. Drag **Face scale**, or **Ctrl + click** to type a percentage from 5 to 100. A scale of 50% halves both edge lengths on the selected face. It leaves that face with one quarter of its original area.
4. Select **Apply** to save the edit in the current scene. The whole change takes one undo step. Select **Cancel** to discard it. **Reset** previews the original full box and the default +Y face. Apply that preview to remove the saved taper.

**Esc** first exits face picking. A second press cancels the open draft. Closing the section or switching to a different selection also discards the draft. Until Apply, saves and exports use the last committed shape. Ordinary transforms, camera movement and viewing the opposite face do not bake the mesh.

The default box has a +Y face at 100%. At full scale you can keep a chosen face for later. An untapered box and any other full-scale variant share the same GPU mesh. Each box supports one local taper. Selecting a different face reassigns the operation. Imported GLB meshes stay linked to their source files.

**Physics stays independent.** A primitive box or sphere collider still uses the object's full dimensions. A tapered wall may therefore leave an invisible margin between its visible surface and its collider. The editor displays a reminder when the object has a body. There is no tapered collision hull in this version.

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

At the selected end this gives `s/2`, at the opposite end `1/2`. The shape keeps eight connected positions and twelve outward-facing triangles. Twenty-four render vertices preserve UV seams and the six sharp normal directions. The importer and shared primitive model do not change. The renderer shares geometry by face and exact scale and uses the original box as a conservative culling bound.

The picker checks the visible object ID before testing local planes. It casts through the center of the same ID pixel, using the view's near plane. From inside the shape the first exit wins. The six face names above also give the tie order for a point exactly on an edge or corner. Close crossings use floating-point residuals to distinguish planes whose parameters round to the same double. This improves the decision for the supplied local ray. It cannot restore precision lost during the earlier conversion from world coordinates.

See the [geometry and editor tests](qa-box.md), [Blender study](blender-modeling.md) and [release verification](release-0.9.0.md).
