# Independent scene playback checks

Kepler, Lead Physics QA. Native scene player 0.4 development candidate, 30 December 2026. The 0.3.0 release is outside this review.

**CPU playback accepted for the tested Windows x64 Release binaries.** The second central run passed all 1,539 [independent assertions](../tests/qa-playback.cpp) and 209 [implementation assertions](../tests/playback.cpp). The separate host transport test failed its 24 Hz audio recovery check in that run. Audio recovery and the overall application remain outside this signoff.

## Integrated verification

I reviewed the central CTest output and checked the executable fingerprints against Astra's recorded SHA-256 values. The 02:58 UTC run includes the mixed simulation-rate correction and media-clock checks. Newton confirmed that the later header edit changed only two comments. This evidence applies to the binaries identified here.

| Artifact | SHA-256 |
| --- | --- |
| Independent QA executable | `9dee9ef7e628787ea96a88cf7c2f337da423cba27d1936bc4651b800c3d3a7a5` |
| Implementation test executable | `2368649d3e5c18ec177064352651efc9d9001af11227bb0179f601b5033d27f2` |
| Independent test source | `6ce6ba63425488a93899156dd78851efe169f3e2fb5a3d97e70a1aed3f377338` |

Both corrected schedules landed at 0.20833333333333334 s and displayed cell 5. The 24 to 48 Hz case took nine ticks. The 24 to 120 Hz case took 21. All 163 manually sampled instants agreed with the rational reference across playback, runtime, physics and the standalone solver. The one-second simulation-period case advanced media to 0.75 s while the pose remained at zero. A paused manual step advanced these clocks to 1.75 and 1 s respectively.

The capture, stall, allocation and focus traces below repeated in the second run. The maximum measured horizontal error over the 25 capture timestamps was 0.70643 µm. No additional per-call allocation was observed on the tested paths. The first-run assertions recur in the expanded suite and are counted once.

## First central run

At 02:52 UTC, the Windows x64 Release run passed the 1,197 independent assertions and 68 implementation checks. The independent executable had SHA-256 `41fd06aedf486a3ee37411f98a673c8e5a6baa474b12e05eb02bf52d15383eb7` and test source prefix `535889058555`. The implementation test executable had prefix `5a9fbdb2a872`. These are the results from Astra's central CTest output, reviewed independently. This run predates the additional simulation-rate and media-clock assertions.

| First-run measurement | Observed |
| --- | --- |
| Three simulation schedules | Same callback trace and X = 6.875 m after 1.25 s |
| Sequence boundary and centisecond trials | Five boundary neighborhoods, 100 advances, zero runtime callbacks |
| 750 ms wall time | Three ticks with one stall and six without, same sequence pose |
| Switch from 1 Hz to 64 Hz to 32 Hz | Three ticks completed, 0.71875 s discarded |
| 25 sampled timestamps in three request orders | Exact repeat of the measured channels, largest horizontal reference error 7.06425 × 10⁻⁷ m |
| Ordinary allocation counter | Zero in each group of 240 warmed calls to simulation, sequence and seek |
| Held, pressed and released action bits | `0 6 0 0 3 0 0` |

## Two clocks from one scene

The fixture defines one dynamic body, one static sensor, a steady acceleration, a camera track and an entity track. Its one-second sequence and its unbounded simulation share an immutable authored scene. The stored playback clock deliberately starts at 42 s. Both modes must begin at zero, and the original document and transient clock must survive every trial unchanged.

**Simulation.** The 8 Hz fixture starts at rest with a horizontal field of 8 m/s² and gravity of −4 m/s² on Y. A tick changes velocity by $(1,-1/2)$ m/s before advancing position. After $n$ completed ticks the independent reference is

$$
\mathbf v_n=(n,-n/2,0)\;\mathrm{m/s},\qquad
\mathbf x_n=\left(n(n+1)/16,-n(n+1)/32,7\right)\;\mathrm{m}.
$$

All reference coordinates here are exactly representable in binary. The test requires equality of the measured coordinates, stored velocity and clocks. At 1.25 s the expected position is (6.875, −3.4375, 7) m. The authored tracks must never overwrite that trajectory. The sensor is disabled only for tick index 2.

| Tick index | Sensor event | Meaning |
| --- | --- | --- |
| 0 | Enter | First observed overlap |
| 1 | Stay | Continued overlap |
| 2 | Exit | Sensor disabled before the solver |
| 3 | Enter | Sensor restored |
| 4 through 9 | Stay | Continued overlap |

Each event must fall between the matching before-step and after-step callbacks. The same sequence must recur across five 250 ms frames, five repetitions of 31.25 + 156.25 + 62.5 ms, and ten manual steps while paused. Each restart must clear inputs, contact history, field totals and elapsed time while retaining the host's callbacks.

**Sequence.** The player samples absolute time. The camera and entity start at their first keys. The dynamic body must keep its authored velocity, and no runtime callback, field application or contact may occur. The CPU sprite sampler receives the scene clock as a double. Its four cells last 5, 24, 21 and 50 ticks at 100 Hz, respectively.

| Time in seconds | Immediately before | At the boundary |
| --- | --- | --- |
| 0.05 | Cell 0 | Cell 1 |
| 0.25 | Camera X = 1 m | Camera X = 11 m |
| 0.29 | Cell 1 | Cell 2 |
| 0.50 | Cell 2 and entity X = 24 m | Cell 3 and entity X = −4 m |
| 1.00 | Cell 3 and camera X = 19 m | Cell 0 and camera X = 27 m, sequence ended |

The sprite loops independently of the sequence. The test seeks to each boundary and both adjacent binary64 values, then advances across it from its immediate predecessor. At the end, the successor clamps to the sequence duration. Converting the clock to binary32 before choosing a key interval can incorrectly apply a cut early. No tolerance is used to shift a boundary.

The suite also checks the clock after 5, 25, 29, 50 and 100 increments of 10 ms. Interpolated position, size, unwrapped angle, camera position, target, lens and span have separate expectations. At 0.625 s the final transform interval is one quarter complete. Cubic easing gives weight 5/32 and therefore X = −1.5 m, Z rotation = −607.5° and X size = 2.3125 m.

### Frame schedules

A second, eight-cell strip runs at 24 fps with a 120 Hz simulation. At each frame boundary $k=1$ through $24$, both modes must report the nearest binary64 value of $k/24$ seconds and display cell $k$ modulo 8. The simulation must have completed exactly $5k$ ticks. Repeat with frames presented at 24, 48 and 120 Hz. The reference uses integer frame indices and a single division.

The binary64 representation of 1/24 is slightly low. Even summing that value exactly five times and rounding once gives 0.20833333333333331 s, the immediate predecessor of 5/24 rounded to 0.20833333333333334 s. The same discrepancy occurs after seven intervals. A uniform cadence must reach its intended frame. A single supplied delta one double before that frame must still show the previous cell. The suite checks both requirements, a restart and a seek back to zero.

Switching cadence exposes a second rounding problem. One frame at 24 Hz followed by eight at 48 Hz or twenty at 120 Hz reaches the same 5/24 s boundary. Adding the rounded segment times gives the predecessor again. For each switch, verify both clocks and the visible cell at every subsequent 24 fps boundary through one second. These counterexamples follow from binary arithmetic. They are separate from the native execution results.

### Changing the simulation rate

The first run changed how often the host supplied elapsed time while the simulation ran at a fixed 120 Hz. An additional trial changes the physics period itself. Begin at 24 Hz and request 48 or 120 Hz in the first before-step callback. That first tick keeps its original duration. Compare the playback, runtime, physics and directly stepped solver clocks against the single integer quotient $(f/24+j)/f$ after $j$ ticks at the new rate $f$. Check the visible sprite cell independently.

The original tick clock rounded each rate segment before addition. For a 24 to 48 Hz switch, that arithmetic gives 0.20833333333333331 s after nine ticks. The intended time is 5/24 s, or 0.20833333333333334 in binary64. A 24 fps sprite still displays cell 4 at the earlier value. This was identified by source inspection and independent arithmetic after the first central run. The new regression requires cell 5 on the ninth tick, or the twenty-first tick with a 120 Hz second segment. Repeat through one second with manual steps, then verify that one catch-up call reaches the same frame.

An independent arithmetic check compared the single-quotient reference with the rounded sum of two binary64 segments. Of 47 times for the 48 Hz second segment, 12 differed. Of 116 times for 120 Hz, 36 differed. Most discrepancies leave the visible cell unchanged. At frames 5, 14, 17, 20 and 23, both schedules gave a time one representable instant before the intended frame. Retaining division and addition residuals matched all 163 reference times in the arithmetic model. These are modeled discrepancies in the old clock, separate from measurements on the compiled test executables.

### Media clock

The simulation pose clock counts only completed physics ticks. The media clock additionally includes accepted fractional time. With a 1 Hz simulation, three advances of 250 ms should give a media time of 750 ms while both pose and simulation clocks remain at zero. Pause must preserve this difference. A manual tick moves media time to 1.75 s and simulation time to 1 s. Restart clears both.

A one-second stall at 1 Hz must drop 750 ms even though no simulation tick completes. The media clock must report the remaining 250 ms. A later change to a faster tick rate can discard earlier pending time and move the media clock backward. In sequence mode, media time must equal the sampled pose time exactly. These tests inspect the time supplied to a host without opening an audio device.

### Deterministic capture

Sample absolute times $k/24$ s for integer $k$ from 0 through 24. The last timestamp is an endpoint probe. The test makes no assumption that an encoder should include an extra output frame. Evaluate all 25 times in ascending order while paused, descending order during playback, then in the order $(7i)\bmod 25$ while paused. Each seek follows an unrelated request to advance 125 ms. The repeated samples must have exactly matching clocks, transform components, camera components, clip cells and end state. No simulation tick may run.

The independent reference computes a cubic Bézier ordinate with duplicated endpoints at local frame $n$ in a $d$-frame interval as $n^2(3d-2n)/d^3$. Use six frames for the first entity interval, twelve for the last, and a hold between the two. At frame 12 the position changes from 24 m to −4 m. The camera has a separate six-frame interpolation between two cuts. The position and camera component tolerances are 0.000008 m. Width must agree within 0.000002 m, Z rotation within 0.0002° and field of view within 0.00002°. The nonuniform 100 Hz sprite timeline must give the exact requested cell. The endpoint wraps that clip to cell zero.

The late-cut fixture has two transitions at adjacent representable binary32 times, 2,048 s and 2,048 + 1/4,096 s. A seek to 2,048 + 3/16,384 s belongs to the intervening pose. Converting the timestamp to binary32 would select the second cut 61.03515625 µs early. The test checks both channels across six absolute seeks, including each immediate binary64 predecessor.

### Stalls and bounded work

Start both clocks with 62.5 ms. Deliver 625 ms at once and then two 31.25 ms intervals. Repeat with the stall split into 250, 250 and 125 ms. Sequence must reach the same 750 ms pose in each trial. At 8 Hz, the ordinary simulation path must complete three ticks in the first trial and six in the second. A dropped interval cannot leak back into a later frame.

The interactive `advanceRealtime` path also enforces a per-call tick budget. The suite separates wall time dropped at admission from complete simulation ticks discarded after the budget runs out.

| Starting state | Elapsed time and budget | Expected completed work | Expected discarded time |
| --- | --- | --- | --- |
| 8 Hz with 1/16 s pending | 0.75 s, one tick | One tick and 1/16 s retained | 0.625 s |
| 1,000 Hz from zero | 0.875 s, default budget | Eight callbacks and eight ticks | 0.867 s, within 2 × 10⁻¹⁴ s |
| 1 Hz with 115/128 s pending | 0.875 s, three ticks | One tick at 1 Hz, two at 64 Hz, then 3/128 s retained at 32 Hz | 23/32 s |

In the rate-changing case, the first and last callbacks request 64 Hz and 32 Hz respectively. Use 1/128 s as the unit. Admission adds 32 units and rejects 80. The three ticks consume 128, 2 and 2 units from the 147 available. The new four-unit period splits the remaining 15 into 12 discarded units and 3 retained units. A subsequent ordinary advance by one unit must complete the next tick. This distinguishes correct accounting from discarding at the preceding rate.

An ordinary advance at 1,000 Hz must allow 250 ticks for the same stall. A sequence consumes the full delta up to its duration and reports no simulated ticks or dropped simulation time.

### Steady-state allocations

Run 44 repetitions of six frame intervals at 24, 30, 48, 60, 120 and 144 Hz. The total time is 253/45 s, requiring 674 completed simulation ticks at 120 Hz. Exclude the first four repetitions from allocation counts to allow initial scratch buffers and contact history to grow. Require zero calls to ordinary C++ `new` or `new[]` during each group of 240 subsequent simulation advances, 240 sequence advances and 240 absolute seeks.

The counter covers the calling thread. Direct C allocation, over-aligned storage, other threads, initialization and changing scene complexity are outside its scope. A stable two-body fixture measures recurring work, without guaranteeing allocation-free behavior for arbitrary scenes.

## Host behavior and recovery

* A focus pause clears held actions, pending presses and releases. Repeating the pause discards a newly queued tap. The first resumed tick may consume a new press. A press and release before one catch-up frame both appear on its first tick only. The expected trace is `0 6 0 0 3 0 0`, with weights 4 for held, 2 for pressed and 1 for released.
* A paused manual step preserves any fractional tick already accrued. Restart discards it. Simulation accepts at most 250 ms per advance. Sequence consumes the entire finite delta up to its duration. Nonpositive or nonfinite deltas leave both players usable. Finite seeks clamp to the authored interval and preserve pause. Nonfinite seeks must throw without changing the pose.
* Throw separately from before-step, contact and after-step callbacks during manual stepping, ordinary advancement and bounded real-time advancement. A before-step failure leaves no completed tick. The latter two failures retain one completed tick and its contact. Verify that input no longer exposes the old tick snapshot, forbidden recursive edits throw, restart restores callback dispatch, and callbacks cleared while idle stay detached.

## Reproduction and limits

After building the development candidate, run the native test from the workspace root.

```powershell
ctest --test-dir build -C Release -R "^(qa-)?playback$" --output-on-failure
```

The suite uses an in-memory calibration scene and a sprite clip reference. It does not open an image file. It checks host calls to the pause API, without sending operating system focus events. It cannot certify a native window, rendering, input-device mapping, decoded media, audio synchronization or a packaged executable.
