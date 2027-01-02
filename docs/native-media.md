# Native audio and movie export

The Windows engine reads local WAV, MP3, FLAC and M4A files with Media Foundation. Export voice recordings or edits from Audacity or ElevenLabs, then select the file on disk. The engine does not call a voice service, send media over the network, or require a service key. Use a WAV master for cues that must land precisely on a frame. MP3 compression and decoder lead-in can change the timing.

## Clip timing and playback

An `AudioClip` uses seconds for `start` (timeline position), `trim` (source offset), and `duration` (playable interval). A clip with `start = 2`, `trim = 0.5`, `duration = 1` plays source seconds 0.5 through 1.5 at timeline seconds 2 through 3. Gain is linear. A value of 1 preserves the level and 0 mutes the contribution.

The mixer rounds positions to the nearest 48 kHz sample. It applies each clip's gain, fades and balance, sums simultaneous clips in floating point and saturates once when writing stereo PCM16. Lower gains if the mix clips. Gaps and source material past EOF yield silence. The mixer holds the current decoded block for each active clip. Long trims request a seek with one second of preroll and fall back to reading from the beginning if seeking is unavailable.

Call `CoInitializeEx` before constructing `meridian::Media` and destroy all movie writers before destroying it. File arguments use UTF-8. `duration(path)` reports the audio presentation length when available. `play(clips, time)` restarts at the specified timeline time and plays a snapshot of the clip list through the default waveOut device. Use `stop()` to interrupt it. The first buffer must start successfully before `play` returns. Later device or decoding errors surface on `stop` or the next `play`. Preview latency depends on the audio device and scheduler. Offline encoding does not record the live preview or require an audio device.

The Windows reader checks for a single AAC sound track in a local, unfragmented MPEG-4 file. For a single contiguous, unit-speed edit it applies the source offset at startup and on seeks, and stops at the end of the edit. With no edit the source starts at zero and ends at the declared media duration. The check reads at most 32 MiB of movie metadata and skips over the encoded media. Complex edits, multiple audio tracks and unsupported layouts use the system reader's timing. If precise placement matters, compare the exported WAV with the original recording.

## Fades and stereo balance

Each entry in the scene's `audio` array can set `fadeIn`, `fadeOut` and `balance`. All three default to zero. For example, this clip starts 0.0625 s into the scene and skips the first 0.125 s of its WAV.

```json
{
  "path": "cue.wav", "start": 0.0625, "trim": 0.125, "duration": 0.75,
  "gain": 0.75, "fadeIn": 0.625, "fadeOut": 0.5, "balance": 0.5
}
```

Each fade accepts zero through the clip's duration in seconds. The ramps are linear in amplitude. When they overlap, the quieter ramp wins, so a short clip may never reach full gain. In this example the fade level 0.375 s into the clip is 0.6. After gain and balance, the left channel plays at 0.225 of its original amplitude and the right at 0.45.

Balance ranges from −1 (left only) to +1 (right only). Zero preserves both channels. A positive value attenuates the left channel by that fraction. A negative value attenuates the right by its magnitude. No signal moves between channels.

For a sample-accurate reference, round duration, fade-in and fade-out independently to the nearest 48 kHz sample counts `N`, `F` and `R`. The first sample after the trim is `n = 0` and the last is `N − 1`. The fade multiplier is `min(1, n/F, (N − 1 − n)/R)`. Omit a term when its denominator is zero. A nonzero fade-in count therefore silences the first sample and a nonzero fade-out count silences the last.

`meridian-cli schema` reports the mixing rules under `audioEnvelope`. Inspect and [patch](automation.md) expand missing values. Compact saves omit each zero-valued envelope field independently. When shortening a clip, shorten any longer fade in the same edit.

## Export a WAV master

```powershell
bin/meridian-cli.exe mix sequence.meridian --out soundtrack.wav
```

Open the resulting stereo WAV in Audacity for editing or measurement. The command works without a GPU, speakers or a video encoder. It uses the same gain, fades, trims and balance as the movie mixer. An hour of stereo PCM16 at 48 kHz occupies 691,200,044 bytes including the header. The writer streams up to 4,096 pairs per block, so it can render long sequences without holding the whole mix in memory.

`Media::mixWave(path, clips, seconds)` and the CLI require at least one clip and a new local `.wav` file. They return the number of stereo sample pairs, rounded to the nearest pair at the scene end. In the [CLI report](automation.md) this is `audioFrames`. Gaps and time after a source ends are silent. For a precisely timed 0.25 s shot the WAV has 12,000 pairs, independent of video frame rate.

## Export

`MovieWriter(path, width, height, fps, clips)` accepts even frame dimensions and a positive integer rate up to 240 fps. Actual encoder limits depend on the installed Windows codecs. Pass each frame to `add` as tightly packed, top-down RGBA8. Composite transparency beforehand because the encoder drops alpha. Call `finish()` once after the last frame. The writer stages a unique MP4 in the destination directory, releases the encoder, and replaces the selected destination only on successful finalization. Code calling the writer owns overwrite confirmation.

- The video stream uses H.264 High Profile with limited-range BT.709 NV12 input. B-frames are disabled to avoid a one-frame delay observed in the Windows MP4 muxer.
- When clips exist, the movie includes stereo AAC-LC at 48 kHz. The Windows encoder requests 192 kb/s. The Linux encoder requests 160 kb/s. An empty clip list produces a video-only MP4.
- The editor, sequence player and CLI stop mixing at the nearest 48 kHz sample to the scene end. A partial final video frame gets silence beyond that point. For example, 0.25 s at 29 fps produces eight frames and 13,241 PCM sample pairs. The final 1,241 pairs are silence before AAC encoding. A clipped fade keeps its original slope, and a clip scheduled after the cutoff cannot start in the padding.
- Native callers can pass an optional end time in seconds as the last argument of `Media::play` or `MovieWriter`. Omit it for an unbounded timeline, as the simulation player does. The playback cursor stays in double precision until sample conversion. For a stored scene duration equal to the single-precision representation of a video frame boundary, the engine uses that frame count. Otherwise it rounds the duration times the frame rate up in double precision. This keeps a 0.3 second shot at 30 fps to nine frames.
- Frame `n` starts at `floor(n × 10,000,000 / fps)` in 100 ns ticks. The nominal audio boundary is `floor(n × 48,000 / fps)` stereo sample pairs. For a movie spanning a scene, the final block extends to the rounded scene endpoint if needed. This can add up to seven pairs for stored scene durations. An 11-frame shot at 29 fps keeps all 18,207 pairs. AAC padding can extend the encoded tail further.

`MovieWriter::audioFrames()` counts stereo pairs before compression. Windows feeds one additional silent 1,024-pair packet to the AAC encoder to preserve the sound at the first frame. Before publication it checks the temporary MP4's sample tables and writes a [presentation edit and roll groups](https://developer.apple.com/documentation/quicktime-file-format/using_track_structures_to_represent_encode_delay_explictly) in the final metadata. The edit skips that packet and ends at the requested pair. If the installed Windows muxer produces an unrecognized layout, export stops before replacing the destination.

**Playback compatibility.** FFmpeg honored the edit in the tested files. On the tested Windows host, the raw Media Foundation source reader returned the extra packet at time zero. A player that ignores the edit can present audio about 21.33 ms late. Meridian accounts for this during Windows input on the supported layouts above. Use the WAV master when sending cues to tools that ignore edits.

[Motion blur](shutter.md) changes the number and timing of scene evaluations inside a video frame. The renderer submits one finished image to the writer, so the audio mixer still advances once per video frame. In the editor, the final image remains cancellable while the progress dialog offers **Cancel render**. The editor drains pending cancel input, displays **Saving movie…** and finalizes the file. Abandoning a render leaves an existing destination intact.

The implementation uses the Windows SDK [AAC encoder](https://learn.microsoft.com/en-us/windows/win32/medfound/aac-encoder), [H.264 encoder](https://learn.microsoft.com/en-us/windows/win32/medfound/h-264-video-encoder), and [Media Foundation sink writer](https://learn.microsoft.com/en-us/windows/win32/medfound/tutorial--using-the-sink-writer-to-encode-video). No codec binaries ship with the engine. An installation missing Media Foundation or the encoders will report an error.

## Reproducing the checks

Build the CMake target `test-media` and run `ctest -R "^media$" --output-on-failure` in the build directory. The test generates a four-second mono 24 kHz WAV with two isolated pulses. It checks Unicode paths, malformed input rejection, preservation of completed output during an abandoned export, video format and timestamps for all 29 frames, stereo AAC decode, silence, trim and overlapping gain. This test does not need speakers or an external media tool.

Build and run `test-qa-aac-preroll` on Windows to check edit and roll metadata, publication failures, cue timing, a seek longer than two seconds and the last pair of a cut. Its default mode also reports how the raw Windows reader handles edits. Use `--strict-mf` to make raw reader alignment a separate pass condition. This diagnostic fails on the tested host even when Meridian reimport passes.

Use the CLI tests below with FFmpeg and FFprobe on PATH. Only the movie tests need graphics. On Linux use the native CLI path and run visual tests under Xvfb or an X11 display.

```powershell
python tests/audio-envelope-cli.py bin/meridian-cli.exe
python tests/audio-envelope-cli.py bin/meridian-cli.exe --render
python tests/audio-envelope-cli.py bin/meridian-cli.exe --render --correlated
python tests/pcm-edges-cli.py --cli bin/meridian-cli.exe --padding
python tests/aac-import-cli.py bin/meridian-cli.exe --v1
python tests/audio-tail-cli.py bin/meridian-cli.exe
python tests/movie-clock-cli.py bin/meridian-cli.exe
python tools/check-audio-edges.py --self-test --padding
python tools/check-audio-edges.py --cli bin/meridian-cli.exe --flac --padding
```

The envelope test checks exact WAV samples and JSON edits. With `--render` it decodes two one-second movies and compares timing and gain at 14 stereo markers. Use `--correlated` to align the two channels' opposite-polarity pulses. The edge test checks dry, faded and hard-panned signals through 44.1 and 48 kHz sources. Omit `--flac` for PCM input or `--padding` for a whole-second cut. The analyzer self-test inserts known faults without using Meridian. The M4A test includes unedited AAC and fast-start metadata. Its optional `--v1` test exercises a nondefault edit offset and a cut through a live signal on Windows.

For independent shutter checks, run `python tools/check-exposure.py bin/meridian-cli.exe` with FFmpeg and FFprobe on PATH. This optional check generates two 2 ms pulses, offsets and trims the clip, and renders one second at 29 fps with one, three and eight samples. It compares packet clocks and every decoded audio byte, checks pulse placement in both channels and measures the width and position of a moving marker in the decoded H.264 images. All fixtures live in a private temporary directory. Python and FFmpeg are development tools and are absent from the Windows portable package.

Run the native media test executable with `--keep` to retain its fixtures in a new subdirectory of the current directory. Optional `--preview` queues and stops a muted clip through waveOut. An optional filename argument accepts a four-second MP3 conversion of the test WAV to exercise MP3 import and re-export. For independent inspection, the following commands use FFmpeg installed separately. Run them inside a retained fixture directory.

```powershell
ffmpeg -n -i 'impulse-λ.wav' -ar 44100 -c:a libmp3lame -b:a 128k impulse.mp3
ffprobe -v error -show_streams 'frames-λ.mp4'
```

In an earlier test before explicit AAC timing edits, a one-second movie had an AAC duration of 1.002646 s. The WAV-derived first pulse landed at about 0.250 s. An MP3 conversion moved it to 0.289 s. That 39 ms difference was specific to the tested file and codec chain. The muted preview check measures device behavior and provides no listening assessment.
