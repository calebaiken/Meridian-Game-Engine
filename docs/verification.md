# Release checks for Meridian 0.2.0

Windows x64, 29 December 2026 UTC. This is an early engineering build. The editor, command line and three licenses are the whole portable distribution. No desktop dashboard, film, project assets, engine sources, test files or development tools are part of it.

| Portable component | Bytes |
| --- | ---: |
| Meridian.exe | 1,977,344 |
| meridian-cli.exe | 4,608 |
| Three license files | 3,225 |
| All files | 1,985,177 |
| Meridian-0.2.0-win64.zip | 1,016,092 |

The installed payload grew by 41,472 bytes from 0.1, about 2.13%. The CLI is a console launcher for the shared editor executable. Windows supplies the D3D11, imaging and media libraries. The editor still uses the system shader compiler for its UI. The scene shaders are built ahead of time.

| File | SHA-256 |
| --- | --- |
| Editor | `4ba4c976e1939204c2228f69a14e215f576480da3e1ca87dfec535679d0bac21` |
| CLI | `5e93544e628f3bdb6daf3e37884082810c9cf7695a28d7cc2b4bb96ae1b440c5` |
| ZIP | `5cf9e6d21e1837e33026a3dd04eb0beb2f032ff90e0b65294afbc2989ecae5bf` |

All five archived files matched the installed and original files by hash. An independent extraction reproduced the native 1422 × 853 editor capture using a copy of the [materials fixture](checks/materials.meridian) from a fresh working directory. This was the same Windows host. A clean-machine test remains open.

- [All 27 CTest suites](evidence/ctest.txt) passed, with no skips. [CLI tests](evidence/cli.txt) ran 166 checks across 35 invocations, including a WARP frame and a movie.
- [Editor](qa-workbench.md) ran 209 normal checks, 260 with 17 captures and 843 independent checks. Manual IME, file-dialog, multi-monitor and extended-use acceptance remains open.
- [Local lights](qa-lights.md) matched 338,934 channel comparisons within two display steps per device. [Bloom](qa-bloom.md) passed 123 checks per device. [Shading](qa-shading.md) preserves two failed runs and the exact 439-check retest on the integrated AMD adapter and WARP.
- [Animation](qa-rigging.md) compared a generated rig with a decoded H.264 export. The 11,007 silhouette probes agreed. [HDR](qa-sky.md) and [reflection filtering](qa-prefilter.md) have separate reference checks.
- [Sensors](qa-sensors.md) and [angular motion](qa-rotation.md) cover crossing events and the finite sweep budget. A flagged tick may hold back a solid or miss an unresolved sensor. Hosts must handle this explicitly.

These are functional and bounded numerical checks. No equivalent-content benchmark, input-latency study, sustained performance run, or parity claim against other engines is included.

---

# Release checks for Meridian 0.1

Windows x64 Release, December 28, 2026 local time. Visual Studio 2026 Community, MSVC 19.52, Windows SDK 10.0.26100.0 and CMake 4.3.1. The host reported an AMD Ryzen 7 5700U. The D3D11 test executable identified the AMD Radeon integrated adapter. Windows also lists a GeForce MX450. These timings are for the adapter named in the test output.

## Storage and idle cost

| Component | Bytes |
| --- | ---: |
| Native editor | 1,347,072 |
| Optional automation CLI | 593,408 |
| Three license files | 3,225 |
| Portable directory | 1,943,705 |
| ZIP archive | 1,001,030 |

The archive was extracted to a separate directory. Each of its five files matched the corresponding installed file by SHA-256. The extracted command line created and validated an empty 2.5D scene. The original distribution is named `Meridian-0.1.0-win64.zip` and lives outside the source tree.

| File | SHA-256 |
| --- | --- |
| Editor | `8fd68c2b77e747222abbd0643cadffe46a31ba12a0609538800c4f875bb75505` |
| CLI | `6823b3f925929b5ce7183b92aa5d377171326b2f2ee9efaf26956b9a7c0f7ecc` |
| ZIP | `9b88f722c373f4c653eb4bd3a98ad0d5e71a5c00c936a598e62b90b54ee84ad8` |

[The idle measurement](checks/idle-final.json) used a fresh, hidden, empty editor, a four-second settling period and a 6.03-second sample. The final build showed a 41.97 MiB working set, 34.00 MiB of private bytes and zero CPU seconds at the resolution of the process counter. This does not measure VRAM, foreground interaction, a loaded project or a sustained editing session. These are single observations. Disk size excludes system libraries, compiler, project media and source.

## Throughput

Five runs on the integrated GPU used the Realistic setting, a 1280 × 720 offscreen target, a 2048² shadow map and an array of boxes, spheres and cylinders at 32 segments. Each run included five warm-up frames followed by 60 measured frames for each workload. A D3D11 event query synchronized each frame with GPU completion. The timer includes CPU submission and synchronization. It excludes the UI, presentation, capture and readback.

| Enabled objects | Visible draws | Visible triangles | Range of run medians (ms) | Range of run p95 (ms) |
| ---: | ---: | ---: | ---: | ---: |
| 100 | 100 | 36,312 | 1.33–2.60 | 1.74–6.38 |
| 10,100 | 100 | 36,312 | 2.00–3.25 | 3.10–6.89 |

The second workload places 10,000 additional entities outside the camera. The test isolates the cost of rejecting distant objects. It gives no estimate for 10,100 visible draws. These are [short synchronized samples](checks/graphics-bench.txt). Large textured scenes, animation, thermals, more visible geometry and cinematic supersampling can substantially change performance.

[The CPU benchmark](checks/physics-bench.txt) used 128 resting dynamic boxes and 2,048 static tiles. After 240 warm-up ticks the next 1,200 took a median of 0.483 ms and p95 of 0.510 ms per tick. This excludes rendering and user callbacks. Contact-heavy moving bodies can have very different costs.

## Functional evidence

The [CTest record](checks/CTest.txt) contains the seven passing suites. Checks include malformed data, round trips, Unicode filenames, a generated binary GLB, fixed-step behavior, replay, collision events, rendered pixels across all 18 dimension and style pairs, separate visibility and shadow culling, imported sprites, audio mixing, and editor actions. The UI test sends mouse and keyboard events through Dear ImGui using a D3D11 software device. It checks object creation, picking, dragging, undo, redo, simulation isolation, pause, step, camera and object keys, adjacent-key deletion, save, reopen and resize. OS file pickers and long sessions were not exercised by that test.

The end-to-end movie test rendered 18 frames at 320 × 180 and 24 fps, with camera interpolation, a hold, a cut, object motion and an AAC track from a silent WAV. Windows Media Foundation decoded all 18 H.264 frames with the expected timestamps. Maximum per-frame mean absolute difference on the sampled luma grid was 0.58 code values out of 255. The test checked the moving object's center pixel and its GPU ID before and after movement. Separate audio tests use signal pulses for trim, overlap, timing and channel checks. No voice quality or music was evaluated. Full-length and 4K movie exports were not tested.

[The editor capture](checks/meridian-release.png) uses [this four-object materials fixture](checks/materials.meridian). It shows a diagnostic scene with native geometry and shaders. The [default window](checks/blank-release.png) opens blank. Neither picture is an external render. The interface is an initial implementation of the Crimson Archive design direction. Usability with a human creator, broader screen sizes and assistive technologies still needs evaluation.

## Reproduce

Run from the repository root in PowerShell. The source tree contains all three C++ dependencies. The Windows SDK and an MSVC build environment must be installed for a rebuild.

```powershell
.\build.ps1
.\build\out\Release\test-physics.exe --benchmark
1..5 | ForEach-Object { .\build\out\Release\test-render.exe --bench }
.\build\out\Release\test-render.exe --warp
.\build\out\Release\test-media.exe --preview
.\tools\measure-idle.ps1
.\bin\meridian-cli.exe validate .\docs\checks\materials.meridian
```

`Meridian.exe --snapshot fresh-name.bmp` captures the actual editor back buffer to a new file and exits. Supply a scene path afterward to capture a specific scene. The published PNGs are lossless transcodes of those captures.

## Interpreting the result

The benchmark is for a small renderer test. It provides no comparison against UE5 or Blender. No matched scene, visual-fidelity threshold or blinded realism evaluation has been run. Production ambitions still require a representative asset set, complete material import, indirect lighting, geometry and texture streaming, character animation, frame-time and memory budgets on target hardware, and a standalone game distribution pipeline.
