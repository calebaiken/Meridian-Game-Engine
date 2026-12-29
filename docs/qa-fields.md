# Independent field checks

Kepler, Lead Physics QA, 29 December 2026.

**Accepted for the tested Windows x64 Release build.** The expanded suite passed 747 deterministic checks. A repeat with two optional timing checks passed 749 in total. The two runs produced identical numerical rows. The [evidence record](evidence/physics/qa-fields.json) preserves the initial failure, independent diagnostic, arguments, output, timings and SHA-256 identities.

The [independent suite](../tests/qa-fields.cpp) uses public interfaces, closed-form trajectories and quadrature. No field implementation routine supplies a reference answer. The refinement and replay trials cover 2D, 2.5D and 3D on both solver paths. The swept-impact trial exercises continuous collision in all three modes. All checks remain active in Release.

## What the fields represent

The inverse-square test uses Newtonian attraction from a prescribed, stationary source with a softened potential. The potential has a finite value at its center. Cutoffs, source ramps, acceleration limits and signed repulsion are design controls. The model has no reciprocal source motion, relativistic propagation or gravitational effect on time.

Radial drive, directional thrust and vortex entrainment are authored accelerations. The propagation speed sets when the effect reaches a point. A finite speed does not simulate a travelling wave equation. Vortex entrainment dissipates motion relative to a target velocity and can inject energy in the world frame. The tests check those declared laws. They cannot establish physical feasibility.

## Acceptance criteria

### Softened circular orbit

Take a particle at radius $R=2$ m with softening $b=0.5$ m. Set $\mu$ to the stored float value of $(4.25)^{3/2}$ m³/s². The circular solution follows from balancing centripetal acceleration with the softened attraction,

$$
\omega^2=\frac{\mu}{(R^2+b^2)^{3/2}},\qquad
\mathbf{x}(t)=R\left[\mathbf{e}_1\cos(\omega t)+\mathbf{e}_2\sin(\omega t)\right].
$$

In 3D the second basis vector is $(0,3/5,4/5)$. The planar trials preserve a stored depth of 19 m and a stored Z velocity of −7 m/s. The trajectory stays well inside the field with no drag, gravity, acceleration cap or other body. At each of 20, 40, 80 and 160 Hz, measure every tick for two seconds. Let $h$ be the tick duration.

| Quantity | Bound over the entire trial |
| --- | --- |
| Euclidean position error | At most $(3\,\mathrm{m/s})h$ |
| Specific energy error in $v^2/2-\mu/\sqrt{r^2+b^2}$ | At most $(2\,\mathrm{m^2/s^4})h^2$ |
| Error in specific angular momentum projected onto the orbit normal | At most 0.000020 m²/s from $R^2\omega$ |
| Position error ratio when doubling the frequency | Between 1.8 and 2.2 |

The energy bound applies to this circular initial condition and time interval. A kick followed by drift is first order in trajectory position. These bounds do not extend to arbitrary orbits or long-term stability.

### Authored controls

* Inside a 2 m core, strengths +8 and −8 m/s² produce $x''=\mp4x$ with time in seconds. From $x(0)=0.25$ m at rest, the reference positions at one second are $0.25\cos 2$ m and $0.25\cosh 2$ m. Both paths stay inside the core. The endpoint error must not exceed $(1\,\mathrm{m/s})h$, with the same 1.8 to 2.2 refinement ratio.
* At a fixed point 5 m away, a start delay of 0.125 s and propagation speed of 8 m/s give arrival at 0.75 s. Integrate the clipped half-second cubic rise with two-point Gauss quadrature, which is exact for cubics, then add the plateau. Check 24 different intervals in each mode, an instantaneous step, instantaneous propagation and a millisecond sample of a million-second rise.
* A signed vortex and a second zero-spin source relax the velocity at rates 2 and 3 s⁻¹. With constant thrust of 10 m/s² along X, the frozen-pose solution is $v(t)=v_\infty+(v_0-v_\infty)e^{-5t}$. The target velocity is capped at 3 m/s before relaxation. Check the oblique 3D axis, unchanged planar Z, a limited response, stiff damping, opposing sources and the separate combined acceleration limit.
* An inelastic barrier must absorb 30 N·s from a 1 kg body accelerated at 120 m/s² for 0.25 s. A sensor before the barrier must register zero impulse. The farther sensor must stay unreachable. A translational sweep requires one increment. A separate noncolliding kinematic cube turning 30° in the same tick requests three increments. With one allowed, the substep limit must activate. With four allowed, the solver must take three and report no limit. All three cases must report exactly one field contribution and one swept impact.

### Isolation, validation and replay

The suite checks eligibility independent of collision masks, highest-bit field membership, dynamic sensors of different mass, disabled and immovable bodies, the strict radius boundary, one stored coordinate just inside it, zero net acceleration, bad inputs and failure before partial mutation. A 65th source must be rejected. All 64 allowed sources can act together.

The scheduling trial enables a delayed source in the first callback and requests a different tick rate. It checks velocity before drift, the order of gravity and damping, the next tick's duration, and separation from the authored playback clock. A mixed four-source scene compares stored position and velocity with exact equality across reversed field order, direct stepping, eight-tick batches and runtime reset. Empty and disabled scenes must follow the same path and produce no field activity. These checks establish repeatability for the tested executable and inputs only.

## Cost and reproduction

Run from the workspace root after building the Release test target.

```powershell
ctest --test-dir build -C Release -R "^qa-fields$" --output-on-failure
& .\build\out\Release\test-qa-fields.exe --benchmark
```

The optional benchmark times only `applyFields` on scenes with one or 8,192 dynamic bodies. It alternates measurement order over 101 paired batches after warmup. Each batch contains 8,192 calls for an empty list or 128 calls for 64 disabled sources listed in reverse ID order. Report the median and nearest-rank 95th percentile of per-batch mean call cost. All work counters must stay zero. On the local Windows x64 host, the large-scene median must be below twice the small-scene median plus 200 ns, with absolute limits of 200 ns empty and 10 µs for 64 disabled sources. These generous ceilings detect unintended traversal of thousands of bodies. They are optional host checks, separate from deterministic correctness.

For a separate whole-solver comparison, preserve the existing `test-physics.exe --benchmark` workloads. Run six pairs of the pre-field and integrated builds on the same machine, alternating which executable goes first. Compare per-workload median and 95th percentile tick times. A change greater than 15% in the median of paired median ratios warrants investigation. Whole-build timing is sensitive to unrelated changes and competing activity.

### Pre-integration result

An isolated MSVC x64 Release run passed 299 direct assertions including the two timing checks. It linked the field implementation against a temporary declaration of the proposed scene data. It excluded scene validation, solver integration and runtime replay. Median and 95th percentile values below are in nanoseconds per call, rounded to the nearest nanosecond.

| Sources | One body median | One body p95 | 8,192 bodies median | 8,192 bodies p95 |
| --- | ---: | ---: | ---: | ---: |
| Empty | 8 | 10 | 9 | 11 |
| 64 disabled | 1,488 | 1,902 | 1,496 | 1,816 |

The preserved pre-field physics benchmark has SHA-256 `b4a51fab47f2ad13c1576412b8f82691c21b1512c62a140a0079a7e8c6900222`.

### Initial integrated run and correction

The initial Release test executable `b34c1f759d5f` failed 3 of 678 checks, one in each dimension. The test incorrectly assumed that fast translation alone would request substeps with continuous collision enabled. The solver uses analytic translation sweeps in this case. The measured impact impulse, sensor contacts and final state already met their bounds.

An independent probe linked against the same Release library `8d13b411d441` reproduced the behavior below in all three dimensions. The cube turns $\pi/6$ rad. Its largest angular increment request is $\lceil(\pi/6)/0.2\rceil=3$. The cube has an empty collision mask and sits 20 m away.

| Motion | Allowed increments | Measured increments | Substep limit |
| --- | ---: | ---: | --- |
| Translation only | 1 | 1 | Clear |
| Translation and rotating cube | 1 | 1 | Set |
| Translation and rotating cube | 4 | 3 | Clear |

Each of the nine trials reported one affected body, one field contribution, one swept event and two contacts. Sensor 20 received zero impulse, wall 21 received 30 N·s and sensor 22 remained unreachable. The body stopped at −0.1 m. The revised test checks all three substep outcomes independently and preserves the original impact thresholds. This correction required no change to the engine.

## Integrated acceptance

The run began at 08:29:48 UTC on 29 December 2026. The SHA-256 prefixes were `315ee1ddb825` for the field QA executable, `442a57797933` for its source and `c4306dab3f34` for the integrated physics benchmark. All recorded input hashes matched before and after the run. Every process returned zero. This signoff covers native field simulation on the tested build. It makes no claim about the editor, other platforms or the physical feasibility of the authored controls.

### Reference errors

Each cell gives the largest observed error across both solver paths and the three dimensions. Different trials can supply different maxima.

| Tick rate | Position (m) | Specific energy (m²/s²) | Specific angular momentum (m²/s) |
| --- | ---: | ---: | ---: |
| 20 Hz | 0.135818 | 0.00418873 | 1.19634 × 10⁻⁶ |
| 40 Hz | 0.0685379 | 0.00101232 | 5.88255 × 10⁻⁷ |
| 80 Hz | 0.0344162 | 0.000249971 | 1.81202 × 10⁻⁶ |
| 160 Hz | 0.0172456 | 0.0000635856 | 2.44219 × 10⁻⁶ |

Across the 18 within-trial frequency doublings, the ratio of coarse to fine position error ranged from 1.982 to 1.996. At 160 Hz the largest one-second endpoint error was 1.424 mm for the radial oscillator and 5.656 mm for the repeller. Angular momentum error remained within its bound but did not decrease monotonically with smaller steps.

### Inactive cost

Median and 95th percentile of batch means in nanoseconds per call for the integrated field function follow. All four workloads reported zero affected bodies, contributions and clips.

| Sources | One body median | One body p95 | 8,192 bodies median | 8,192 bodies p95 |
| --- | ---: | ---: | ---: | ---: |
| Empty | 6.36 | 6.70 | 6.21 | 6.29 |
| 64 disabled | 1,588 | 1,644 | 1,589 | 1,626 |

The whole-solver comparison used the same three benchmark function bodies in both versions. All six prior runs passed 582 benchmark-mode physics checks each. All six current runs passed 681 each. The timing columns are medians over six per-run statistics, in milliseconds per tick. The ratio column is the median of the six individual current-to-prior median ratios.

| Workload | Prior median | Current median | Prior p95 | Current p95 | Paired ratio |
| --- | ---: | ---: | ---: | ---: | ---: |
| 128 resting boxes, 2,048 tiles | 0.5995 | 0.5710 | 0.6781 | 0.6484 | 0.932 |
| 128 oriented boxes, one floor | 0.3131 | 0.2887 | 0.3296 | 0.3061 | 0.930 |
| 128 rotating sensors crossing spheres | 0.3129 | 0.2987 | 0.3401 | 0.3243 | 0.980 |

All three paired medians stayed inside the predeclared 15% investigation band. Individual ratios ranged from 0.579 to 1.140 across the 18 workload pairs. The spread on this shared host prevents attributing a speedup to the change. These whole-solver timings cover scenes with no authored fields. The separate function benchmark measures the cost of keeping disabled sources in a scene.
