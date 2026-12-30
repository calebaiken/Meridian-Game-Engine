# Sprite sheet retest

Both Direct3D 11 hardware and WARP reported the same [two initial failures](../20261229-085315/console.txt) on December 29, 2026.

- Flat rendering used the depth buffer, which blocked the last sprite in a stack. The Flat pass now follows scene order for color and selection.
- The movie check assumed constant speed. The authored transform uses cubic easing. The [frame comparison](../20261229-085315/expectation.csv) accounts for all nine failures and shows the original reporting limit of three codes on the other five frames. The correction retained all 350 screen positions and both error limits.

The [retest](console.txt) passed all 5,334 assertions per driver. The top sprite returned ID 2,147,483,647. Peak preview RGB error fell to one code and peak decoded luma error to two.

The [first manifest](../20261229-085315/inputs.csv) and [retest manifest](inputs.csv) identify the tested binaries using repository-relative paths and SHA-256 hashes. The [QA report](../../../qa-sprites.md) gives the numeric references, scope and reproduction commands.
