# Independent action response checks

Kepler, Lead Physics QA, 30 December 2026.

**Native CPU response checks passed for the 0.5 development build.** The 03:34 UTC Windows x64 Release CTest run reported 236 [independent checks](../tests/qa-responses.cpp) with zero failures, plus 240 [implementation checks](../tests/responses.cpp). The independent run took 0.20 s. A separate rational calculation reproduced the five reference rows, three hold distances, final binding release and decimal cancellation below.

At 8, 32 and 128 Hz, X velocity finished at 10 m/s in every case and X positions were 6.5, 6.125 and 6.03125 m. The field fixture reported 4.16833 m/s at console precision and passed its full-precision tolerance. The counter saw zero ordinary allocations across 256 warmed Runtime ticks and zero across 512 direct calls.

| Reviewed artifact | SHA-256 |
| --- | --- |
| Independent source | `c6dca7ad755a8d65ff306e79ce9539ea8cabee066441fcf6718d7e71f6eca957` |
| Release test executable | `25643bd253c56fcdfb2f2b348d1ccc5ee05099b42f219e5b16a7c14100637942` |

The separate 03:41 UTC host run failed its exact tap position comparison. Single-precision arithmetic with the fixture's three subdivisions on its second tick predicts X = 0.4999997615814209 m at the end, about 0.24 µm short of 0.5 m. That is an independent prediction. The failure message printed only the expected position.

The later 47-test Release run repeated the CPU result and passed all 260 [host replay checks](../tests/actions.ps1) across 50 launches. The host comparison now allows 1 µm in the XY position norm. Both tap and hold retained exact velocities and produced player frames matching the CLI. The CPU tests above retained their original criteria.

## Reference motion

An isolated body starts at rest with zero gravity and damping. Holding Drive supplies acceleration $(8,-4,16)$ m/s². A press adds $(2,1,3)$ m/s and a release adds $(-1,1,-2)$ m/s. Each completed tick advances position with the updated velocity. Repeated events of the same kind within one tick give a single flag.

The first call advances 1/16 s at 8 Hz, leaving the press pending. Another 3/16 s completes two ticks. All entries in the following table are exactly representable as binary fractions.

| Tick | Input in the snapshot | Expected velocity in m/s | Expected position in m |
| --- | --- | --- | --- |
| 1 | Press and hold | (3, 0.5, 5) | (0.375, 0.0625, 0.625) |
| 2 | Hold | (4, 0, 7) | (0.875, 0.0625, 1.5) |
| 3 | Release all | (3, 1, 5) | (1.25, 0.1875, 2.125) |
| 4 | Three taps ending up | (4, 3, 6) | (1.75, 0.5625, 2.875) |
| 5 | Press, release, press | (6, 4.5, 9) | (2.5, 1.125, 4) |

Both discrete and continuous solvers must reproduce the table in 3D. In 2D and 2.5D the X and Y values must match while depth remains 7 m and the stored Z velocity remains −13 m/s. Reset clears the held input without adding a release impulse.

For a fresh one-second hold at $f$ ticks per second, the end-of-tick horizontal velocity is $2+8n/f$ m/s at tick $n$. Its sum over all ticks, multiplied by the tick duration, gives $6+4/f$ m. Four equal wall-time advances must finish at 10 m/s on X for every tested rate. Expected distances are 6.5, 6.125 and 6.03125 m at 8, 32 and 128 Hz respectively.

## Integration boundaries

* A shared W binding activates two actions. Holding Up before releasing W keeps just one active. Releasing the last binding leaves velocity (−2, 0, 0) m/s at position (0.875, 0.5, 0) m. Resetting the input map during a later hold must clear it silently.
* A 0.125 m wide body crosses a sensor at X = 0.75 m. The initial response gives 12 m/s and 1.5 m of travel. Eight capped discrete subdivisions and a continuous sweep should both report Enter. On the next tick, acceleration alone produces 16 m/s and the pair exits. The discrete trajectory passes through the sensor center on subdivision four.
* A callback replaces the response list, sets the initial velocity, requests 16 Hz in place of 8 Hz and changes two action states. The new records and velocity affect the current tick. New input and the rate change affect the next. Three ticks finish at 0.25 s.
* A separate callback sets X velocity to 2 m/s. A press adds 6 m/s before a zero-spin vortex relaxes velocity at 2 per second for 0.25 s. Gravity adds 0.5 m/s, then damping acts at 1 per second. The expected velocity is $(8 e^{-0.5}+0.5)e^{-0.25}$, approximately 4.16833281346 m/s. Allow absolute errors below 0.000001 m/s and 0.0000004 m for storage and exponential rounding.
* Direct application checks editing locks, dynamic sensors, world axes, unequal masses, disabled objects, static and kinematic bodies, absent bodies and preservation of angular velocity. Sparse IDs survive reordering and renaming. The input name remains case sensitive.

## Numerical limits and failure behavior

Six permutations of three simultaneous presses test cancellation near the component cap of ±1,000,000 m/s. A small term of 1/4096 m/s must survive two opposing terms of 10,000 m/s. Exact cancellation must preserve negative zero. At a 0.1 s tick, acceleration of 3 m/s² opposed by the stored float value of 0.3 m/s leaves a tiny residual. The expected stored result is the nearest float to −1/83,886,080 m/s. Early conversion to single precision changes this result.

The test accepts 32 records per body and 65,536 records across 2,048 bodies. It adds a 33rd distinct record on one body and, separately, a 65,537th record on another body. Dormant records count toward both limits. Other probes cover invalid IDs, missing references, duplicate triggers, unknown kinds, invalid dimensions or durations, nonfinite values and the nearest float beyond each signed vector bound. Even the unused Z component in a planar response must validate.

Three failed ticks start from a known sensor overlap. A callback creates a zero field radius, a nonfinite position on a second eligible field target, or an unknown action on the static sensor. In each case the first body must remain stationary. The previous completed time, sensor pair and contribution totals must survive. After repair the next tick must report Stay and apply a single held acceleration plus one field update. The callback's own edit to the body name remains visible. This checks validation before velocity writes. It makes no guarantee of undoing arbitrary callback edits or replaying input edges after an exception.

## Measurement and scope

The test executable counts ordinary C++ scalar and array allocations on its calling thread. Eight warmup ticks precede 256 measured ticks with 128 actions, one 64-byte held name and one unconstrained body. A second interval covers 256 idle and 256 active direct calls. Each interval requires zero counted allocations and the expected velocity change. Setup, exception paths, aligned allocations, direct C allocation and other threads are outside this measurement.

To repeat the independent run, use `ctest --test-dir build -C Release -R "^qa-responses$" --no-tests=error -V`. The input map receives tokens directly. Keyboard hardware, controller drivers, editor wiring, file round trips, frame latency and packaging require separate checks.
