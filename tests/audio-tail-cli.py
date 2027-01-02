"""Verify that partial final video frames contain silence beyond the scene. Requires FFmpeg/FFprobe."""
import argparse
from array import array
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import wave


HZ, END, START = 48_000, 12_000, 12_750
HALF, PEAK = 192, 18_432
PULSE = [(96 - abs(i - 96)) / 96 for i in range(HALF)]
PULSE += [-x for x in PULSE]
POWER = sum(x*x for x in PULSE)
EARLY = (6_000, 11_520)
LATE = ((12_750, 16_500), (240, 3_000))


def require(ok, reason):
    if not ok:
        raise AssertionError(reason)


def fixture():
    # One stereo WAV. The left channel spans the scene end. The right clip
    # begins 750 frames after it, leaving 491 frames in the 29 fps movie.
    pcm = array("h", [0]) * HZ
    for ch, centers in enumerate((EARLY + LATE[0], LATE[1])):
        for center in centers:
            for i, p in enumerate(PULSE):
                pcm[2 * (center - HALF + i) + ch] = round(PEAK * p)
    if sys.byteorder != "little":
        pcm.byteswap()
    return pcm.tobytes()


def verify(samples, stop, movie_end):
    # Measure signed pulse levels in decoded PCM. The fade remains tied to
    # all 24,000 source frames even when only the first 12,000 are audible.
    for ch, centers in enumerate((EARLY + LATE[0], LATE[1])):
        for center in centers:
            at = center + (START if ch else 0)
            if at + HALF > stop:
                continue
            first = 2 * (at - HALF) + ch
            level = sum(p*x for p, x in zip(PULSE, samples[first:first+4*HALF:2])) / POWER
            expected = PEAK if ch else PEAK * (23_999 - center) / 24_000
            require(abs(level - expected) <= .09 * expected, (ch, at, level, expected))
    if stop == END:
        # Allow 6 ms for AAC ringing. Both post-roll markers are outside this guard.
        peak = max(abs(v) for v in samples[2*(END+288):2*movie_end])
        require(peak < 500, f"Unexpected post-roll peak {peak} in {movie_end-END} padded frames")
        return peak


def check(cli, root):
    env = dict(os.environ, DXVK_LOG_LEVEL="error", DXVK_LOG_PATH="none", SDL_AUDIODRIVER="unavailable")

    def run(*words):
        p = subprocess.run(list(map(str, words)), cwd=root, env=env, stdin=subprocess.DEVNULL,
                           capture_output=True, timeout=60, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        require(p.returncode == 0 and not p.stderr, (p.args, p.returncode, p.stderr[-600:]))
        return p.stdout

    wav = "markers.wav"
    with wave.open(str(root / wav), "wb") as out:
        out.setparams((2, 2, HZ, 0, "NONE", "PCM"))
        out.writeframes(fixture())
    tracks = [dict(path=wav, duration=.5, fadeOut=.5, balance=-1),
              dict(path=wav, start=START / HZ, duration=.125, balance=1)]

    # The control and short cut at each rate encode exactly the same number
    # of frames. Only the authored end moves. Both control cues must decode.
    for fps, frames, control in ((29, 8, 141/512), (5, 2, .375)):
        movie_end = frames * HZ // fps
        lengths = []
        cases = [("control", control, tracks), ("short", .25, tracks)]
        if fps == 29:
            # A nonempty clip list still gets an AAC stream when every cue lies beyond the cut.
            cases.append(("delayed-only", .25, tracks[1:]))
        for label, duration, clips in cases:
            stem = f"{fps}-{label}"
            source, dest = root / (stem + ".meridian"), root / (stem + ".mp4")
            scene = dict(version=1, duration=duration, style="clean", entities=[], audio=clips)
            source.write_text(json.dumps(scene), encoding="utf-8")
            report = json.loads(run(cli, "movie", source, "--warp", "--width", 320, "--height", 180,
                                    "--fps", fps, "--out", dest))
            require(report["ok"] is True and report["software"] is True and report["audioClips"] == len(clips)
                    and report["fps"] == fps and report["frames"] == frames
                    and report["audioFrames"] == movie_end and report["bytes"] == dest.stat().st_size, report)
            streams = json.loads(run("ffprobe", "-v", "error", "-count_packets", "-show_entries",
                                     "stream=codec_name,channels,sample_rate,nb_read_packets",
                                     "-of", "json", dest))["streams"]
            codecs = {s["codec_name"]: s for s in streams}
            require(len(streams) == 2 and set(codecs) == {"h264", "aac"}, streams)
            audio = codecs["aac"]
            require(int(codecs["h264"]["nb_read_packets"]) == frames and int(audio["sample_rate"]) == HZ
                    and audio["channels"] == 2, streams)
            raw = run("ffmpeg", "-nostdin", "-v", "error", "-threads", 1, "-i", dest,
                      "-vn", "-f", "s16le", "pipe:1")
            require(len(raw) % 4 == 0 and movie_end <= len(raw)//4 <= movie_end + 2048, len(raw))
            samples = array("h", raw)
            if sys.byteorder != "little":
                samples.byteswap()
            lengths.append((int(audio["nb_read_packets"]), len(raw)//4))
            if label == "delayed-only":
                silent_peak = max(map(abs, samples))
                require(silent_peak < 500, f"Delayed cue leaked into the movie at peak {silent_peak}")
                print(f"{fps} fps delayed-only stereo AAC peak {silent_peak}")
            else:
                peak = verify(samples, round(duration * HZ), movie_end)
        require(len(set(lengths)) == 1, (fps, lengths))
        print(f"{fps} fps, {frames} video frames, {lengths[0][1]} decoded stereo frames, "
              f"{movie_end-END} padded frames, post-roll peak {peak}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="Meridian audio tail ") as temp:
        check(args.cli.resolve(strict=True), Path(temp).resolve())
