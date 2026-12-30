# Group pivot QA

Mae, Lead Editor QA, Meridian 0.8 candidate, 30 December 2026.

**All 698 independent checks passed in 4.08 seconds.** The focused Release run finished at 04:55:23 UTC with all nine suites passing. To repeat the pivot suite on a built checkout, run

```powershell
ctest --test-dir build -C Release -R '^qa-pivots$' --output-on-failure
```

## What the test distinguishes

The [fixture](../tests/qa-pivots.cpp#L25) selects three editable objects at X = −4, −1 and 8 m, plus a locked active object at 90 m. The middle editable object is hidden. The [shared handle](../editor/viewport.cpp#L125) belongs at the editable mean of 1 m. The midpoint between the outermost editable origins would be 2 m. Doubling about **Selection center** must give X = −9, −3 and 15 m. **Individual origins** must double sizes while preserving positions. The locked object and an unselected object must stay unchanged.

The [rotation checks](../tests/qa-pivots.cpp#L70) compare three local basis vectors per object against independent quarter turns. [Pointer drags](../tests/qa-pivots.cpp#L229) exercise 2D, 2.5D isometric and 3D perspective, isometric and top-down views. Checks include snapped movement, 2D thickness, axis scaling, both [palette choices](../editor/dialogs.cpp#L197), undo, redo, [Escape and focus loss](../tests/qa-pivots.cpp#L288).

## Evidence and limits

The separate 589-check editor run [captured the pivot view](../tests/editor.cpp#L373). In the 1422 × 853 image, four gold origin markers and one shared rotation handle were visible. The inspector showed **Individual origins** and its explanation without clipping.

The native harness injects ImGui events on Direct3D 11 WARP at 100% and 150% scale. Physical input, hardware GPUs and monitor switching remain untested here.

| First candidate artifact | SHA-256 |
| --- | --- |
| `tests/qa-pivots.cpp` | `407eaa9d04b4f88495f9d0eea44f8080e82cab5ab661c923031c024e98dad7f1` |
| `test-qa-pivots.exe` built at 04:53:12 UTC | `e6dff412a7f8974911af81f27b172d07e8e03e78e74ef9c3459e480adef9c8e2` |
| Local `target-first.log` | `1a114bc6f81e2fd864b42f5f4c0b118fd4f672236bf7cb8b1778e7f27a66ccad` |
| Local `pivot.png` | `1160ff0e1561db1d43019928c12bfba602e8ecc2579d025773009d65787ac1ac` |
