"""Optional end-to-end shutter test using an independent H.264 and AAC decoder."""

import argparse
from array import array
from fractions import Fraction
from hashlib import sha256
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import wave


WIDTH, HEIGHT, RATE, HZ = 320, 180, 29, 48_000


def require(outcome, message):
    if not outcome:
        raise RuntimeError(message)


def run(*args):
    result = subprocess.run(args, stdin=subprocess.DEVNULL, capture_output=True,
                            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0), timeout=90)
    if result.returncode:
        raise RuntimeError(result.stderr.decode("utf-8", errors="replace"))
    return result.stdout


def fixture(folder):
    # Two isolated 2 ms PCM pulses. Shifting by 97 ms and trimming 43 ms
    # places them at 210 and 720 ms, both between video frame boundaries.
    pcm = bytearray(HZ * 2)
    for ms in (156, 666):
        start = ms * 48 * 2
        pcm[start:start + 192] = b"\x00\x40" * 96
    with wave.open(str(folder / "pulses.wav"), "wb") as f:
        f.setparams((1, 2, HZ, 0, "NONE", "PCM"))
        f.writeframes(pcm)
    scene = {
        "version": 1, "dimension": "3D", "style": "clean", "duration": 1,
        "camera": {"view": "topDown", "position": [0, 0, -12], "span": 4},
        "environment": {"shadows": False, "background": [0, 0, 0]},
        "materials": [{"id": 1, "unlit": True}],
        "entities": [
            {"id": 1, "color": [1, 1, 1], "material": 1, "keys": [
                {"time": i, "position": [4*i - 2, 0, 0], "size": [.2, 1, 1]}
                for i in (0, 1)]},
            {"id": 2, "color": [0, 0, 0], "material": 1,
             "position": [0, -2, 0], "size": [12, 1, 8]},
        ],
        "audio": [{"path": "pulses.wav", "start": .097, "trim": .043, "duration": .88}],
    }
    path = folder / "sweep.meridian"
    path.write_text(json.dumps(scene), encoding="utf-8")
    return path


def packet_clocks(path):
    data = json.loads(run("ffprobe", "-v", "error", "-show_entries",
                          "stream=index,codec_name,time_base,sample_rate,channels,width,height:"
                          "packet=stream_index,pts,duration:packet_side_data=side_data_type,skip_samples", "-of", "json", path))
    streams = {s["codec_name"]: s for s in data["streams"]}
    require(len(data["streams"]) == 2 and set(streams) == {"aac", "h264"}, "Wrong streams")
    audio, video = streams["aac"], streams["h264"]
    require((int(audio["sample_rate"]), audio["channels"]) == (HZ, 2), "Wrong AAC format")
    require((video["width"], video["height"]) == (WIDTH, HEIGHT), "Wrong image size")

    def clock(stream):
        unit = Fraction(stream["time_base"])
        return [(p["pts"] * unit, p["duration"] * unit)
                for p in data["packets"] if p["stream_index"] == stream["index"]]

    v, a = clock(video), clock(audio)
    require(len(v) == RATE and len(a) >= HZ // 1024, "Wrong packet count")
    require(all(abs(t - Fraction(i, RATE)) <= Fraction(1, 10_000)
                for i, (t, _) in enumerate(v)), "Video timeline drift")
    # FFmpeg stores AAC encoder delay as negative priming packets and explicit
    # skip_samples. Only discount padding the demuxer actually declares.
    first = next(p for p in data["packets"] if p["stream_index"] == audio["index"])
    delay = sum(int(x.get("skip_samples", 0)) for x in first.get("side_data_list", [])
                if x.get("side_data_type") == "Skip Samples")
    require(0 <= delay <= 2048 and delay % 1024 == 0, "Unexpected AAC priming")
    require(all(abs(t - Fraction(i * 1024 - delay, HZ)) <= Fraction(1, 10_000)
                for i, (t, _) in enumerate(a)), "Audio timeline drift")
    return v, a


def decode(path):
    cmd = ["ffmpeg", "-nostdin", "-v", "error", "-threads", "1",
           "-filter_threads", "1", "-i", path]
    pcm = run(*cmd, "-vn", "-f", "s16le", "pipe:1")
    require(HZ <= len(pcm) // 4 <= HZ + 2048 and not len(pcm) % 4, "Unexpected AAC tail")
    samples = array("h", pcm)
    if sys.byteorder != "little":
        samples.byteswap()
    onsets = []
    for channel in (0, 1):
        active = [i for i, v in enumerate(samples[channel::2]) if abs(v) >= 4096]
        groups = [[t for t in active if abs(t - ms*48) < 480] for ms in (210, 720)]
        require(sum(map(len, groups)) == len(active), "Unexpected loud sample outside pulse windows")
        require(all(70 <= len(g) <= 140 and abs(g[0] - ms*48) <= 48
                    for ms, g in zip((210, 720), groups)), "Missing or displaced pulse")
        onsets.append([g[0] for g in groups])
    require(onsets[0] == onsets[1], "Channel onset mismatch")

    pixels = run(*cmd, "-an", "-pix_fmt", "gray", "-fps_mode", "passthrough",
                 "-f", "rawvideo", "pipe:1")
    require(len(pixels) == RATE * WIDTH * HEIGHT, "Unexpected decoded video length")
    rows = [pixels[i:i+WIDTH] for i in range(WIDTH * (HEIGHT//2), len(pixels), WIDTH*HEIGHT)]
    widths = [sum(level >= 48 for level in row) for row in rows]
    require(all(6 <= w <= 23 for w in widths), "Marker missing or unclipped background")
    for frame, row in enumerate(rows):
        u = frame / RATE
        center = WIDTH/2 + (4 * u*u * (3 - 2*u) - 2) * HEIGHT/4
        lit = [x + .5 for x, level in enumerate(row) if level >= 48]
        require(abs(sum(lit)/len(lit) - center) < 2, "Wrong motion in decoded movie")
    return pcm, onsets[0], pixels, widths


def check(cli, folder):
    scene = fixture(folder)
    reference = None
    decoded = []
    for count in (1, 3, 8):
        path = folder / f"sweep-{count}.mp4"
        result = json.loads(run(cli, "movie", scene, "--out", path, "--fps", str(RATE),
                                "--width", str(WIDTH), "--height", str(HEIGHT),
                                "--samples", str(count), "--shutter", "360", "--warp"))
        require(result["software"] and result["frames"] == RATE and
                result["sampleFrames"] == RATE * count, "Wrong render count")
        clocks = packet_clocks(path)
        pcm, onsets, pixels, widths = decode(path)
        if reference is None:
            reference = (clocks, pcm)
        require(clocks == reference[0], "Changing the shutter changed packet timing")
        require(pcm == reference[1], "Changing the shutter changed decoded PCM")
        decoded.append(pixels)
        middle = widths[12:17]
        if count == 1:
            require(max(middle) <= 10, "Unexpected blur without temporal sampling")
        else:
            require(min(middle) >= 13, "No motion blur on the moving bar")
        print(f"Samples per frame {count}, {len(clocks[0])} H.264 and {len(clocks[1])} AAC packets, "
              f"{len(pcm)//4} stereo sample frames, pulse indices {onsets}, "
              f"bar widths in frames 12-16 {middle}")
    require(len({sha256(p).digest() for p in decoded}) == 3, "Identical video outputs")
    print("Decoded PCM SHA-256", sha256(reference[1]).hexdigest())
    print("Three distinct decoded videos. Identical stream clocks and decoded stereo audio.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path, help="Path to the built meridian-cli executable")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="meridian-audio-") as tmp:
        check(args.cli.resolve(strict=True), Path(tmp))
