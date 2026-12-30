# When shared animation keys save time

**Result for Meridian 0.8.** Grouping channels by their glTF input accessor reduced the median CPU cost of a deliberately lookup-heavy pose from 13.88 to 9.86 microseconds in this test. A mesh with 60,000 vertices showed a much smaller difference between shared and distinct clocks. These are two different comparisons. Neither estimates frame rate in a production project.

## Where the time goes

The same input accessor can drive position, rotation, scale and morph weights on many nodes. The importer orders the channels by accessor once. Sampling finds the surrounding keys once per distinct input and uses each channel's own values, tangents and interpolation. The interval lives on the evaluation stack. A seek or an evaluation on another thread does not reuse a previous pose's cursor.

[Lyra's probe](../tests/rig.cpp) on 64 joints and 32 fresh poses counted 2,048 searches with distinct clocks, 32 with one clock and 96 with three interleaved clocks. The counter exists only in a separate build with `MERIDIAN_RIG_INTERVAL_PROBE` defined for the sampler and its test. The production binary has no probe.

[Vega's independent test](../tests/qa-rig-intervals.cpp) walks keys from the beginning, computes references independently and checks positions, normals, tangents, handedness and bounds. Queries include neighboring float times, reverse playback, repeated A/B/A seeks and the rounded loop endpoint. The standard test evaluated 233,772 components. The extended test compared 453,054 with a peak absolute error of 2.434 × 10⁻⁷ or less. Shared and distinct layouts had the same geometry digest in both revisions.

## Paired timing test

Only the sampler translation unit changed between [the baseline](https://github.com/calebaiken/Meridian-Game-Engine/blob/e44e93c3676c0cdf814bdd9ecd655690ee1fc95e/engine/rig.cpp) and [the candidate](../engine/rig.cpp). Both were compiled with the same MSVC Release flags and linked against the same harness and engine library. Each process measured 81 batches of 64 poses following four warm-up batches, with 128 channels, 513 keys, 32 nodes and 96 vertices. [The comparison tool](../tools/compare-rig.py) discards a warm-up pair, alternates order over 20 pairs and rejects any change in non-timing output. The p95 column gives the median of the per-process 95th percentiles. Units are microseconds per complete CPU pose.

| Input accessors | Median before | Median after | p95 before | p95 after | Lower candidate median |
| --- | ---: | ---: | ---: | ---: | ---: |
| 1 | 13.8766 | 9.8625 | 17.2211 | 12.9055 | 20/20 |
| 128 | 14.9422 | 13.6953 | 19.2218 | 16.9804 | 11/20 |

The single-clock median fell 28.93%. For the distinct inputs the direction was inconsistent. An earlier pair series with mismatched build flags showed a 3.96% increase in that control. We retained the earlier results for comparison and draw no speedup conclusion for distinct inputs. See `pairs-group`, `pairs-first` and `interval-probe` in the [raw series](evidence/0.8.0/checks.txt).

The [large mesh check](rigging.md#reproduce-the-checks) compares shared and separate accessors **within the new build**. Across both mesh sizes, 8,640,000 vertex pairs and 240 pairs of pose bounds matched exactly. The 60,000-vertex run took a little over 3 ms per pose, where most work remains outside the time search. These measurements exclude GLB import, GPU transfer and drawing.

## Repeat the comparison

Use an x64 MSVC developer PowerShell 7 session in a built 0.8 checkout with the baseline Git history available. The following commands create a separate working directory under the build tree. Each sampler object precedes the archive on the linker command line, so its definitions supply the implementation to the shared test. The uninstrumented timing check and the interval count are separate runs.

```powershell
$dir = "build/rig-comparison-$([guid]::NewGuid().ToString('N'))"
New-Item -ItemType Directory -Path $dir | Out-Null
$ref = 'e44e93c3676c0cdf814bdd9ecd655690ee1fc95e:engine/rig.cpp'
git show $ref | Set-Content "$dir/old.cpp" -Encoding utf8NoBOM
if ((git hash-object -- "$dir/old.cpp") -ne (git rev-parse $ref)) { throw 'Baseline mismatch' }
$c = @('/nologo','/std:c++20','/utf-8','/EHsc','/permissive-','/Zc:__cplusplus','/O2','/Ob2','/MT','/Gy','/Gw',
       '/DNDEBUG','/DNOMINMAX','/DUNICODE','/D_UNICODE','/DWIN32','/D_WINDOWS','/DWIN32_LEAN_AND_MEAN',
       '/D_WIN32_WINNT=0x0A00',"/I$pwd")
$l = @('/nologo','/OPT:REF','/OPT:ICF','/INCREMENTAL:NO','build/Release/meridian.lib','d3d11.lib','dxgi.lib',
       'ole32.lib','windowscodecs.lib','xinput9_1_0.lib','kernel32.lib','user32.lib','gdi32.lib','winspool.lib',
       'shell32.lib','oleaut32.lib','uuid.lib','comdlg32.lib','advapi32.lib')
cl.exe @c /c "/Fo$dir/qa.obj" tests/qa-rig-intervals.cpp
if ($LASTEXITCODE) { throw 'Harness compile failed' }
$units = @{old="$dir/old.cpp"; current='engine/rig.cpp'}
foreach ($name in 'old','current') {
    cl.exe @c /c "/Fo$dir/$name.obj" $units[$name]
    if ($LASTEXITCODE) { throw 'Sampler compile failed' }
    link.exe "/OUT:$dir/$name.exe" "$dir/qa.obj" "$dir/$name.obj" @l
    if ($LASTEXITCODE) { throw 'Comparison link failed' }
}
python -B tools/compare-rig.py "$dir/old.exe" "$dir/current.exe"
if ($LASTEXITCODE) { throw 'Comparison failed' }
cl.exe @c /DMERIDIAN_RIG_INTERVAL_PROBE /c "/Fo$dir/engine-probe.obj" engine/rig.cpp
if ($LASTEXITCODE) { throw 'Sampler probe compile failed' }
cl.exe @c /DMERIDIAN_RIG_INTERVAL_PROBE /c "/Fo$dir/test-probe.obj" tests/rig.cpp
if ($LASTEXITCODE) { throw 'Test probe compile failed' }
link.exe "/OUT:$dir/probe.exe" "$dir/test-probe.obj" "$dir/engine-probe.obj" @l
if ($LASTEXITCODE) { throw 'Probe link failed' }
& "$dir/probe.exe" --interval-probe
if ($LASTEXITCODE) { throw 'Probe failed' }
```
