"""Test final stereo PCM before AAC using meridian-cli mix, or inspect three saved WAV files."""
import argparse
from array import array
import json
import math
import os
from pathlib import Path
import random
import subprocess
import sys
import tempfile
import wave


RATE, N, PEAK = 48000, 21120, 16000
CASES = ("dry", "fade", "hard")


def require(ok, message):
    if not ok:
        raise AssertionError(message)


def signal(seed, rate, start, count):
    # Independent channels of smoothly interpolated, balanced random sign pairs.
    rng = random.Random(seed)
    knots = [v for _ in range(2401) for v in rng.sample([PEAK, -PEAK], 2)]
    out = array("h")
    for tick in range(start, start + count):
        k, sub = divmod(tick*1600, rate)
        u = sub/rate
        out.append(round(knots[k] + (knots[k+1] - knots[k])*u*u*(3 - 2*u)))
    return out


def generate(root, end):
    for path, seed, hz, seconds in (("long.wav", 451, 44100, 3), ("short.wav", 173, RATE, 1)):
        n = hz*seconds
        data = array("h", [0]) * (2*n)
        for c in (0, 1):
            data[c::2] = signal(seed+c, hz, 0, n)
        if sys.byteorder != "little":
            data.byteswap()
        with wave.open(str(root/path), "wb") as out:
            out.setparams((2, 2, hz, 0, "NONE", "PCM"))
            out.writeframes(data.tobytes())
    for case in CASES:
        first = dict(path="long.wav", start=0, trim=109501/RATE, duration=.44, gain=.75)
        second = dict(path="short.wav", start=(end-N)/RATE, trim=7447/RATE, duration=.44, gain=.625)
        if case != "dry":
            first.update(fadeIn=.13, fadeOut=.16, balance=1 if case == "hard" else .375)
            second.update(fadeIn=.1, fadeOut=.11, balance=-1 if case == "hard" else -.625)
        tracks = [first, second]
        if end != RATE:
            tracks.append(dict(path="short.wav", start=end/RATE, trim=0, duration=.125, gain=1))
        doc = dict(version=1, duration=end/RATE, entities=[dict(id=1)], audio=tracks)
        (root/f"{case}.meridian").write_text(json.dumps(doc), encoding="utf-8")


def export(cli, scenes, root, end):
    for case in CASES:
        dest = root/f"{case}.wav"
        cmd = [cli, "mix", scenes/f"{case}.meridian", "--out", dest]
        p = subprocess.run(cmd, capture_output=True, timeout=90, stdin=subprocess.DEVNULL,
                           creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        require(p.returncode == 0, (case, p.returncode, p.stderr[-1024:]))
        report = json.loads(p.stdout)
        require(report["ok"] is True and Path(report["output"]).resolve() == dest.resolve()
                and report["bytes"] == dest.stat().st_size and report["sampleRate"] == RATE
                and report["channels"] == 2 and report["audioFrames"] == end
                and report["audioClips"] == (2 if end == RATE else 3), report)


def read(path, end):
    with wave.open(str(path), "rb") as file:
        require((file.getframerate(), file.getnchannels(), file.getsampwidth(), file.getnframes(),
                 file.getcomptype()) == (RATE, 2, 2, end, "NONE"), (path, file.getparams()))
        raw = file.readframes(end+1)
    require(len(raw) == 4*end, (path, "truncated PCM"))
    data = array("h", raw)
    if sys.byteorder != "little":
        data.byteswap()
    return data[::2], data[1::2]


def inspect(root, end):
    dry, fade, hard = [read(root/f"{case}.wav", end) for case in CASES]
    for case, output in zip(CASES, (dry, fade, hard)):
        for ch in output:
            require(not any(ch[N:end-N]), f"{case} signal in gap")
    # Physical factors from the requested gain and independently balanced channels.
    inputs = [(451, 109501, 0, 6240, 7680, .75, (.625, 1), (0, 1)),
              (173, 7447, end-N, 4800, 5280, .625, (1, .375), (1, 0))]
    for index, (seed, trim, start, rise, fall, gain, partial, full) in enumerate(inputs):
        for c in (0, 1):
            label = f"clip {index+1} {'LR'[c]}"
            raw = signal(seed+c, RATE, trim, N)
            control = dry[c][start:start+N]
            # Bound resampling error separately. No onset alignment or clipping of edge windows.
            max_gain, max_rms, max_delta = 0., 0., 0.
            for i in range(0, N, 480):
                x, y = raw[i:i+480], control[i:i+480]
                power = sum(a*a for a in x)
                slope = sum(a*b for a, b in zip(x, y))/power
                rms = math.sqrt(sum((gain*a-b)**2 for a, b in zip(x, y))/power)
                max_gain = max(max_gain, abs(slope-gain))
                max_rms = max(max_rms, rms)
                require(abs(slope-gain) < .045 and rms < .12, (label, "dry window", i, slope, rms))
            for i, d in enumerate(control):
                if index == 1:
                    require(abs(d - gain*raw[i]) <= .5, (label, "dry 48 kHz", i))
                weight = min(1., i/rise, (N-1-i)/fall)
                for case, output, balance in (("fade", fade, partial[c]), ("hard", hard, full[c])):
                    q = balance*weight
                    v = output[c][start+i]
                    # If d and v share one decoded source sample, the two PCM16 roundings
                    # contribute at most .5*q and .5 respectively. Binary32 conversion
                    # below 32768 adds at most 2^-10. Both dry gains are exact dyadics.
                    error = abs(v - d*q)
                    max_delta = max(max_delta, error)
                    require(error <= .5*(1+q) + .0011, (label, case, i, d, v, q, error))
                    if index == 1:
                        require(abs(v - gain*raw[i]*q) <= .5011, (label, case, "48 kHz reference", i))
                    if q == 0:
                        require(v == 0, (label, case, "nonzero muted or endpoint sample", i))
            print(f"{label} dry gain error {max_gain:.6f}, normalized RMS {max_rms:.6f}, "
                  f"maximum envelope deviation {max_delta:.6f} PCM units")
    print(f"Verified dry, fade and hard stereo mixes of {end} pairs each before encoding.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--read", type=Path, help="Directory containing dry.wav, fade.wav and hard.wav")
    mode.add_argument("--cli", type=Path, help="Run this native mix command using synthetic inputs")
    parser.add_argument("--scenes", type=Path, help="Use existing edge fixture scenes with --cli")
    parser.add_argument("--padding", action="store_true", help="Use the 46500-pair scene with a late guard")
    args = parser.parse_args()
    end = 46500 if args.padding else RATE
    if args.read:
        if args.scenes:
            parser.error("--scenes applies only to --cli")
        inspect(args.read, end)
        return
    with tempfile.TemporaryDirectory(prefix="Meridian PCM ") as tmp:
        root = Path(tmp).resolve()
        if not args.scenes:
            generate(root, end)
        export(args.cli.resolve(strict=True), args.scenes.resolve() if args.scenes else root, root, end)
        inspect(root, end)


if __name__ == "__main__":
    main()
