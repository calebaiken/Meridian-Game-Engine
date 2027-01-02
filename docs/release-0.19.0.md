# Meridian 0.19.0

## Shape a recording

Open **Cinematic** and use **Audio** to add a local recording. A WAV file exported from Audacity or downloaded from ElevenLabs works offline. Pick your clip under **Sound**. Leave **Start** at zero, set **Duration** to 2 seconds, **Fade in** to 0.25 and **Fade out** to 0.5. The level rises over the first quarter second, holds for 1.25 seconds, then returns to silence.

The graph shows the gain applied to the clip. The playhead follows it as you scrub. The **Audio** lane shows the part that fits within the sequence. If you shorten the sequence, a fade already in progress keeps its slope. If you shorten the clip itself, the editor limits both fade lengths to the new duration.

When the fades overlap, the lower gain wins. **Balance** at +0.5 halves the left channel and keeps the right channel at its original level. A value of −1 leaves only the left channel. The mixer sums clips before limiting the final level. Reduce **Gain** if overlapping clips distort.

## For scripts and native hosts

[Clip timing and examples](native-media.md) cover the three optional fields, sample rounding and channel levels. Existing projects use zero for all three fields. The editor, sequence player and exported movies share the envelope calculation at 48 kHz. Simulation playback can continue beyond a sequence boundary.

Export a [WAV master](native-media.md#export-a-wav-master) to bring the mix back into an audio editor. The command creates a new stereo PCM16 file at 48 kHz. It requires a scene with at least one audio clip.

```powershell
bin/meridian-cli.exe mix sequence.meridian --out soundtrack.wav
```

A quarter-second sequence produces 12,000 stereo pairs. A 29 fps movie covers eight video frames and receives 1,241 additional silent pairs. The `audioFrames` field reports the number of pairs supplied before compression. It excludes AAC priming and codec padding.

## Preserving the opening sound

On the Windows test computer the old encoder path replaced the first 448 samples of a calibration signal with silence. Meridian now feeds the encoder a 1,024-pair lead-in and records a presentation edit and roll groups in the temporary movie before publication. Windows AAC targets 192 kb/s. The Linux encoder remains at 160 kb/s.

FFmpeg honored the edit. The raw Windows Media Foundation source reader returned that extra packet at time zero, putting cues 21.33 ms late. Meridian compensates during [import of supported files](native-media.md#clip-timing-and-playback), including single, unit-speed M4A edits at 44.1 and 48 kHz. The raw-reader diagnostic still reports that discrepancy. Prefer WAV for timing-critical handoffs to software that ignores these edits.

## Verification and size

[Source b2cfc2b](https://github.com/calebaiken/Meridian-Game-Engine/commit/b2cfc2baf9e62eddacde54b1b168ee92f9f6e1db) passed [111 Windows suites](evidence/0.19.0/ctest.txt). The [detailed checks](evidence/0.19.0/checks.txt) include exact stereo WAV comparisons, six movie clock cases, two 29 fps marker layouts and 18 imports at three different trims. Twelve WAV and FLAC movie probes measured zero whole-sample lag on their active channels. The 44.1 kHz seek differed from FFmpeg by at most one 48 kHz pair. The independent edge analyzer rejected all 13 injected faults. These are signal measurements. Listening quality was not evaluated. The first hardware color-animation interoperability run timed out on a 512 × 320 frame after 30 seconds. Both adapters passed on a separate run with the same timeout and binaries.

The [tested Windows archive](evidence/0.19.0/verified.json) is 2,118,153 bytes compressed and 4,268,475 bytes installed. All seven installed files matched the archive. The extracted editor, CLI and player passed 5,314 checks across 481 launches. All 36 default reference images per device matched [0.18.0](release-0.18.0.md) byte for byte. The [installed studio profile](evidence/0.19.0/profile.json) records a separate 24-frame measurement on this shared host.

## Why the frame time changed

The first studio profile measured a median GPU time of 104.67 ms. The [earlier 0.18 run](evidence/0.18.0/profile.json) measured 14.95 ms. To separate the version change from variation on this shared machine, I ran the same scene on the same adapter in [six pairs](evidence/0.19.0/paired.json), alternating which version ran first. Each run used three warmup frames and 24 measured frames at 1280 × 720. All 288 GPU timings were available. Draw statistics matched at every frame.

| Windows version | Median of six GPU medians | Median across all 144 frames |
| --- | ---: | ---: |
| 0.18 | 104.40 ms | 104.27 ms |
| 0.19 | 104.38 ms | 104.45 ms |

The paired ratios ranged from 0.992 to 1.020. Both versions reproduced the slowdown. Its cause remains open. These measurements do not establish a sustained frame rate or a speed improvement.

```powershell
bin/meridian-cli.exe profile docs/checks/studio.meridian --time 0 --width 1280 --height 720 --frames 24 --fps 24 --warmup 3
```

Linux changes have not been run. The latest tested Ubuntu package is [0.14.0](release-0.14.0.md).
