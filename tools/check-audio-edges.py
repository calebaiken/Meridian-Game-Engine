"""Measure clip edges and independent stereo gain in actual MP4 exports, or test the analyzer alone."""

import argparse
from array import array
from dataclasses import dataclass
from fractions import Fraction
import json
import math
import os
from pathlib import Path
import random
import shutil
import subprocess
import sys
import tempfile
import wave


HZ, FPS, N, WINDOW = 48000, 17, 21120, 480  # 440 ms divided into 44 equal 10 ms windows
AMP, KNOTS = 16000, 1600
CASES = ("dry", "fade", "hard")


@dataclass(frozen=True)
class Source:
    path: str
    rate: int
    seed: int
    start: int
    trim: int
    rise: int
    fall: int
    gain: float
    balance: float

    def clip(self, case):
        result = dict(path=self.path, start=self.start/HZ, trim=self.trim/HZ, duration=N/HZ, gain=self.gain)
        if case != "dry":
            result.update(fadeIn=self.rise/HZ, fadeOut=self.fall/HZ,
                          balance=self.balance if case == "fade" else math.copysign(1, self.balance))
        return result


# Authored gains solved independently. The two channels carry different signed sequences.
GAINS = {"dry": ((.75, .75), (.625, .625)),
         "fade": ((.46875, .75), (.625, .234375)),
         "hard": ((0, .75), (.625, 0))}


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def signal(seed, rate, start, count):
    # Smooth random sign changes on a shared time axis. Evaluate at the file rate for
    # PCM input and independently at the 48 kHz mixer rate for the waveform reference.
    rng = random.Random(seed)
    # Each pair has zero sum. Avoid long runs of DC in the unshaped calibration export.
    knots = [v for _ in range(3*KNOTS//2 + 1) for v in rng.sample([AMP, -AMP], 2)]
    out = array("h")
    for i in range(start, start + count):
        k, sub = divmod(i*KNOTS, rate)
        x = sub/rate
        out.append(round(knots[k] + (knots[k+1] - knots[k])*x*x*(3 - 2*x)))
    return out


def run(*args):
    proc = subprocess.run(args, stdin=subprocess.DEVNULL, capture_output=True, timeout=90,
                          env=dict(os.environ, DXVK_LOG_LEVEL="error", DXVK_LOG_PATH="none"),
                          creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    if proc.returncode:
        raise RuntimeError(f"{Path(args[0]).name} failed {proc.returncode} {proc.stderr[-1024:]!r}")
    return proc.stdout


def write_source(root, src, ff):
    path = root / src.path
    wav = path.with_suffix(".wav")
    count = src.rate*(3 if src.trim > 2*HZ else 1)
    pcm = array("h", [0])*(2*count)
    for c in (0, 1):
        pcm[c::2] = signal(src.seed + c, src.rate, 0, count)
    if sys.byteorder != "little":
        pcm.byteswap()
    with wave.open(str(wav), "wb") as file:
        file.setparams((2, 2, src.rate, 0, "NONE", "PCM"))
        file.writeframes(pcm.tobytes())
    if path != wav:
        run(*ff, "-threads", "1", "-i", wav, "-c:a", "flac", "-threads", "1", path)


def engine_movie(cli, sources, end, case, movie):
    clips = [s.clip(case) for s in sources]
    if end < HZ:
        # This source starts exactly at the exclusive timeline boundary.
        clips.append(dict(path=sources[1].path, start=end/HZ, trim=0, duration=.125, gain=1))
    scene = movie.with_suffix(".meridian")
    scene.write_text(json.dumps(dict(version=1, duration=end/HZ, audio=clips,
                                     environment=dict(shadows=False), entities=[dict(id=1)])), "utf-8")
    result = json.loads(run(cli, "movie", scene, "--warp", "--width", "320", "--height", "180",
                            "--fps", str(FPS), "--out", movie))
    require(result["ok"] and result["audioClips"] == len(clips) and result["frames"] == FPS
            and result["audioFrames"] == HZ
            and result["bytes"] == movie.stat().st_size, result)


def reference_movie(ff, sources, case, movie):
    # A different mixer for analyzer qualification. It intentionally receives only in-scene sources.
    args = [*ff, "-threads", "1", "-f", "lavfi", "-i", f"color=s=320x180:r={FPS}:d=1"]
    graph = []
    for i, src in enumerate(sources):
        args += ["-threads", "1", "-i", movie.parent / src.path]
        ops = [f"[{i+1}:a]aresample={HZ}", f"atrim=start_sample={src.trim}:end_sample={src.trim+N}",
               "asetpts=PTS-STARTPTS"]
        if case != "dry":
            ops += [f"afade=t=in:ss=0:ns={src.rise}", f"afade=t=out:ss={N-1-src.fall}:ns={src.fall}"]
        left, right = GAINS[case][i]
        ops += [f"pan=stereo|c0={left}*c0|c1={right}*c1", f"adelay={src.start}S:all=1[x{i}]"]
        graph.append(",".join(ops))
    graph.append(f"[x0][x1]amix=inputs=2:normalize=0,apad=whole_len={HZ}[a]")
    run(*args, "-filter_complex", ";".join(graph), "-map", "0:v", "-map", "[a]",
        "-c:v", "libx264", "-preset", "ultrafast", "-threads:v", "1",
        "-c:a", "aac", "-b:a", "160k", "-threads:a", "1", movie)


def decode(ff, probe, movie):
    streams = json.loads(run(probe, "-v", "error", "-cpucount", "1", "-threads", "1",
                             "-show_entries", "stream=codec_name,sample_rate,channels,nb_frames,start_time",
                             "-of", "json", movie))["streams"]
    codecs = {s["codec_name"]: s for s in streams}
    require(len(streams) == 2 and set(codecs) == {"h264", "aac"}, streams)
    require(int(codecs["h264"]["nb_frames"]) == FPS and codecs["aac"]["channels"] == 2
            and int(codecs["aac"]["sample_rate"]) == HZ, streams)
    require(all(abs(Fraction(s["start_time"])) <= Fraction(1, 1000) for s in streams), streams)
    raw = run(*ff, "-xerror", "-threads", "1", "-i", movie, "-map", "0:a:0",
              "-threads", "1", "-f", "s16le", "pipe:1")
    require(len(raw) % 4 == 0 and HZ <= len(raw)//4 <= HZ + 2048, f"Bad AAC length {len(raw)}")
    pcm = array("h", raw)
    if sys.byteorder != "little":
        pcm.byteswap()
    return pcm[::2], pcm[1::2]


def rms(samples):
    return math.sqrt(sum(x*x for x in samples)/len(samples))


def inspect(pcm, sources, end, case):
    worst, edge_ms, leak, residual = 0., 0., 0., 0.
    lags = []
    for i, src in enumerate(sources):
        for c, channel in enumerate(pcm):
            y = channel[src.start:src.start + N]
            target = GAINS[case][i][c]
            label = f"{case} {src.path} {'LR'[c]}"
            if target == 0:
                leak = max(leak, rms(y)/AMP)
                require(leak < .004 and max(map(abs, y)) < .04*AMP, f"{label} muted channel leaked")
                continue
            x = signal(src.seed + c, HZ, src.trim - 64, N + 128)
            # Search a plateau in both sources. Apply the lag to the source waveform only.
            # Fade boundaries, MP4 timestamps and output indices stay at authored times.
            plateau = range(7200, 12600, 4)
            lag = max(range(-64, 65), key=lambda d: sum(y[j]*x[64+j-d] for j in plateau))
            require(abs(lag) <= 48, f"{label} source displacement {lag} samples")
            lags.append(lag)
            rise, fall = [], []
            for n in range(0, N, WINDOW):
                # Only the dry control has an abrupt full-level step. AAC may spread
                # that discontinuity. Use its interior for level calibration, while
                # testing the entire timeline of both shaped exports.
                if case == "dry" and (n < 1024 or n + WINDOW > N - 1024):
                    continue
                dot, power, moment, error = 0., 0., 0., 0.
                for j in range(n, n + WINDOW):
                    v = x[64+j-lag]
                    w = 1 if case == "dry" else min(1., j/src.rise, (N-1-j)/src.fall)
                    power += v*v
                    dot += v*y[j]
                    moment += v*v*w
                    error += (y[j] - target*w*v)**2
                delta = (dot - target*moment)/power
                worst = max(worst, abs(delta))
                local = math.sqrt(error/power)
                residual = max(residual, local)
                require(abs(delta) < .045 and local < .12, f"{label} window {n} gain {delta} residual {local}")
                if case == "dry":
                    continue
                if n in (0, N-WINDOW):
                    require(abs(delta) < .014*target, f"{label} edge window {n} gain {delta}")
                if n + WINDOW <= src.rise:
                    rise.append(delta*src.rise/target)
                if n >= N-src.fall:
                    fall.append(delta*src.fall/target)
            if case != "dry":
                for errors in (rise, fall):
                    # Equivalent displacement of the measured ramp at its authored slope.
                    ms = abs(sum(errors)/len(errors))*1000/HZ
                    edge_ms = max(edge_ms, ms)
                    require(ms < 2, f"{label} ramp bias {ms} ms")
                for samples in (y[:120], y[-120:]):
                    require(max(map(abs, samples)) < .065*AMP*target, f"{label} abrupt edge")
    if case != "dry":
        for channel in pcm:
            for samples in (channel[N:sources[1].start], channel[end:]):
                if samples:
                    require(rms(samples) < .004*AMP and max(map(abs, samples)) < .04*AMP,
                            f"{case} audible signal in gap or padding")
    return (f"{case} lag samples {lags}, max gain error {worst:.5f}, residual {residual:.5f}, "
            f"ramp bias {edge_ms:.3f} ms, muted RMS/peak input {leak:.6f}")


def negative_controls(pcm, sources, end, case):
    # Inject faults after decode to verify that the gates actually reject each failure.
    faults = []
    if case == "fade":
        faults = [("lost fade start", 0, 0, array("h", [0])*WINDOW),
                  ("lost fade end", 1, end-WINDOW, array("h", [0])*WINDOW),
                  ("channel substitution", 1, 8000, pcm[0][8000:8480]),
                  ("interior dropout", 0, 9600, array("h", [0])*WINDOW)]
        if end < HZ:
            faults.append(("audio beyond scene", 0, end, array("h", [AMP])*WINDOW))
    elif case == "hard":
        faults = [("left leak", 0, 9000, pcm[1][9000:9480]),
                  ("right leak", 1, end-9000, pcm[0][end-9000:end-8520])]
    for name, c, pos, bad in faults:
        altered = [v[:] for v in pcm]
        altered[c][pos:pos+len(bad)] = bad
        try:
            inspect(altered, sources, end, case)
        except AssertionError:
            print(f"Rejected {name} on channel {'LR'[c]} at sample {pos}")
            continue
        raise AssertionError(f"Analyzer accepted {name} at {pos} on channel {c}")
    return len(faults)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--cli", type=Path, help="Export fixtures using this Meridian executable")
    mode.add_argument("--self-test", action="store_true", help="Exercise only the analyzer using FFmpeg")
    parser.add_argument("--bin", type=Path, help="FFmpeg and FFprobe directory, otherwise use PATH")
    parser.add_argument("--flac", action="store_true", help="Use lossless FLAC for the 44.1 kHz input")
    parser.add_argument("--padding", action="store_true", help="End the scene before its final frame ends")
    opts = parser.parse_args()
    folder = str(opts.bin.resolve(strict=True)) if opts.bin else None
    exe, probe = (shutil.which(name, path=folder) for name in ("ffmpeg", "ffprobe"))
    require(exe and probe, "Supply FFmpeg and FFprobe")
    ff = [exe, "-v", "error", "-nostdin", "-n", "-cpucount", "1",
          "-filter_threads", "1", "-filter_complex_threads", "1"]
    cli = opts.cli.resolve(strict=True) if opts.cli else None
    end = 46500 if opts.padding else HZ
    sources = [Source("long.flac" if opts.flac else "long.wav", 44100, 451, 0, 109501, 6240, 7680, .75, .375),
               Source("short.wav", 48000, 173, end-N, 7447, 4800, 5280, .625, -.625)]
    print("Meridian movie export" if cli else "FFmpeg analyzer self-test only, no Meridian execution")
    print(f"{sources[0].path} and short.wav, exclusive scene frame {end}")
    count = 0
    with tempfile.TemporaryDirectory(prefix="audio edges ") as tmp:
        root = Path(tmp)
        for src in sources:
            write_source(root, src, ff)
        for case in CASES:
            movie = root / (case + ".mp4")
            if cli:
                engine_movie(cli, sources, end, case, movie)
            else:
                reference_movie(ff, sources, case, movie)
            pcm = decode(ff, probe, movie)
            print(inspect(pcm, sources, end, case))
            if opts.self_test:
                count += negative_controls(pcm, sources, end, case)
    if opts.self_test:
        expected = 7 if opts.padding else 6
        require(count == expected, "Wrong number of injected faults")
        print(f"Analyzer rejected {count}/{expected} injected faults")


if __name__ == "__main__":
    main()
