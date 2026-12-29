# Independent editor checks

The [workbench regression executable](../tests/qa-workbench.cpp) exercises the native studio with Dear ImGui keyboard and mouse events, keyboard navigation enabled and a Windows WARP Direct3D 11 device. It uses its own scene fixtures, expected values and event sequences. Its only temporary project is a new process-specific local directory.

## Coverage

- Compare object orientations with scalar plane rotations in double precision. Check each basis vector and group position to a Euclidean tolerance of 0.00002 as the rotation traverses multiple turns. Include hidden objects and exclude locked objects when computing the editable center.
- Verify canceled edits against the original serialized scene. Test duplicate track offsets and cuts, branch replacement after undo and a full 64-step undo and redo chain.
- Save and reopen a Unicode scene filename. Isolate changes to the file timestamp, length and presence. The direct save must preserve an external change and leave the working copy dirty.
- Exercise a group inspector drag, F11, Escape, command palette arrow navigation, a locked transform track and cinematic framing at a compact 904 × 571 client size.
- Submit an exact ID from the hierarchy filter. Check that pan, cursor-centered zoom and framing leave a valid scene at the coordinate limits.

## Release retest

**Passed on December 29, 2026.** At 06:16 UTC I ran the Release editor test built at 06:13:59 UTC and the independent test built at 06:15:10 UTC. Both returned exit code 0. The editor reported 142 checks with capture enabled, and the independent suite passed all 726 assertions. The previously failing Enter, pan, zoom and framing cases all passed. The native console output is available locally in `team/results/qa_workbench.txt`.

I inspected the seven native WARP captures in `qa/mae/review2`. The gold primary and rose secondary outlines are visible on the objects and match the hierarchy row markers. The inspector labels X, Y and Z individually. At 920 × 610, the header, tool icons, numeric values and navigation hints remain legible. The lower inspector settings require scrolling. The command palette, export dialog and light controls fit their panels.

The recovery test deliberately asked the renderer for a 16,385 × 64 viewport. The captured panel identifies the viewport failure, offers **Retry** and explains that scene editing remains available. The suite verified that clicks cannot hit stale geometry, an explicit retry restores drawing, hierarchy edits and undo still work, and a failing preview preserves the unsaved scene.

The separate Release scene test also passed. Its mostly default 100,000-object fixture saved and reloaded in 1,790,264 bytes, including the tested material, light, transform key and Unicode overrides. A reduced byte budget forced a refused write and verified that the old file remained byte-for-byte intact. The material-name fallback was checked by source inspection only.

## Reproduction

After building the Release tests, run these commands from the repository root. Choose a fresh capture folder for each run.

```powershell
.\build\out\Release\test-editor.exe --capture qa\editor-retest
.\build\out\Release\test-qa-workbench.exe
.\build\out\Release\test-scene.exe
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
