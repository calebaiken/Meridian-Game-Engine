# Independent input replay checks

Kepler, Lead Physics QA, Meridian 0.5 development, 30 December 2026.

**Native CPU replay checks passed for the 0.5 development build.** The 03:34 UTC Windows x64 Release CTest run reported 2,746 [independent checks](../tests/qa-input-trace.cpp) with zero failures, plus 74 [implementation checks](../tests/input-trace.cpp). The independent run took 0.29 s. All eight replay rows matched, ending at (7, 3.125) m. The result included 1,022 same-tick histories, 16,384 successful shuffled lookups with both neighboring misses and zero ordinary allocations in 1,024 warmed changes.

A separate calculation decoded the 20 input records and reproduced all eight reference rows below. An independent transition loop matched the expected masks for every short input history. The separate 03:41 UTC host run failed a tap position check. The subsequent 47-test Release run repeated the CPU result and passed 260 host replay checks across 50 launches using the documented [position tolerance](qa-responses.md). The player and CLI frames matched for tap and hold.

| Reviewed artifact | SHA-256 |
| --- | --- |
| Independent source | `d2cd315abf0c96f5b9346219b70134e0031846607c9b1875ff172461a54debf0` |
| Release test executable | `f624d0a35f5e2f5788debf7dfecb21df93e6dc0ce9408e3104c896421746f2f8` |

## What a tick lookup does

`trace.apply(input, index)` dispatches exactly the named changes stored at that index, in their original order. The caller owns the current held state. A release sent to a fresh input has no effect. The same release sent to an input that is already down raises a release edge. Skipping to a late index does not synthesize earlier presses. An index with no events leaves all existing holds and pending edges alone, even beyond the end of the recording.

To reproduce the full simulation from zero, restore the original scene, reset the runtime and dispatch recorded changes before their corresponding ticks. A simulation player can restore its own working scene with `restart()`. Absolute lookup of input alone cannot recover a prior position, velocity or contact history.

## Eight-tick reference

The fixture has zero gravity and damping. An initially stationary 4 m wide body moves at 8 ticks per second. Holding Drive contributes 1 m/s per tick on X. Press and release contribute +3 and −2 m/s. The second action, Élan, contributes 1 m/s per held tick on Y, with +4 and −4 m/s on its edges. Each tick drifts by one eighth of the updated velocity. A static sensor centered at X = 4.5 m is 0.5 m wide, so overlap begins at X = 2.25 m and ends at X = 6.75 m. Both objects span the measured Y and Z separation throughout.

The input columns use 1 for held, 2 for pressed and 4 for released. Both edges can occur in one tick. All stored coordinates in this table are exactly representable in binary. The test requires equality at every step.

| Tick | Drive | Élan | XY velocity in m/s | XY position in m | Sensor |
| --- | --- | --- | --- | --- | --- |
| 0 | 3 | 0 | (4, 0) | (0.5, 0) | None |
| 1 | 1 | 6 | (5, 0) | (1.125, 0) | None |
| 2 | 6 | 3 | (6, 5) | (1.875, 0.625) | None |
| 3 | 0 | 1 | (6, 6) | (2.625, 1.375) | Enter |
| 4 | 7 | 4 | (8, 2) | (3.625, 1.625) | Stay |
| 5 | 1 | 0 | (9, 2) | (4.75, 1.875) | Stay |
| 6 | 4 | 3 | (7, 7) | (5.625, 2.75) | Stay |
| 7 | 3 | 4 | (11, 3) | (7, 3.125) | Exit |

The manual injection sequence omits redundant writes. The JSON includes repeated downs, repeated ups, an initial release, a tap, both directions of repeated transitions and a tick without changes. The test compares six runs.

1. An explicit manual sequence drives Runtime and a paused simulation player separately.
2. After reset and restart, both consumers share one immutable trace. The player trails the runtime by two ticks. The resulting nonmonotonic lookup order exposes accidental use of a shared cursor.
3. Both restart again. Tick zero is primed before stepping. Each before-step callback queues the next index while the current snapshot stays frozen. Runtime combines a partial tick and a catch-up frame. The player accepts a 0.5 s frame with a one-tick budget, discards 0.375 s and resumes from the next simulation tick.

All six runs must agree on tick number, clock, input flags, motion and sensor phases with zero sensor impulse. The authored player scene must remain unchanged at its initial position.

## Adversarial cases

* Enumerate all sequences of zero through eight binary writes from each possible initial hold. Compare transitions with a bitwise reference using the previous and current states. The following tick must clear both edges and retain the last hold.
* Look up events on both sides of 2³¹ and at the last legal index, 4,294,967,294. A 798,581-byte recording contains 16,384 changes spaced 262,144 ticks apart. Multiplication by 4,051 modulo 16,384 permutes every entry. For each index, first check that both neighboring ticks produce no changes, then check the expected action. The fixture visits the entire index without simulating billions of empty ticks.
* Parse a 64-byte name ending in a four-byte Unicode character, first as an escaped surrogate pair and then as literal UTF-8. Change and destroy the scene and source buffer before dispatch. Verify that the last sorted name in a 128-action scene still resolves. A separate case rejects a visually similar but differently normalized name.
* Reject orphan actions, duplicate names and IDs, reordered timestamps, missing or duplicate fields, escaped duplicate keys, malformed UTF-8, embedded NULs, invalid JSON shapes and incorrect scalar types. Signed zero, decimal and exponential tick spellings, overflowing numbers and the exclusive end index must all fail.
* Accept an empty array at zero duration. Allow exactly 1,048,576 bytes including the UTF-8 marker and exactly 16,384 repeated events at one tick. Reject one additional byte and one additional event in separate fixtures.

## Measurement and scope

The ordinary C++ allocation counter runs on the calling thread after the long action name has been registered. The 1,024 alternating dispatches must report exactly 512 held states and zero new allocations. Parsing, first registration, aligned allocations, direct C allocation and other threads are outside that measurement.

To repeat the independent run, use `ctest --test-dir build -C Release -R "^qa-input-trace$" --no-tests=error -V`. This review covers in-memory parsing and CPU simulation. File loading, device input, editor tools and packaged player behavior require separate verification.
