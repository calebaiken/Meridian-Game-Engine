# Independent editor shutter checks

Mae, Lead Editor QA, Meridian 0.7 development, 30 December 2026.

**All 259 native checks passed after both movie cancellation fixes.** The [editor harness](../tests/qa-shutter-editor.cpp) drives Studio with synthetic ImGui input on a Direct3D 11 WARP device. It reads the preview texture submitted to the dialog and the PNG written through the queued export path. It passes test destinations directly to Studio after the point where a native file picker would return.

```powershell
ctest --test-dir build -C Release -R '^qa-shutter-editor$' --output-on-failure
```

## What a pixel should contain

A red bar 0.14 m wide moves from −8 m to +8 m in 0.25 seconds. Two transform keys give $x(t) = -8 + 16u^2(3-2u)$, where $u=4t$. The view spans 8 m vertically. With a frame of $W$ by $H$ pixels and a centered camera, a pixel center $j+0.5$ belongs to the bar when

$$
|j+0.5-W/2-x(t)H/8| < 0.07H/8.
$$

For $N$ samples, shutter angle $\theta$ and frame rate $f$, the uninterrupted shot uses times $t_i = t + ((i+0.5)/N-0.5)\theta/(360f)$. The harness evaluates that formula independently of the engine planner. At the playhead of 0.125 s, the 24 fps, 180° exposure uses 1/48 s. The test checks eight and four samples, changes the angle to 360°, then changes the shared rate to 30 fps. A pixel covered by $k$ samples has linear red $k/N$. The expected byte uses one final sRGB conversion. The test allows three byte levels of error and excludes positions within 0.1 pixel of a projected edge.

The green marker is fixed at (−3, 1.5) m. The editable pose translates the camera by +1 m and moves the red bar to (3, −1.5) m without keying either change. Both markers must move when switching between Current pose and Recorded sequence. The current pose stays sharp. One sample or zero degrees must recover the recorded instantaneous image byte for byte. Each same-size PNG must match its preview, including after switching back to a previously requested setting.

## Cuts and cancellation

* A view change from Top-down to Isometric and a separate object cut each switch a red center to green. Eight samples at 360° must stay in the outgoing shot one double before 0.125 s and in the incoming shot at the exact cut. Multi-sample output must expose no stale object ID.
* A separate final cut at exactly 0.25 s leaves the incoming shot a zero-width exposure. With the export modal open, the harness injects an engine seek from the previous representable double to the endpoint and back. It keeps revision, source, dimensions and requested shutter settings fixed. The final image must switch from eight red samples to a single green sample with zero accumulation bytes. Reversing the seek must reproduce the original preview bytes.
* Escape must clear the preview and source request. A deliberately invalid 33-sample schedule must leave an existing PNG byte-identical. Canceling after the first movie frame must preserve an existing destination, leave no temporary movie and allow another export.
* After still and movie operations the authored scene, draft, selection, playhead, transient pose time, dirty flag, revision and history depth are compared with the initial values.

## Media scope

The compact movie dialog runs at 904 × 572 logical pixels with 150% display density. The two exports use the same quarter-second scene and a generated silent mono PCM file at 24 kHz. The expected output is eight 852 × 480 frames at 30 fps, with one instantaneous sample or four samples at 90°. For output frame index 4 the harness checks the rendered pixels before H.264 compression against the same analytical bar trajectory.

The harness reads native H.264 and AAC packet timestamps through Media Foundation. The two exports must agree on packet counts and timestamps. The video cadence is 1/30 s and the AAC cadence is 1,024 samples at 48 kHz. The cadence tolerance is 100 microseconds. This checks container timing and shutter independence. It does not measure decoded audio fidelity, physical device latency or the native file picker.

## Initial candidate

The independent editor run completed at 04:20:05 UTC. All 188 checks passed in 2.03 seconds, including the analytical red-channel comparison and exact PNG readback. The two movies agreed on eight H.264 and thirteen AAC timestamps each. This run predates the added final-cut regression.

The first builder capture attempt stopped when the sandbox denied hard-link creation in its test directory. A separate run completed 560 checks. I reviewed the Current pose, Recorded sequence and movie dialogs from that completed run. Current pose disabled the shutter controls. At 150% density the recorded preview showed multiple sample positions, 8 renders and a maximum 20.83 ms exposure at 24 fps and 180°. At 125% density the movie dialog showed 24 output frames and up to 192 renders. All three views kept the controls and destination actions visible.

| Initial artifact | SHA-256 |
| --- | --- |
| `tests/qa-shutter-editor.cpp` before the endpoint addition | `3f0169f5b3b9af0fa2f5be0f3f1a9d767bf95b931655c5c790b185db5c689140` |
| `test-qa-shutter-editor.exe` built at 04:18:59 UTC | `033206e6bad80d647a095c82f6c3b613614ae867a7bcccde0704931c62dfa154` |
| Local `editor-first-qa.log` | `165047580f331abe8e9d64aac0b898421f831d3d9d968a584982a9572f9e511f` |

## Final cut and movie publication

The 04:29:15 UTC suite passed all 59 tests. The editor harness completed 211 checks in 2.69 seconds, including the final cut and the reverse seek. The cancellation scenarios below were added afterward.

For the replacement test the harness keeps a genuine eight-frame movie as the previous destination. It starts a six-frame export of the same scene at 24 fps with two samples and a 180° shutter. Studio draws the progress dialog through its normal ImGui frame loop. After frame six, the dialog must still be open and the destination must still contain every byte of the previous file. An uninterrupted export must replace it with a readable six-frame movie. Escape or a click held for three frames and released over Cancel must preserve the previous file, close the writer and remove its temporary output.

| Run on 30 December UTC | Native result | `test-qa-shutter-editor.exe` SHA-256 |
| --- | --- | --- |
| 04:32:09, `cancel-red.log` | Normal completion passed. Escape, holding Cancel and releasing it all failed. The first failing assertion was 222. | `d54e8653507f1d7fb90d077c9623403fce2ba95b3c505c6ec3023297c53d32f8` |
| 04:34:31, `cancel-green.log` | All 225 checks passed in 3.44 seconds, including each cancellation path. | `d3e0018433d5f8d52d697e3bf178527b660f396095da66304126827f15dbaf59` |

Both runs used the same test source with SHA-256 `1b8944ae133cecdc1ac1397c1e3731e35a09b267b085603713461e7db0510b6a`. The earlier frame loop could publish the new file before processing the progress dialog's input. The fix separates the last cancellable frame from saving.

## Queued input and viewport restoration

The extended fixture queues a complete click before the next frame, then repeats it immediately after a wheel event. A third case queues Escape after a secondary-button press. ImGui can split these events across multiple frames. Every case must preserve the earlier movie throughout the queue. A separate press on Cancel followed by a drag and release away from the button must allow the six-frame export to finish.

The first redraw after the writer becomes idle must submit the original viewport texture with the same pixels and no Rendering dialog in the draw lists. The harness supplies that redraw directly. It exercises Studio and ImGui without running the Win32 message pump or measuring a physical display.

The 04:37:59 UTC run in `queued-red.log` reproduced two missed cancellations. A fast click passed, but a wheel event followed by the same click failed. Escape after a secondary-button press also failed. The first failing assertion was 257. Dragging off the button, completing normally and the viewport restoration checks passed.

The editor now checks for deferred mouse and key events before it starts saving. The same fixture passed all 259 checks in 3.82 seconds at 04:39:04 UTC in `queued-green.log`. Both previously missed inputs preserved the previous movie byte for byte. Normal completion and release away from Cancel produced six video packets. The viewport returned on the first idle redraw.

| Artifact | SHA-256 |
| --- | --- |
| Extended `tests/qa-shutter-editor.cpp` | `9b69173d56c8f1a017616124983cdae74a9244929c295d2d6f609e48a240c26e` |
| `test-qa-shutter-editor.exe` built at 04:37:50 UTC | `53ab1111f8134d277f904a985f1274fd7c051bb8aa5e6bd42bfbef0015ba9722` |
| `test-qa-shutter-editor.exe` built at 04:38:57 UTC | `925f91c06ec9d03e314c885c41314e28b973c8746d7979b8cc1477b51b1cd27e` |
| Local `queued-red.log` | `7c19e3e2956cf9cf0f46b052aa2f49b048e1f6ada037dc637736701c4a6f4e5f` |
| Local `queued-green.log` | `87d6f97eb21127a4336eb84ffb2d12e52680c57e59bdb5c02b638b547389e25b` |
