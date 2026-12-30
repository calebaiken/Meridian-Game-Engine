# Meridian 0.8.0

Choose **Individual origins** in the group inspector to resize or rotate several objects in place. The shared handle stays at the mean of unlocked positions. Press **Ctrl + P** and search for **Pivot** to switch back to **Selection center**. [Independent editor checks](qa-pivots.md) cover both modes.

Use **Import asset** and check the footer for unsupported GLB features. To inspect a model before adding it to a scene, run `meridian-cli inspect-model model.glb`. Add `--clip 0 --time 0.25` for sampled bounds. [Interchange checks](blender.md) cover three files exported with Khronos glTF Blender I/O. A model can have working movement while optional color keys are skipped. [The inspector](rigging.md#inspect-a-glb-before-linking-it) reports both counts.

## Animation timing

The sampler now shares a key search across tracks that refer to the same input accessor. A [paired CPU benchmark](qa-rig-intervals.md) measured 13.88 to 9.86 microseconds per pose in a small mesh with 128 dense tracks on a shared timeline. Results for separate timelines varied. The larger, 60,000-vertex comparison showed little timing difference between input layouts. Across both large mesh sizes, every one of 8,640,000 paired vertices and 240 pose bounds matched.

## Portable Windows x64 build

| Component | Bytes |
| --- | ---: |
| Editor | 2,478,592 |
| Player | 1,354,240 |
| Command launcher | 4,608 |
| License notices | 3,225 |
| Installed total | 3,840,665 |
| ZIP | 1,894,760 |

The installed size grew by 28 KiB over [0.7.0](release-0.7.0.md). The [six files in the extracted copy](evidence/0.8.0/verified.json) matched staging before and after tests. Its initial 1,422 × 853 editor back buffer matched the build byte for byte. A separate hidden blank editor measured 42.04 MiB working set and 35.64 MiB private bytes. The process CPU counter showed no increase over 6.00 s after settling. This observation does not measure active editing, peak usage or frame rate.

## Verification on 30 December 2026

- [All 62 Release tests](evidence/0.8.0/ctest.txt) passed in 144.68 seconds, including 698 independent group-pivot checks and 9,135 independent animation checks. The separate native capture run passed 591 checks.
- The extracted build ran 4,156 checks across 368 launches covering the [CLI](evidence/0.8.0/cli.txt), [player](evidence/0.8.0/player.txt), [actions](evidence/0.8.0/actions.txt), [camera](evidence/0.8.0/camera.txt), [shutter](evidence/0.8.0/shutter.txt) and [model inspection](evidence/0.8.0/model-info.txt). The 34 expected import rejections are part of the inspector checks.
- All 36 sharp calibration images matched 0.7 byte for byte on AMD Radeon Graphics, and all 36 matched separately on Windows WARP. Movies at 1, 3 and 8 samples per frame retained the same audio samples and packet clocks. The generated test pulses began at 210 ms and 720 ms. See [recorded diagnostics](evidence/0.8.0/checks.txt).
- An escaped extension name exposed a missed incremental link. MSBuild's default editor import library path overlapped the engine archive. The editor now reserves `MeridianStudio.lib` for its import library. Refreshing only the timestamp of the unchanged engine archive relinked both programs. The packager also refused four simulated stale outputs before staging.

## Limits

The selected pivot is an editor preference. GLB transform, skeletal and morph animation play on the CPU. Unsupported required extensions still fail import. Optional material animation and anisotropic shading are absent in this release. The Blender study was a source review with exported files. It did not test a running Blender instance. Production-scale streaming, indirect illumination and path tracing remain open.
