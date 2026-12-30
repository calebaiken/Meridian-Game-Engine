# Independent camera editor checks

Mae, Lead Editor QA, Meridian 0.6 development, 30 December 2026.

**Pass for the tested 0.6.0 Windows x64 editor workflows.** The [editor suite](../tests/qa-camera-editor.cpp) uses a headless Studio instance, synthetic ImGui input and the Direct3D 11 WARP software rasterizer. Run it from the repository root after building the Release target.

```powershell
ctest --test-dir build -C Release -R '^qa-camera-editor$' --output-on-failure
```

## Acceptance criteria

The test calculates pointer positions independently of the engine camera helpers. The stored orbit places the eye 10 m from a target at (1, −2, 3) m. At a field of view of 53.130102°, the visible height through that target is 10 m. A stale 3 m span tests whether the first switch to a fixed view uses the current framing. Switching back must recover the orbit. Undo and redo must preserve the complete serialized document.

| Workflow | Expected observation |
| --- | --- |
| 3D view selection | The command palette preserves the selected object and changes the view in one edit. At 904 × 572 logical pixels and 150% scaling, a mouse click opens the shelf and selects Top-down. Ctrl+click followed by −4.25 in Look at Z translates the stored eye by −7.25 m. Each change has its own undo. |
| Projection and depth | The near red box wins both color and object ID against a farther blue box submitted later on the same ray. Hiding the front box reveals the rear one. One-metre spheres at depths 6.5 m and 13.5 m both include points 0.42 m from center and exclude points 0.58 m away. Switching off directional lighting changes more than 200 red-channel samples by over eight levels. |
| Picking and navigation | A click selects the projected object at normal and increased display density. Wheel zoom keeps an off-center point within 1.25 logical pixels and preserves height. A drag 44 pixels right and 23 up pans the camera with either right or middle mouse. The move tool translates the object in the opposite direction to the pan, with the same scale at 6.5 m depth. Shift changes height alone. Escape cancels and F frames the selection. A second pan starts with an exactly vertical stored orbit and must keep it vertical. |
| Editor guides | A light with no visible mesh remains selectable at its projected position. A field takes the pointer over a coincident sphere with the same numeric ID. Dragging edits only the field center. A separate 2.5D case sets the stored Z coordinate to −250,000 m and requires the XY guide to remain usable without overwriting Z. |
| Changing dimensions | Top-down must survive a temporary move to 2.5D, where it is dormant. Two cases start with offsets of (0, 0.0005, 0) and (0.000003, 0.0005, 0) m. A perspective pan must use the actual stored distance. Returning to 3D must retain that updated pose. A Free control must reset to the new dimension's default camera. |
| Simulation | A body moving at (3, −6, 9) m/s in zero gravity with damping disabled moves (0.5, −1, 1.5) m in 20 ticks at 120 Hz. The picker must find its new projected center. Stopping restores an unchanged source scene. |
| Layered view | Positive X rises right and positive Y rises left. A red marker 2.6 m toward negative Z must appear above the target and remain clickable. A blue marker 2.6 m toward positive Z must appear below it. Two spheres lie along the center ray, with the nearer one submitted first. Its ID must win. |
| Sequence | In the Cinematic workspace only K stores the view. After undo, redo and scene serialization, the camera holds Isometric to the last double before 1 s and switches to Top-down exactly at 1 s. |

For the movement reference, let $r$ and $u$ be rightward and upward screen deltas multiplied by the vertical span in metres and divided by the viewport height in logical pixels. Write $a = r/\sqrt{2}$ and $b = u\sqrt{3/2}$. A 3D isometric drag moves a point by $(a-b,0,a+b)$, a 2.5D isometric drag by $(a+b,b-a,0)$ and a top-down drag by $(r,0,u)$. Camera pan uses the opposite displacement. This inversion tests the visible motion and the preserved ground plane together.

In 2.5D, the camera looks along $(1,1,1)/\sqrt{3}$ with reference up −Z. The screen basis is $(1,-1,0)/\sqrt{2}$ right and $(1,1,-2)/\sqrt{6}$ up. A foreground displacement of −2.6 m along Z projects $2.6\sqrt{2/3}$ m above the target, about 181 logical pixels at a 10 m span and 853-pixel viewport height. The 3D isometric camera keeps its separate direction $(-1,-1,1)/\sqrt{3}$ with reference up +Y.

For the short stored orbits, the perspective visible height equals the eye distance $d$ at the chosen lens angle. For an eye offset $(x,y,0)$ a drag 80 pixels right and 37 up should move the target by $(-80y,80x,-37d)/853$. The tolerance is 5 × 10⁻⁹ m. These targets lie inside the near clipping distance, so the test reads the camera coordinates directly.

The harness reads scene pixels and object IDs. It does not exercise a physical mouse, desktop DPI transitions, the swap chain or hardware GPU drivers. See [camera geometry](qa-camera.md) and [renderer checks](qa-camera-render.md) for the separate CPU and graphics tests.

## First integration

The 04:00:27 UTC editor QA binary passed the first 120 assertions, including both short dormant pans. Check 121 failed on my simulated menu click. The initial menu capture showed the third row centered at y = 208 and the popup ending near y = 215. My original y = 218 missed the row. I corrected the test input to y = 208. The separate builder run passed 525 checks with captures. The 904 × 572 view showed distinct shelf, Maximize and Reset controls and three visible target fields.

That first candidate used the earlier Layered projection. Its SHA-256 was `da7950eef28b9d901932d6f808c89a5c26f4a89be5fbba947631f2f28fbd6acf` for the editor QA executable. I added three assertions for the revised foreground direction, depth and mouse selection after that run.

## Revised Layered candidate

I read the central CTest log completed at 04:04:43 UTC. All three independent camera suites passed. The CPU suite reported 385 checks. The renderer suite reported 221 checks, 62 draws and 117 ID probes. The 135 editor checks include the corrected compact mouse selection, signed Z entry, separate undos, both short dormant pans and the new negative-Z foreground and positive-XYZ sight line probes. The editor suite took 5.88 seconds. These results cover the tested candidate.

| Input or result | SHA-256 |
| --- | --- |
| `tests/qa-camera-editor.cpp` | `af5d9a1a025bd5fce1f61f4c391961c6ad73d8f3a17747ac327bd3d5c4f00463` |
| `test-qa-camera-editor.exe` built at 04:04:04 UTC | `af08332cdc99ac0be4542d653bd1a79fcd8c029477890beaf1df3f5ab56745e7` |
| Local `layered-independent.log` | `fae8eb2960c3675beedc3356f4d2b7ee7e4784191ce6eb12e45c0616a25ec55e` |

## Release verification

All 53 central release suites passed at 04:09:48 UTC. The final binaries ran 135 independent camera editor checks in 5.47 seconds, 1,039 independent workbench checks in 6.42 seconds and 414 regular editor checks in 5.28 seconds. The separate 525-check capture run includes the regular checks. It produced 37 distinct images. I reviewed all four camera views from that run. The Layered view now shows the cylinder standing above its XY footprint. The 3D Isometric and Top-down views have distinct XZ grids, shaded shapes and visible shadows. The compact view selector, Maximize button and three target fields remain separate.

I measured the colored silhouettes in the 904 × 572 Top-down screenshot. The 455 × 438 viewport, centered at (422.5, 323), has a 7.25 m span. Predicted centers are $(422.5 + 438X/7.25, 323 - 438Z/7.25)$. Measured centers are midpoints of the outer pixel edges of each color mask. Shadows and grid lines are excluded. The largest center error is 0.691 pixel.

| Shape | Predicted center | Measured center | Predicted width | Measured size |
| --- | --- | --- | --- | --- |
| Box | 289.59, 383.41 | 289.5, 383.5 | 108.74 | 109 × 109 |
| Cylinder | 422.50, 202.17 | 422.5, 202.0 | 84.58 | 85 × 84 |
| Sphere | 543.33, 371.33 | 543.5, 372.0 | 96.66 | 97 × 96 |

I read all six entries in the 1,864,143-byte ZIP and matched them against the staging record, staged files and the built executables or original license texts. The executable hashes also appear in the release log. Both staged applications report version 0.6.0. I did not launch the archived applications.

| Release artifact | SHA-256 |
| --- | --- |
| `Meridian-0.6.0-win64.zip` | `ee458505817a885c52e3a34e33301c654a1aef0da727e96cfd5ea2fde1f3ee77` |
| `Meridian.exe` | `9c76383eaaad352b0b63067d8c479acc646e9570124b2eff436b16725c81505d` |
| `test-qa-camera-editor.exe` | `d52035a3e73cb70faec90a51a345898c846f380bae0cc9b4b0b9b282fdcede89` |
| `test-qa-workbench.exe` | `85fbc80c491659f79f54c15108596f3b0dacdaa2a7d211ed0385c73bc081ff65` |
| `test-editor.exe` | `b2ddcbbea60a6f1844ed1d5b718dab48c8b4dbb047065548fe645666ab361404` |
| `camera-top.png` | `b0e7af69c4ea2139289bf2d35e9580387cfe5e890d9ee145e2b1d33b623070d0` |
