# Independent sensor and collision filter checks

Kepler, 29 December 2026. **All 928 checks passed** in the integrated x64 Release executable built at 06:32:16 UTC. The [public API test](../tests/qa-sensors.cpp) exited with code zero. Expected contacts come from an explicit table, analytic motion or a paired simulation without sensors. To repeat the run after rebuilding, execute `build\out\Release\test-qa-sensors.exe` from the repository root.

The [CLI measurements](evidence/physics/sensors.json) include the three 3D sphere inputs, binary SHA-256 values, single-tick contacts, final positions and velocities, and higher-rate samples. Only the masked wall allowed the sphere to reach the sensor at +2 m.

## Motion and observation

The strongest path check sends a 0.5 m diameter sphere or a 0.5 m wide box from x = −4 m at 1,200 m/s. At 120 Hz it travels 10 m if unimpeded. A 0.2 m wide wall at x = 0 places the body center at x = −0.35 m on impact. A sensor shares the wall geometry. Other sensors lie in front of the wall, behind it, and beyond the starting point in the reverse direction. An additional sensor refuses the moving body's category.

| Wall behavior | Final X (m) | Final velocity (m/s) | Observed sensor centers X (m) | Solid impulse (N s) |
| --- | ---: | ---: | --- | ---: |
| Stops the body | −0.35 | 0 | −2, 0 | 1,200 |
| Reflects elastically | −6.70 | −1,200 | −5, −2, 0 | 2,400 |
| Mask excludes the body | 6.00 | 1,200 | −2, 0, 2 | 0 |

For each measured sphere case, `meridian-cli step INPUT 1 --out OUTPUT` at 120 Hz supplied the contact IDs and impulses. The input scene maps IDs to sensor positions. To sample the trajectory, I changed only the tick rate to 960 Hz and ran `step INPUT K` with K from 0 through 8, always from the original start. The 960 Hz replays matched the corresponding 120 Hz final positions and velocities exactly in the CLI output. The wall arrival at 3.04 ms follows from the measured stopping position and incoming speed.

Reflection crossed the front sensor twice in one tick. The runtime produced one pair entry and one exit on the following tick. The overlap query used the final transform, while the contact query retained transient crossings. A separate kinematic sensor moved through 80 static targets, half sensors and half solids, in one tick. All 80 pairs were observable without spending the 64-impact budget.

Two 1 m diameter spherical sensors also cross at a relative speed of 1,920 m/s in a scene with no solids. A 0.6 m transverse offset gives a first-contact unit normal of (0.8, 0.6, 0). A 1.0002 m offset should miss.

The comparison scene adds a sensor at the supporting floor, a rapidly spinning 20 km sensor and a distant fast 2 mm sensor. With and without those sensors, each solid's position, rotation, velocity and angular velocity must compare exactly for 36 ticks. The first floor reaction must equal the 4 kg stack weight times the tick interval, or 0.327 N s. Every sensor impulse must be zero. A separate spinning dynamic sensor falls through a rough, elastic surface. Its expected displacement uses the exact sum of the semi-implicit gravity increments.

## Filtering and lifecycle

* Test all three dimension modes with discrete and continuous integration. Include asymmetric permissions, zero masks, multiple category bits, bit 30, legacy defaults, invalid fields and in-memory serialization.
* Distinguish static-static geometry queries from automatic contacts. A rotated strip with overlapping bounds but separated faces checks narrow-phase rejection. Verify ignored IDs, inactive bodies, query categories, sensor-only and solid-only selections, and equal-distance ray ordering.
* Keep the pair stationary across ten ticks in one update. Reverse storage order, reject and restore a mask, switch between solid and sensor behavior, disable, re-enable and remove a participant. Check event tick, pair, phase, old sensor state and old penetration on exit.

These tests cover linear sweeps with selected box and sphere geometry. The CLI additionally read the three scene fixtures and wrote their final states. This review did not establish continuous detection under arbitrary angular motion, exhaustive file compatibility, editor behavior, or performance at scale.
