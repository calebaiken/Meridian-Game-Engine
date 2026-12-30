# Native audio and movie export

The Windows engine reads local WAV, MP3, FLAC and M4A files with Media Foundation. Export voice recordings or edits from Audacity or ElevenLabs, then select the file on disk. The engine does not call a voice service, send media over the network, or require a service key. Use a WAV master for cues that must land precisely on a frame. MP3 compression and decoder lead-in can change the timing.

## Clip timing and playback

An `AudioClip` uses seconds for `start` (timeline position), `trim` (source offset), and `duration` (playable interval). A clip with `start = 2`, `trim = 0.5`, `duration = 1` plays source seconds 0.5 through 1.5 at timeline seconds 2 through 3. Gain is linear. A value of 1 preserves the level and 0 mutes the contribution.

The mixer rounds positions to the nearest 48 kHz sample. It sums simultaneous clips in floating point and saturates once when writing stereo PCM16. Lower gains if the mix clips. Gaps and source material past EOF yield silence. The mixer holds the current decoded block for each active clip. Long trims request a seek with one second of preroll and fall back to reading from the beginning if seeking is unavailable.

Call `CoInitializeEx` before constructing `meridian::Media` and destroy all movie writers before destroying it. File arguments use UTF-8. `duration(path)` reports the source presentation duration from Windows. `play(clips, time)` restarts at the specified timeline time and plays a snapshot of the clip list through the default waveOut device. Use `stop()` to interrupt it. The first buffer must start successfully before `play` returns. Later device or decoding errors surface on `stop` or the next `play`. Preview latency depends on the audio device and scheduler. Offline encoding does not record the live preview or require an audio device.

## Export

`MovieWriter(path, width, height, fps, clips)` accepts even frame dimensions and a positive integer rate up to 240 fps. Actual encoder limits depend on the installed Windows codecs. Pass each frame to `add` as tightly packed, top-down RGBA8. Composite transparency beforehand because the encoder drops alpha. Call `finish()` once after the last frame. The writer stages a unique MP4 in the destination directory, releases the encoder, and replaces the selected destination only on successful finalization. Code calling the writer owns overwrite confirmation.

- The video stream uses H.264 High Profile with limited-range BT.709 NV12 input. B-frames are disabled to avoid a one-frame delay observed in the Windows MP4 muxer.
- When clips exist, the movie includes stereo AAC-LC at 48 kHz and 160 kb/s. An empty clip list produces a video-only MP4.
- Frame `n` starts at `floor(n × 10,000,000 / fps)` in 100 ns ticks. The corresponding audio block starts at `floor(n × 48,000 / fps)`. Computing both boundaries from the frame index prevents cumulative drift for rates such as 29 fps. AAC block padding can extend the audio tail by part of a codec frame.

[Motion blur](shutter.md) changes the number and timing of scene evaluations inside a video frame. The renderer submits one finished image to the writer, so the audio mixer still advances once per video frame. In the editor, the final image remains cancellable while the progress dialog offers **Cancel render**. The editor drains pending cancel input, displays **Saving movie…** and finalizes the file. Abandoning a render leaves an existing destination intact.

The implementation uses the Windows SDK [AAC encoder](https://learn.microsoft.com/en-us/windows/win32/medfound/aac-encoder), [H.264 encoder](https://learn.microsoft.com/en-us/windows/win32/medfound/h-264-video-encoder), and [Media Foundation sink writer](https://learn.microsoft.com/en-us/windows/win32/medfound/tutorial--using-the-sink-writer-to-encode-video). No codec binaries ship with the engine. An installation missing Media Foundation or the encoders will report an error.

## Reproducing the checks

Build the CMake target `test-media` and run `ctest -R "^media$" --output-on-failure` in the build directory. The test generates a four-second mono 24 kHz WAV with two isolated pulses. It checks Unicode paths, malformed input rejection, preservation of completed output during an abandoned export, video format and timestamps for all 29 frames, stereo AAC decode, silence, trim and overlapping gain. This test does not need speakers or an external media tool.

For independent decoding on Windows, run `python tools/check-exposure.py bin/meridian-cli.exe` with FFmpeg and FFprobe on PATH. This optional check generates two 2 ms pulses, offsets and trims the clip, and renders one second at 29 fps with one, three and eight samples. It compares packet clocks and every decoded audio byte, checks pulse placement in both channels and measures the width and position of a moving marker in the decoded H.264 images. All fixtures live in a private temporary directory. Python and FFmpeg are development tools and are absent from the portable package.

Run the native media test executable with `--keep` to retain its fixtures in a new subdirectory of the current directory. Optional `--preview` queues and stops a muted clip through waveOut. An optional filename argument accepts a four-second MP3 conversion of the test WAV to exercise MP3 import and re-export. For independent inspection, the following commands use FFmpeg installed separately. Run them inside a retained fixture directory.

```powershell
ffmpeg -n -i 'impulse-λ.wav' -ar 44100 -c:a libmp3lame -b:a 128k impulse.mp3
ffprobe -v error -show_streams 'frames-λ.mp4'
```

On the development machine, FFprobe measured both stream starts at 0, video duration 1.000000 s and AAC duration 1.002646 s. Decoded pulse onsets in the WAV-derived movie were approximately 0.250, 0.550 and 0.750 s. The MP3-derived control's first pulse began at 0.289 s, about 39 ms later than the WAV source. That difference is specific to the tested file and codec chain. The optional import and re-export check also ran successfully with 44.1 kHz FLAC and 48 kHz AAC in M4A. The preview test was silent and did not assess listening quality.
