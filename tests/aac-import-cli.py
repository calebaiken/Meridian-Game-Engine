"""Compare Meridian mix with FFmpeg for edited, raw and long-trimmed AAC. No display or speakers."""
import argparse
from array import array
import json
import math
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import wave


HZ, WIDTH = 48000, 512
LENGTH, END = 4 * HZ, 4 * HZ + HZ // 8
CUT = 165 * 1024
# One isolated signed burst per cue. Two straddle the seek and v1 edit boundaries.
CUES = (0, 2048, 24640, 96192, 119808, 120608, 145408, CUT + 1024 - 256, 176640, LENGTH - WIDTH)


def require(ok, detail):
    if not ok:
        raise AssertionError(detail)


def stimulus(path):
    pcm = array("h", [0]) * (2 * LENGTH)
    for i, base in enumerate(CUES):
        for c, centers in enumerate(((28, 112, 203, 256, 394, 480), (53, 158, 256, 312, 374, 448))):
            for j, at in enumerate(centers):
                sign = -1 if (i + j) % 2 else 1
                for k in range(-23, 24):
                    pcm[2*(base + at + k) + c] = sign * (24 - abs(k)) * (520 - 80*c)
    if sys.byteorder != "little":
        pcm.byteswap()
    with wave.open(str(path), "wb") as out:
        out.setparams((2, 2, HZ, 0, "NONE", "PCM"))
        out.writeframes(pcm.tobytes())
    return pcm.tobytes()


def box(data, parent, tag):
    # Only the small files generated below use this fixture reader.
    i, end = (0, len(data)) if parent is None else (parent + 8, parent + struct.unpack_from(">I", data, parent)[0])
    while i < end:
        size, name = struct.unpack_from(">I4s", data, i)
        require(8 <= size <= end-i, (i, name, size))
        if name == tag:
            return i
        i += size
    return None


def inspect(path, rate, raw=False, fast=False, v1=None):
    data = bytearray(path.read_bytes())
    movie, media = box(data, None, b"moov"), box(data, None, b"mdat")
    require((movie < media) == fast, (path, "moov order"))
    track = box(data, movie, b"trak")
    mdhd = box(data, box(data, track, b"mdia"), b"mdhd")
    require(data[mdhd+8] == 0 and struct.unpack_from(">I", data, mdhd + 20)[0] == rate, (path, rate))
    edits = box(data, track, b"edts")
    require((edits is None) == raw, (path, "edit presence"))
    if raw:
        return
    item = box(data, edits, b"elst")
    require(struct.unpack_from(">I4sIIIiI", data, item) ==
            (28, b"elst", 0, 1, LENGTH, 1024, 65536), (path, "expected a single AAC priming edit"))
    if v1:
        # Retain every packet and its offset. Present one fewer packet at the
        # head and cut through a live cue. Only metadata after mdat changes.
        mvhd, tkhd = box(data, movie, b"mvhd"), box(data, track, b"tkhd")
        require(movie > media and data[mvhd+8] == data[tkhd+8] == 0, "Expected v0 headers")
        require(struct.unpack_from(">II", data, mvhd+20) == (HZ, LENGTH), "Unexpected movie clock")
        for at in (mvhd+24, tkhd+28):
            struct.pack_into(">I", data, at, CUT)
        for at in (movie, track, edits, item):
            size, = struct.unpack_from(">I", data, at)
            struct.pack_into(">I", data, at, size+8)
        data[item+8:item+28] = struct.pack(">IIQqI", 1 << 24, 1, CUT, 2048, 65536)
        v1.write_bytes(data)


def stereo(raw):
    require(len(raw) % 4 == 0, "Misaligned PCM")
    pcm = array("h", raw)
    if sys.byteorder != "little":
        pcm.byteswap()
    return pcm[::2], pcm[1::2]


def compare(cue, actual, at, tolerance, limit, context):
    # Normalized RMS residual on signed PCM. A wrong channel, sign, shift
    # or gain cannot be hidden by refitting the amplitude.
    power = sum(v*v for v in cue)
    require(power > len(cue) * 1000**2, ("Weak reference", context))

    def error(shift):
        pos = at + shift
        block = actual[pos:pos+len(cue)]
        require(len(block) == len(cue), ("Truncated cue", context))
        return math.sqrt(sum((x-y)**2 for x, y in zip(block, cue)) / power)

    rms, lag = min((error(k), k) for k in range(-4, 5))
    require(abs(lag) <= tolerance and rms <= limit, (context, "lag", lag, "relative RMS", rms))
    return abs(lag), rms


def check(cli, ffmpeg, root, v1):
    env = dict(os.environ, SDL_VIDEODRIVER="unavailable", SDL_AUDIODRIVER="unavailable")
    for key in ("DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY", "XDG_RUNTIME_DIR"):
        env.pop(key, None)

    def run(*args):
        p = subprocess.run(args, cwd=root, env=env, stdin=subprocess.DEVNULL, capture_output=True,
                           timeout=45, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        require(p.returncode == 0 and not p.stderr, (args, p.returncode, p.stderr[-1024:]))
        return p.stdout

    source = root / "source.wav"
    original = stimulus(source)
    tool = (ffmpeg, "-nostdin", "-v", "error", "-threads", "1", "-filter_threads", "1")
    edited = root / "single-v1.m4a" if v1 else None
    jobs = [(source, HZ, 0)]
    for stem, rate in (("f48", HZ), ("fast", HZ), ("f44", 44100), ("raw", HZ)):
        path = root / (stem + ".m4a")
        flags = ("-movflags", "+faststart") if stem == "fast" else ()
        run(*tool, "-n", "-i", source, "-map", "0:a:0", "-c:a", "aac", "-b:a", "192k",
            "-ar", str(rate), "-movie_timescale", str(HZ), "-use_editlist", "0" if stem == "raw" else "1",
            *flags, path)
        inspect(path, rate, raw=stem == "raw", fast=stem == "fast", v1=edited if stem == "f48" else None)
        jobs.append((path, rate, 1024 if stem == "raw" else 0))
    if edited:
        jobs.append((edited, HZ, -1024))

    for path, rate, shift in jobs:
        decoded = run(*tool, "-i", path, "-map", "0:a:0", "-ac", "2", "-ar", str(HZ),
                      "-c:a", "pcm_s16le", "-f", "s16le", "pipe:1")
        ref = stereo(decoded)
        stop = CUT if path == edited else LENGTH + shift
        require(stop <= len(ref[0]) <= stop + 2048, (path, len(ref[0]), stop))
        # Pin FFmpeg itself to the source clock, including the unedited AAC delay.
        for c, wave_channel in enumerate(stereo(original)):
            compare(wave_channel[2048:2048+WIDTH], ref[c], 2048+shift, 1, .16, (path, "FFmpeg", c))
        if path == source:
            require(decoded == original, "WAV reference changed")
        for trim in (0, 2*HZ, 5*HZ//2):
            # The last trim crosses the engine's two-second seek threshold.
            frames = END - trim
            clip = dict(path=path.name, trim=trim/HZ, duration=frames/HZ)
            doc = dict(version=1, duration=frames/HZ, entities=[], audio=[clip])
            scene = root / "input.meridian"
            scene.write_text(json.dumps(doc), encoding="utf-8")
            output = root / f"{path.stem}-{trim}.wav"
            report = json.loads(run(cli, "mix", scene, "--out", output))
            require(report["ok"] is True and report["audioClips"] == 1 and report["audioFrames"] == frames
                    and report["sampleRate"] == HZ and report["channels"] == 2
                    and Path(report["output"]) == output and report["bytes"] == output.stat().st_size, report)
            with wave.open(str(output), "rb") as reader:
                require(reader.getparams()[:5] == (2, 2, HZ, frames, "NONE"), reader.getparams())
                pcm = reader.readframes(frames + 1)
            require(len(pcm) == frames*4, ("Short mix", path, trim))
            if path == source:
                require(pcm == original[trim*4:] + bytes(4*(END-LENGTH)), ("WAV shifted", trim))

            lags, errors, tail = [], [], 0
            for c, actual in enumerate(stereo(pcm)):
                for cue in CUES:
                    lo, hi = max(trim+4, cue+shift), min(stop, cue+shift+WIDTH)
                    if hi-lo < 128:
                        continue
                    lag, error = compare(ref[c][lo:hi], actual, lo-trim, 1 if rate != HZ else 0,
                                         .09 if rate != HZ else .035, (path.name, trim, c, cue))
                    lags.append(lag)
                    errors.append(error)
                # Raw AAC can contain a final partial packet. Linux libav may
                # also return decoded packet padding on ordinary edited tracks.
                tail = max(tail, max(map(abs, actual[stop-trim:])))
                after = stop
                if shift > 0 or (os.name != "nt" and path != edited):
                    after = len(ref[c])
                require(not any(actual[after-trim:]), (path.name, trim, c, "PCM past end", after))
                if path == edited:
                    require(abs(actual[stop-trim-1]) > 4000, (path.name, trim, c, "Early cutoff"))
            print(f"{path.name}, trim {trim}, {len(lags)} cues, max |lag| {max(lags)} pairs, "
                  f"max relative RMS {max(errors):.5f}, peak after content {tail}", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    parser.add_argument("--v1", action="store_true", help="Also test a v1 edit with a nondefault offset and live cut")
    args = parser.parse_args()
    binary = shutil.which("ffmpeg")
    require(binary, "FFmpeg with AAC encoding is required on PATH")
    with tempfile.TemporaryDirectory(prefix="Meridian AAC ") as folder:
        check(args.cli.resolve(strict=True), Path(binary).resolve(strict=True), Path(folder).resolve(), args.v1)
