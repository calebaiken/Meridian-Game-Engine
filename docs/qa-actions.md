# Digital action replay in 0.5

The [Windows PowerShell test](../tests/actions.ps1) passed **260 checks across 50 launches** on 2026-12-30. Two isolated runs and the full 47-test Release run agreed on the same binaries. Both WARP snapshots matched their corresponding CLI renders byte for byte. In the full run the replay suite took 7.54 s and the [hidden window test](../tests/qa-player-window.cpp) passed the unbound simulation, sequence and bound keyboard trials in 1.72 s. All input was synthetic.

## Reproduction

Use a trusted Windows build with the console, editor and player in the same directory.

```powershell
powershell.exe -NoLogo -NoProfile -NonInteractive -ExecutionPolicy RemoteSigned -File tests/actions.ps1 -Cli build/out/Release/meridian-cli.exe
```

| Tested executable | SHA-256 |
| --- | --- |
| Meridian.exe | `90A4190CDB4DA6EE285D45D11E0F258DB734A23DB0204EB546B0D878372DA27D` |
| MeridianPlayer.exe | `839F61DFBCAF1D784D9FBE8CAE50C9F496DE711A0F8457A0579DA9A42AD74AAF` |

## Motion and event order

One unanimated 1 m box starts at (−4, 0) m with zero velocity. There is no gravity or damping. Each 4 Hz tick applies the action responses before integrating position. Holding Thrust adds 2 m/s along X per tick. Its press adds 2 m/s along Y and its release subtracts 1 m/s along Y. Pressing TrimΔ adds 2 m/s along X.

| Tick index | Ordered events | Expected velocity (m/s) | Expected position (m) |
| --- | --- | --- | --- |
| 0 | Thrust down twice | (2, 2) | (−3.5, 0.5) |
| 1 | None | (4, 2) | (−2.5, 1) |
| 2 | Thrust up, TrimΔ down then up | (6, 1) | (−1, 1.25) |
| 3, tap | Thrust down then up | (6, 2) | (0.5, 1.75) |
| 3, hold | Thrust up then down | (8, 3) | (1, 2) |

Both seven-event traces start from the same scene. The test compares the direct step output with the saved and reloaded pose, then renders the saved scene and compares it to the player replay. It checks the new centers at (84, 26) and (88, 24) and the vacated center at (48, 40). A new invocation from the saved hold pose must begin with no held inputs.

## Initial failure and correction

The first integration run stopped at the tap pose because the fixture required exact real-valued positions. Running successive prefixes showed the first difference at tick index 1. The [solver](../engine/physics.cpp) divided that tick into three single-precision substeps, giving X = −2.500000238418579 m. The tap used 2, 3, 4 and 4 substeps, and the hold used 2, 3, 4 and 5.

| Final case | Measured position (m) | Absolute distance from expected (m) |
| --- | --- | --- |
| Tap | (0.4999997615814209, 1.75) | 2.3842 × 10⁻⁷ |
| Hold | (0.9999997615814209, 1.9999998807907104) | 2.6656 × 10⁻⁷ |

The original box and expected values remain unchanged. The test permits at most **10⁻⁶ m absolute Euclidean error** in the planar position against the hand calculation. Z, velocity, IDs, direct versus saved pose components and image bytes must still match exactly. A separate diagnostic using a 2.5 × 2 m box produced one, one, two and two substeps and both hand-calculated poses exactly.

Windows PowerShell 5.1 reports fractional JSON numbers as decimals. An intermediate type check rejected those values and was corrected before both passing runs. Separate guard probes rejected null, a numeric string, NaN, both infinities, an out-of-bound deviation and a missing position.

The suite also covers an empty trace, out-of-order or unknown events, invalid fields and types, missing files and output preservation. It checks 16,384 events and 1 MiB independently at the limit and one unit over. These results cover software rendering and synthetic inputs. They do not measure physical input latency or hardware rendering.
