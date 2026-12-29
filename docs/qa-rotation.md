# Physics acceptance and rotating contacts

**QA owner** Kepler, Lead, Physics QA. Newton owns the solver implementation. I own the independent acceptance checks, reproduction instructions, evidence and scope of this signoff.

**Accepted for the tested Windows x64 Release build on 29 December 2026.** All six native runs passed. The application correctly classified 67 contacts and 54 negative cases across 121 CLI scenes. Six additional search-budget controls behaved as documented. I repeated all 127 scenes and obtained identical contact arrays, last-tick diagnostics and target states.

The application under test was `Meridian.exe` built at 06:56:26 UTC, SHA-256 `9f5d021611a3629471e81c9f656b82fc6e56b045d8a8144c3eaf8e304b3618ff`. I copied the launcher and host together, compared both file hashes with the build outputs and verified their identities across the replay. Later builds require their own verification.

## Acceptance checklist

| Check | Evidence | Result |
| --- | --- | --- |
| Numerical integration, rigid contacts, support loads, rays, budgets and geometry controls | [Engine physics tests](../tests/physics.cpp) | 580 passed |
| Fixed ticks, input and contact lifecycle | [Runtime tests](../tests/runtime.cpp) | 135 passed |
| Analytic mechanics, seams, shallow rays, friction and post-impact rotation | [Independent mechanics checks](../tests/qa-dynamics.cpp) | 144 standard and 153 with accuracy passed |
| Collision layers, overlaps, nonblocking sensors and path-dependent events | [Independent sensor checks](../tests/qa-sensors.cpp) | 928 passed |
| Angular contact geometry, impulses, timing, close misses, re-entry and trigger isolation | [Independent rotation checks](../tests/qa-rotation.cpp) | 767 passed |
| CLI crossings, false positives and re-entry | [22 fixed scenes](evidence/physics/rotation.json) and [3 re-entry scenes](evidence/physics/rotation-reentry.json) | 25 passed |
| Independent angular interval test | [96 seeded sweeps](evidence/physics/rotation-stress.json) | 48 contacts and 48 misses correctly classified |
| Diagnostic behavior when searches exhaust their budget | [Six extreme-spin controls](evidence/physics/rotation-limits.json) | Four classified misses and two expected spatial search limits |

The six native runs exited with code zero. They exercised **2,563 checks** when the 144 repeated mechanics checks are counted once. The assertion count includes multiple measurements of individual experiments. The [native run manifest](evidence/physics/acceptance.json) records UTC time, binary and source SHA-256 values, arguments, output and return codes. The test executables postdated their physics inputs. I compared the source and binary hashes before and after these runs. This rerun includes the interval-ordering change identified in the [earlier review](qa-dynamics.md).

## Why two poses can miss the strike

The reference bar is 4 m long and 20 mm thick, centered on the origin. During one 120 Hz tick it rotates from −30° to +30°. A stationary sphere of radius 0.05 m lies at x = 1.5 m. Both endpoint poses are clear. At bar angle θ, the perpendicular distance to its centerline is 1.5 |sin θ| m. The sphere overlaps the bar when this distance is at most 0.06 m. Its projection lies on the long face throughout this interval.

The first contact occurs at −asin(0.06 / 1.5) = −2.29244°, or **3.84827 ms** after the tick starts. A sensor overlaps the target for about 0.637 ms. An elastic solid instead transfers an impulse. For mass m = 2 kg and prescribed angular speed ω = 40π rad/s, the expected normal impulse is 2 m ω × 1.5 cos θ = **753.37881 N s**. The calculation assumes zero friction, zero damping, zero gravity and a target with locked spin.

The tests also strike the leading vertex of an offset box, tilt the rotation plane 30° about X, reverse the spin, exchange IDs, reverse storage order and translate both bodies. An additional mixed-motion check brackets a strictly decreasing signed gap and bisects it 64 times. The API exposes contact geometry and end-of-tick state. I check the implied impact time through those observables. I do not read an internal solver time.

For a near-tip hit, the corner follows a circle of radius √(2² + 0.01²) m. The cosine rule gives the contact point with a sphere whose center is 0.2 mm inside the maximum reach. A matching control sits 0.2 mm outside. A separate spatial pair probes 0.2 mm either side of the upper edge. The suite requires classification without an angular search limit. Long, thin solid cases deliberately force a single motion increment, so these may report the separate subdivision limit.

In the measured native run the peak normal-vector error was 3.71×10⁻⁷ and the peak point error was 1.03×10⁻⁷ m across the geometry checks. The peak impulse error for primary face strikes was 2.54×10⁻⁵ N s. The geometry limits are 8 µm on the point, 2 µm on depth and 10⁻⁵ on the normal, relaxed to 10⁻⁴ for tip and edge cases. Solid impulse tolerance is 0.003 N s. Sensor impulse must be zero.

## A later impact after initial tangency

A different bar has full dimensions (4, 1, 1) m and turns at 18 rad/s. The sphere has radius 0.0625 m, center (0.75, 0.5625) m and velocity (240, 32) m/s. At t = 0 the sphere touches the upper face and its separating speed is 18.5 m/s. The signed gap is

\[
g(t) = (0.5625 + 32t)\cos(18t) - (0.75 + 240t)\sin(18t) - 0.5625.
\]

The gap exceeds 19 mm at 2 ms and closes again at 4.18021 ms, with the projection still 1.80063 m from the pivot. The second encounter transfers **74.17324 N s**. A body that simply follows its initial velocity ends beyond the tip and hides that missed impulse. The test checks final velocity, position and accumulated impulse with the normal subdivision budget. It runs in all three dimension modes.

The [original crossing archive](evidence/physics/rotation-baseline.json) contains the input scenes and CLI outputs from the pre-change host. It missed all 13 required intermediate contacts, detected all three initial overlaps and passed all six negative controls. A [second baseline host](evidence/physics/rotation-reentry-baseline.json) reported zero impulse in all three re-entry cases without a subdivision limit. The two archives identify their respective host and launcher hashes. The accepted host detected the 13 crossings and reported 74.17324 N s for each later impact.

An important interpretation detail follows from this case. Contacts are merged by entity pair over the tick. The representative point and normal may come from the initial touching pose, while the accumulated scalar impulse comes from a later encounter. Multiplying that scalar by the reported normal does not generally recover the net vector impulse.

## Independent angular intervals and search limits

I used seed 271828 to generate 96 isolated bar and sphere scenes. The inputs cover positive and negative turns, thin features, sweeps of 210° to 900°, misses just beyond the angular endpoint, and radial misses. The archive includes every scene, so replay does not depend on the random generator.

For a stationary sphere at polar coordinates (ρ, φ), bar half-width h, sphere radius r and half-length L, the interior cases satisfy h + r < ρ ≤ L. The long faces give the exact angular intervals

\[
  [\phi+k\pi-\alpha,\;\phi+k\pi+\alpha],\quad
  \alpha=\arcsin((h+r)/\rho),\quad k\in\mathbb Z.
\]

An intersection with the unwrapped sweep interval is a contact. For the radial controls ρ > √(L² + h²) + r, so even the leading corner cannot reach the target. I rounded inputs to the engine's float representation before applying these comparisons. The 121 primary CLI runs had zero missed contacts, false positives, unintended sensor loads or angular search limits. The three single-increment solid-bar cases raised the expected subdivision flag, independently of the angular search.

I also repeated a limit test from the engine suite with both solid and sensor bars in every dimension. At 100 turns in one second and 1 mm/s transverse drift, the planar bounds excluded the pair outright. The thicker spatial bound required a search and reached its limit in both 3D runs. Neither case manufactured a contact. The sensor preserved all 1 mm of travel. The solid conservatively advanced only 0.035825 mm, so a host that requires complete motion must respond to the diagnostic.

## Reproduction

From the project root after a Release build, run these executables directly. The final command repeats the independent angular checks without a window.

```powershell
& .\build\out\Release\test-physics.exe
& .\build\out\Release\test-runtime.exe
& .\build\out\Release\test-qa-dynamics.exe
& .\build\out\Release\test-qa-dynamics.exe --accuracy
& .\build\out\Release\test-qa-sensors.exe
& .\build\out\Release\test-qa-rotation.exe
```

The CLI cases use a single step. Each row under `cases` supplies a complete `scene` object that can be saved as UTF-8 JSON and passed to `meridian-cli.exe step INPUT 1 --out OUTPUT` with a fresh output path. Compare the returned `contacts` and `lastTick` with `contacts` and `stats` in the archive, then read entity 20 in the output file and compare it with `end`. The same inputs were used to verify that the single-tick angular search totals match the last-tick counters.

## Scope

These checks cover selected projected and spatial rigid-body cases. They cannot certify arbitrary precession, dense simultaneous contacts, very small features at large coordinates or unlimited spin. A bounded angular search may report an unresolved interval. Such an interval must be recorded separately from a verified miss. The performance of a particular GPU, interactive editor gestures, rendering and release packaging are outside the physics signoff.
