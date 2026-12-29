# Independent physics review

Kepler, 29 December 2026. The integrated MSVC x64 Release executable built at 06:07:43 UTC **passed 144 standard checks and all 153 checks with `--accuracy`**. Both runs exited with code zero. The second count includes the first. The [suite](../tests/qa-dynamics.cpp) uses public scene, physics and runtime interfaces, separate vector arithmetic and analytic solutions.

The baseline produced 113 passes and 27 failures, plus four failures among nine optional accuracy checks. Several failures measured consequences of the same collision. Correcting the three ray misses also enabled four more distance and normal checks.

## Corrections verified in the integrated executable

* Flush seams preserve tangential motion in all three dimension modes. The solver distinguishes a persistent tangency from entry into a raised tile. The raised-step control still stops the box.
* Axis-aligned and rotated boxes share a double-precision ray test. Shallow hits, nearby misses, zero direction and nonzero direction scales from 10⁻⁷ to 10⁷ behaved as expected.
* The scalar tangent step kept the sliding velocity error below 0.005 m/s at all three tested headings with 64 iterations. Advancing rotation to each impact kept post-strike angle errors within 0.01° for the start, midpoint and end of the tick.

## Locked stack and build scope

I separately reran the two-box load probe. Each 1 kg box under 9.81 m/s² contributes 0.08175 N s per 120 Hz tick. The floor reported 0.1635 N s and the upper interface 0.08175 N s both with and without a distant rotated static collider. The locked solver transfers reaction impulses back along the supporting contacts. Its friction calculation still uses local impulses, as documented in [native physics](native-physics.md). The independent suite covers a five-body rigid stack with unequal masses. The signed-axis locked tests are in [physics.cpp](../tests/physics.cpp).

The two integrated runs and the separate probe preceded the 06:10:24 UTC change to `engine/physics.cpp` that skips re-sorting ordered intervals. That change requires a fresh build and retest. These results apply to the earlier executable.

## Reproduce

Run the two integrated checks below after rebuilding the Release targets.

```bat
build\out\Release\test-qa-dynamics.exe
build\out\Release\test-qa-dynamics.exe --accuracy
```

For an isolated reproduction from the repository root in an x64 Native Tools Command Prompt, run the following commands.

```bat
if not exist qa\kepler mkdir qa\kepler
cl /std:c++20 /O2 /MT /DNDEBUG /EHsc /utf-8 /DNOMINMAX /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /I. /Foqa\kepler\ /Feqa\kepler\qa-dynamics.exe tests\qa-dynamics.cpp engine\scene.cpp engine\runtime.cpp engine\physics.cpp engine\dynamics.cpp
qa\kepler\qa-dynamics.exe
qa\kepler\qa-dynamics.exe --accuracy
```

Both commands return a nonzero exit code if a selected check fails. The second includes all standard checks. A successful ray query enables additional distance and normal checks, so the total can rise when a miss is fixed.

## Original regression cases

**1. Flush tiles stop or launch a box with continuous collision enabled.** A unit box begins at (−1.5, 0.5, 0) with velocity (6, 0, 0) m/s. Two static boxes of size (6, 1, 4) centered at (±3, −0.5, 0) form a level floor. Gravity is −9.81 m/s² along Y. Damping, friction and restitution are zero. After 60 ticks at 120 Hz, the locked box stops at x = −0.5 m in 2D, 2.5D and 3D. A continuous floor gives the expected x = 1.5 m and speed 6 m/s. A freely rotating 3D cube tips 85° and rises by 0.216 m on the tiles. With friction 0.25 and rotation locked, the expected horizontal speed is 4.774 m/s and the actual speed is zero. A genuine raised step correctly blocks motion.

In the baseline, X could win a zero-depth axis tie at a corner that remained tangent along Y. The correction covers both `boxes` and `impactTime` in [collision.hpp](../engine/collision.hpp).

**2. Small ray directions produced false negatives.** A unit box at (1000, 0, 0) was missed by a ray from (0, 0.5004, 0) along (1, −5×10⁻⁷, 0) with a 2000 m limit. At x = 999.5 m the ray lies inside the box height. An oriented box at zero rotation was hit correctly. Both paths missed a ray from the origin along (10⁻⁷, 0, 0).

## Original accuracy measurements

The `--accuracy` option applies tighter physical targets to approximations in [dynamics.cpp](../engine/dynamics.cpp).

* **Sliding friction.** With 64 iterations a spinning-enabled unit cube slides over a single horizontal plane for 0.5 s from 6 m/s. Uniform friction 0.25 predicts a speed of 4.77375 m/s, with unchanged direction. The original velocity vector errors were 0.0784 m/s at 0° and 0.0704 m/s at 22.5°. At 45° the error stayed below 0.005 m/s. Scaling an anisotropic inverse-mass update onto a circular bound can bias the direction.
* **New spin at impact.** An initially stationary box receives an eccentric elastic sphere strike about a principal axis. The baseline produced the same −11.8543° turn for a strike at the beginning, midpoint or end of one tick. Exact results are −23.7086°, −11.8543° and 0°. The previous split angular update always spent half a tick at the new rate.

## What passed

* A torque-free symmetric top precesses about its constant angular momentum at angular speed |L|/I⊥. The unit-axis vector errors after one second were 0.003210, 0.000804 and 0.000200 at 60, 120 and 240 Hz. This is consistent with second-order convergence in this experiment. Relative angular momentum and kinetic energy errors stayed below 2×10⁻⁵ at the endpoints.
* Two unequal spinning spheres conserved linear and total angular momentum in glancing impacts. Impulses and kinetic energy loss matched independent sticking and sliding calculations. A sphere at 6000 m/s struck the rotated box corner at the predicted point, rebounded and traveled the remaining distance. Runtime contact entry and exit followed on consecutive ticks.
* The clipped face of two equal squares at 45° produced eight vertices, correct penetration and a centered contact. A centered stack of unequal masses under gravity along −X transmitted the correct loads despite reversed entity order.

An exploratory baseline test with five unit cubes, alternating 0 and 0.01 m horizontal offsets, friction 0.5, zero damping and restitution, six iterations and discrete stepping reached a top height error of 28 mm and a peak absolute vertical speed of 1.37 m/s over ten seconds. The revised rigid support code also propagates the first moment of the normal load. The offset and overhang cases belong to the separate physics suite. This review did not test editor interaction or benchmark throughput.
