# Independent shutter timing checks

Kepler, Lead Physics QA, Meridian 0.7 development, 30 December 2026.

**All 4,034 independent CPU checks passed.** The first Windows x64 Release run completed at 04:29 UTC with all 59 CTest entries passing. The [CPU suite](../tests/qa-shutter.cpp) measured a maximum error of one double spacing across 54,239 midpoint comparisons. All 16,384 lookup triples matched. Including verification, the loop took 12.5591 ms initially and 13.1554 ms in the [04:42 UTC rerun](evidence/0.7.0/checks.txt). Both recorded zero ordinary C++ allocations. Separate rational calculations confirmed the nine hand-derived schedules, all twelve motion averages and the rounding counts at an exclusive cut.

The [implementation suite](../tests/shutter.cpp) passed 366 checks. These include the center sample of an odd count at a sprite transition. At 25 fps a midpoint calculated from rounded endpoints can fall one double before 1/25 s. The [planner](../engine/shutter.cpp) uses signed offsets from the nominal instant for full exposures. Clipped windows use the retained interval instead.

| Reviewed artifact | SHA-256 |
| --- | --- |
| Independent test source | `a573009e198d2544ec3c6510168cc5d6a47d461588740c67fd400cf161820a54` |
| Shutter implementation | `7e81bb100e98cadb8308c543c013032cbdb0d2197b778d2e027acf400057d1bf` |
| Independent executable built at 04:15:43 UTC | `72b226d32988ab15271b3226c5aa74aee6bc9152856ada9dd8701280ec206368` |
| Central run log, all-first.log | `54dca210ecfa00aac579f38d8a99a4cf47ded59594d42ff3e5e208685a85986c` |

Repeat the independent run from the project root.

~~~powershell
ctest --test-dir build -C Release -R "^qa-shutter$" --no-tests=error -V
~~~

## Frame time and exposure

Frame $n$ at $f$ frames per second has nominal time $t=n/f$ seconds, evaluated by a single double-precision division. A centered shutter of $\theta$ degrees has half-width $\theta/(720f)$ seconds. Intersect that window with the timeline and the shot containing $t$. Divide the remaining interval into $N$ equal parts and sample each midpoint once. The incoming shot owns its cut. A single sample, zero angle or a window whose endpoints round to the same instant must preserve the nominal time bit for bit.

At 4 fps with a 360° shutter and four samples, the full width is 1/4 s. These are exact binary fractions.

| Nominal time in seconds | Retained interval in seconds | Expected sample times in seconds |
| --- | --- | --- |
| 0 | 0 to 1/8 | (1, 3, 5, 7) / 64 |
| 1/16 | 0 to 3/16 | (3, 9, 15, 21) / 128 |
| 1/2 | 3/8 to 5/8 | (13, 15, 17, 19) / 32 |
| 15/16 | 13/16 to 1 | (107, 113, 119, 125) / 128 |
| 1 | 7/8 to 1 | (57, 59, 61, 63) / 64 |

The frame grid uses 1, 23, 24, 29, 59, 120, 239 and 240 fps over one second. Its 743 nominal instants include the endpoint as an API probe. Each instant tests a single sample and a zero angle, then (sample count, angle) pairs of (3, 0.5°), (7, 180°), (31, 359.5°) and (32, 360°).

The independent reference uses integer units of $1/(1440f)$ seconds. The endpoints are $L=\max(0,1440n-2\theta)$ and $R=\min(1440f,1440n+2\theta)$. With $j=2i+1$, sample $i$ is

$$
\frac{(2N-j)L+jR}{2N\cdot1440 f}.
$$

Only the final division rounds. Across 2,972 schedules and 54,239 midpoints, the test allows three upward double spacings at each reference time for the implementation's intermediate rounding. It also requires strictly increasing times on this grid. The binary fixtures require exact equality.

## Motion average

The [scene samplers](../engine/scene.cpp) ease between keys at 0 and 1 s. The camera target moves 1 m along X and an object moves 16 m. Their normalized position is $p(t)=3t^2-2t^3$. The first half-second has mean $2\int_0^{1/2}p(t)\,dt=3/16$. The equal-weight midpoint average for that half is

$$
\bar p_N=\frac{3}{16}-\frac{1}{32N^2}.
$$

The second half gives $1-\bar p_N$ by symmetry. Doubling the sample count quarters the absolute error. For $N=1,2,4,8,16,32$, every sampled coordinate is exactly representable in single precision. The suite compares camera and object means with the analytical values for both halves. This measures integration of position. Rendered pixel values also depend on visibility, shading and color processing.

## Cuts and floating-point boundaries

The main fixture has five shots in one second. Each row gives the known pose over a left-closed, right-open interval.

| Interval in seconds | Camera X in metres | Object X in metres | Incoming event |
| --- | --- | --- | --- |
| 0 to 3/8 | 1 | −3 | Initial hold |
| 3/8 to 1/2 | 2 | −3 | Camera cut within Top-down |
| 1/2 to 5/8 | 2 | −5 | Object cut alone |
| 5/8 to 3/4 | 3 | −5 | Stored view changes to Isometric |
| 3/4 to 1 | 4 | −7 | Camera and object cuts together |

At exactly 1 s an object cut moves X to −9 m. The remaining interval has zero width, so only the endpoint may be sampled. Other probes use each shot's opening, the next double, its midpoint and the double preceding the next cut. All three scene dimensions run with original views and with a whole-shot Free override. This checks that stored view changes still separate shots when both views are dormant or the override makes them identical.

First-key flags, smooth keys and a disabled object's cut must leave the schedule intact. Enabling the object changes the next plan. A plan built earlier must retain its own cut times after the source scene changes. Extra cases clip only one side of a window at each of two cuts.

Two precision cases target different failure modes.

* Three neighboring float times starting at 0.1f alternate camera and object boundaries. All 32 midpoints in each tiny interval must belong to the correct poses. The double value 0.1 is still in the earlier shot.
* Let $\delta=2^{-54}$ s. At $t=0.5-\delta$ with half-width $\delta$, 32 real midpoints round to three distinct doubles. Eight round to $0.5-2\delta$, sixteen to $t$ and eight to the exclusive cut at 0.5. The test requires the final eight to stay at $t$, preserving 32 equal weights without admitting the incoming pose.

## Stress and rejection checks

One camera and three object tracks interleave cuts every 1/256 s from 2,048 through 2,112 s. A fourth object repeats every seventh cut. After destroying the source scene, the suite visits all 16,384 intervals in a permutation with stride 7,919. Each interval gets three queries covering its opening, its last representable instant and its opening again. This compares 1,572,864 sample times across 49,152 calls.

The timed loop includes verification and excludes construction. It reports elapsed time without a machine-specific threshold. The allocation counter covers ordinary C++ scalar and array allocations on the test thread during lookup. It excludes aligned allocation, direct C allocation, driver memory and other threads.

Bad rates, sample counts, angles, durations, nominal times, camera key times and enabled object key times must throw `std::invalid_argument`. The test retries a valid request after rejection. A default plan accepts only zero.

## Audio and export scope

Source review of [MovieWriter::add](../engine/media.cpp) found one video timestamp per submitted output frame. For frame $n$, the mixer receives the half-open range from $\lfloor48000n/f\rfloor$ to $\lfloor48000(n+1)/f\rfloor$ in stereo PCM frames when audio tracks exist. At 24 fps that is 2,000 PCM frames per video frame for every shutter setting. The writer uses its own frame counter and converts each stream's boundaries to 100 ns units.

The CPU suite never calls the movie writer. Source review found one writer call per completed movie frame in both the [CLI](../tools/cli.cpp) and the [editor](../editor/studio.cpp). Separate tests in the same run exercised these paths.

* The [CLI suite](qa-shutter-cli.md) passed 528 checks across 60 launches. Three exports retained six video samples each, matching H.264 and AAC timing tables and matching AAC packet sizes.
* The [editor suite](qa-shutter-editor.md) passed 211 checks. Exports at one and four samples per frame agreed on all eight H.264 and thirteen AAC timestamps.
* The [rendering suite](qa-exposure.md) passed 251 independent checks over 42 valid exposures, including camera motion, object cuts and the rendered silhouette of a moving object.

The packet checks establish timing for these fixtures. They do not compare decoded audio waveforms or measure physical output latency.
