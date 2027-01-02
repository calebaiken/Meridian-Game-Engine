"""Check actual H.264 and mixed PCM counts at and next to frame boundaries."""
import argparse
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import wave


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def run(*args, root):
    env = dict(os.environ, DXVK_LOG_LEVEL="error", DXVK_LOG_PATH="none", SDL_AUDIODRIVER="unavailable")
    proc = subprocess.run(list(map(str, args)), cwd=root, capture_output=True, env=env,
                          stdin=subprocess.DEVNULL, timeout=150,
                          creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    require(proc.returncode == 0 and not proc.stderr, (proc.returncode, proc.stderr[-600:]))
    return json.loads(proc.stdout)


def check(cli, root):
    # The successor of float32(0.3) is an intentionally longer shot.
    bits = struct.unpack("<I", struct.pack("<f", .3))[0]
    above = struct.unpack("<f", struct.pack("<I", bits + 1))[0]
    cases = [(.3, 30, 9, 14400), (above, 30, 10, 16000), (11/29, 29, 11, 18207),
             (.25, 29, 8, 13241), (241/60, 60, 241, 192800), (.3, 30, 9, 0)]
    with wave.open(str(root/"short.wav"), "wb") as dest:
        dest.setparams((2, 2, 48000, 0, "NONE", "PCM"))
        dest.writeframes(struct.pack("<hh", 1000, -2000) * 2400)
    for i, (seconds, fps, frames, pairs) in enumerate(cases):
        scene = root / f"shot{i}.meridian"
        movie = root / f"shot{i}.mp4"
        audio = [dict(path="short.wav", duration=.05)] if pairs else []
        scene.write_text(json.dumps(dict(version=1, duration=seconds, style="clean", entities=[], audio=audio)),
                         encoding="utf-8")
        info = run(cli, "movie", scene, "--warp", "--width", 320, "--height", 180,
                   "--fps", fps, "--out", movie, root=root)
        require(info["ok"] is True and info["software"] is True and info["frames"] == frames
                and info["audioClips"] == len(audio) and info["audioFrames"] == pairs
                and info["fps"] == fps and info["bytes"] == movie.stat().st_size, info)
        report = run("ffprobe", "-v", "error", "-count_packets", "-show_entries",
                     "stream=codec_name,nb_read_packets,channels,sample_rate,duration_ts,time_base",
                     "-of", "json", movie, root=root)
        streams = report["streams"]
        require(sorted(s["codec_name"] for s in streams) == (["aac", "h264"] if pairs else ["h264"]), streams)
        video = next(s for s in streams if s["codec_name"] == "h264")
        require(int(video["nb_read_packets"]) == frames, video)
        if pairs:
            track = next(s for s in streams if s["codec_name"] == "aac")
            require(track["channels"] == 2 and int(track["sample_rate"]) == 48000, track)
            # The Windows writer sets both clocks to 48 kHz. Other muxers
            # can round presentation duration to an independent movie clock.
            if os.name == "nt":
                require(track["time_base"] == "1/48000" and int(track["duration_ts"]) == pairs, track)
        print(f"{seconds:.10g} s at {fps} fps, {frames} video packets and {pairs} mixed stereo pairs")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="Meridian frame clock ") as folder:
        check(args.cli.resolve(strict=True), Path(folder).resolve())
