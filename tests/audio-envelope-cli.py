"""Check authored audio envelopes and the exact offline WAV mix. Add --render for the MP4 test."""
import argparse
from array import array
from fractions import Fraction
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import wave


HZ, FPS, WIDTH, HEIGHT = 48_000, 29, 320, 180
DEFAULT = dict(fadeIn=0, fadeOut=0, balance=0)
SOURCES = [dict(path="A \u0394.wav", start=.0625, trim=.125, duration=.75, gain=.75),
           dict(path="B \u03b2.wav", start=.3125, trim=.0625, duration=.625, gain=.5)]
ENVELOPES = [dict(fadeIn=.625, fadeOut=.5, balance=.5),
             dict(fadeIn=.125, fadeOut=.1875, balance=-.625)]
# Absolute marker centers in milliseconds. At 568 ms both clips must contribute.
MARKS = [(138, 251, 396, 470, 568, 694, 768), (355, 427, 516, 568, 648, 730, 826, 895)]
CENTERS = sorted(set(MARKS[0] + MARKS[1]))
PEAKS = [(18432, -12288), (12288, -18432)]
# Independent clip clocks in frames, dry gain and left/right balance factors.
MIX = ((3000, 36000, 30000, 24000, .75, (.5, 1)),
       (15000, 30000, 6000, 9000, .5, (1, .375)))
# AAC can change the stereo ratio of simultaneous opposite-polarity peaks.
# Move only the right pulses in the movie probe, keeping both tracks aligned.
RIGHT_DELAY = 16 * 48
# A single bipolar triangular pulse. No DC component. Half-width 4 ms.
HALF = 192
PULSE = [(96 - abs(i - 96)) / 96 for i in range(HALF)]
PULSE += [-v for v in PULSE]
POWER = sum(v*v for v in PULSE)


def require(ok, reason):
    if not ok:
        raise AssertionError(reason)


def fixture(root, delay=0):
    for clip, centers, peaks in zip(SOURCES, MARKS, PEAKS):
        pcm = array("h", [0]) * (2 * HZ)
        trim, start, length = (round(clip[key] * HZ) for key in ("trim", "start", "duration"))
        local = [ms * 48 - start for ms in centers]
        # Early and late guards should both be excluded by trim and duration.
        for n in [-2048, *local, length + 1536]:
            for j, level in enumerate(PULSE):
                for channel, peak in enumerate(peaks):
                    pcm[2 * (trim + n - HALF + j + channel*delay) + channel] = round(peak * level)
        if sys.byteorder != "little":
            pcm.byteswap()
        with wave.open(str(root / clip["path"]), "wb") as out:
            out.setparams((2, 2, HZ, 0, "NONE", "PCM"))
            out.writeframes(pcm.tobytes())


def scene(audio):
    # The moving bar is a visual clock independent of both audio clips.
    keys = [dict(time=t, position=[4*t - 2, 0, 0], size=[.2, 1, 1]) for t in (0, 1)]
    return dict(version=1, duration=1, style="clean", audio=audio,
                camera=dict(view="topDown", position=[0, 0, -12], span=4),
                environment=dict(shadows=False, background=[0, 0, 0]),
                materials=[dict(id=1, unlit=True)],
                entities=[dict(id=1, color=[1, 1, 1], material=1, keys=keys),
                          dict(id=2, color=[0, 0, 0], material=1, position=[0, -2, 0], size=[12, 1, 8])])


def run(args, root, env, reject=False):
    p = subprocess.run(args, cwd=root, env=env, stdin=subprocess.DEVNULL, capture_output=True,
                       creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0), timeout=90)
    require(p.returncode == int(reject) and not (p.stdout if reject else p.stderr),
            (args, p.returncode, p.stderr[-768:]))
    return p.stderr if reject else p.stdout


def check(cli, root, render, correlated=False):
    env = dict(os.environ, DXVK_LOG_LEVEL="error", DXVK_LOG_PATH="none", SDL_AUDIODRIVER="unavailable")
    if not render:
        for key in ("DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY", "XDG_RUNTIME_DIR"):
            env.pop(key, None)
        env["SDL_VIDEODRIVER"] = "unavailable"
    calls = 0
    delay = RIGHT_DELAY if render and not correlated else 0
    fixture(root, delay)

    def write(name, doc):
        (root / name).write_text(json.dumps(doc, allow_nan=False), encoding="utf-8")
        return name

    def inventory():
        return {p.name: (p.stat().st_mtime_ns, p.read_bytes()) for p in root.iterdir()}

    def invoke(*words, out=None, reject=False):
        nonlocal calls
        before = inventory()
        args = [cli, *map(str, words)]
        if out:
            args.extend(("--out", root / out))
        result = json.loads(run(args, root, env, reject))
        calls += 1
        after = inventory()
        if reject:
            require(result["ok"] is False and isinstance(result["error"], str) and result["error"].strip(),
                    (words, result))
        elif out:
            require(result["ok"] is True and Path(result["output"]) == root / out and
                    out in after and out not in before and after[out][1], (words, result))
            del after[out]
        elif words[0] == "patch":
            require(result["version"] == 1, result)
        else:
            require(result["ok"] is True, result)
        require(before == after, f"Unexpected file change after {words}")
        return result

    legacy = write("control.meridian", scene(SOURCES))
    enabled = [dict(clip, **values) for clip, values in zip(SOURCES, ENVELOPES)]
    if render:
        print(f"Movie marker delay on right channel: {delay} frames", flush=True)
        results = []
        for source, name in ((legacy, "control.mp4"), (write("mix.meridian", scene(enabled)), "mix.mp4")):
            report = invoke("movie", source, "--warp", "--width", WIDTH, "--height", HEIGHT,
                            "--fps", FPS, out=name)
            require(report["software"] is True and report["frames"] == report["fps"] == FPS and
                    report["audioClips"] == 2 and report["audioFrames"] == HZ and
                    report["bytes"] == (root / name).stat().st_size, report)
            results.append(measure(root / name, env, name == "mix.mp4", delay))
        compare(*results, delay=delay)
        invoke("movie", legacy, "--warp", "--width", WIDTH, "--height", HEIGHT, out="mix.mp4", reject=True)
        return

    spec = invoke("schema")["audioEnvelope"]
    require(type(spec["sampleRate"]) is int and spec["sampleRate"] == HZ and
            spec["curve"] == "linear" and spec["overlap"] == "minimum" and
            spec["balance"] == [-1, 1] and all(type(v) in (int, float) for v in spec["balance"]), spec)

    def verify(doc, expected):
        require(len(doc["audio"]) == len(expected), doc["audio"])
        for actual, clip in zip(doc["audio"], expected):
            require(Path(actual["path"]).name == clip["path"], actual)
            for key, value in {**DEFAULT, **clip}.items():
                if key != "path":
                    require(type(actual[key]) in (int, float) and actual[key] == value, (key, actual, value))

    verify(invoke("inspect", legacy)["scene"], SOURCES)
    invoke("step", legacy, 0, out="old.meridian")
    original = json.loads((root / "old.meridian").read_bytes())
    require(all(DEFAULT.keys().isdisjoint(clip) for clip in original["audio"]), original["audio"])
    edits = [dict(op="test", path="/audio/0/duration", value=.75),
             dict(op="test", path="/audio/1/balance", value=0)]
    edits += [dict(op="replace", path=f"/audio/{i}/{key}", value=value)
              for i, settings in enumerate(ENVELOPES) for key, value in settings.items()]
    patch = write("fade.json", edits)
    preview = invoke("patch", legacy, patch)
    verify(preview, enabled)
    saved = "Mix \u0394.meridian"
    require(invoke("patch", legacy, patch, out=saved)["audioClips"] == 2, "Lost audio clips")
    require(invoke("inspect", saved)["scene"] == preview, "Mismatch after saving")
    verify(json.loads((root / saved).read_bytes()), enabled)
    invoke("patch", legacy, patch, out=saved, reject=True)
    invoke("patch", saved, patch, out="stale.meridian", reject=True)
    remove = [dict(op="remove", path=f"/audio/{i}/{key}") for i in (0, 1) for key in DEFAULT]
    invoke("patch", saved, write("reset.json", remove), out="reset.meridian")
    require(json.loads((root / "reset.meridian").read_bytes()) == original, "Legacy format did not return")

    bounds = [dict(SOURCES[0], fadeIn=.75, fadeOut=.75, balance=-1),
              dict(SOURCES[1], balance=1), dict(SOURCES[0], fadeOut=.125)]
    test = write("bounds.meridian", scene(bounds))
    invoke("step", test, 0, out="limits.meridian")
    verify(invoke("inspect", "limits.meridian")["scene"], bounds)
    first, second, third = json.loads((root / "limits.meridian").read_bytes())["audio"]
    require(first["balance"] == -1 and "fadeIn" not in second and "fadeOut" not in second and
            "balance" not in third and "fadeIn" not in third, "Defaults leaked into a partially edited clip")

    # These near-boundary doubles would be accepted after conversion to binary32.
    invalid = [dict(fade=.1)]
    for key in DEFAULT:
        outside = (-1.00000001, 1.00000001) if key == "balance" else (-1e-50, .75000001)
        invalid.extend({key: value} for value in (True, None, ".5", [], {}, *outside))
    for i, values in enumerate(invalid):
        bad = scene([dict(SOURCES[0], **values)])
        invoke("validate", write(f"invalid-{i}.meridian", bad), reject=True)
    for key, value in (("duration", .5), ("fadeOut", .75000001), ("balance", -1.00000001)):
        change = [dict(op="replace", path="/audio/0/" + key, value=value)]
        invoke("patch", saved, write("invalid.json", change), out="bad.meridian", reject=True)
    check_wav(root, invoke, write, legacy, saved, enabled)
    print(f"{calls} headless CLI calls passed for authored envelopes, compact saves and exact stereo mixes.")


def reference(shaped):
    # Each signed contribution and each sum passes through binary32. Round
    # to nearest even once at the PCM16 boundary. No fixture peak clips.
    total = array("f", [0]) * (2 * HZ)
    for i, (start, length, rise, fall, gain, lr) in enumerate(MIX):
        for ms in MARKS[i]:
            for j, p in enumerate(PULSE):
                frame = 48*ms - HALF + j
                n = frame - start
                ramp = min(1, n/rise, (length-1-n)/fall)
                for c in (0, 1):
                    value = round(PEAKS[i][c] * p) * gain
                    if shaped:
                        value *= lr[c] * ramp
                    total[2*frame+c] += struct.unpack("<f", struct.pack("<f", value))[0]
    return array("h", (round(v) for v in total))


def check_wav(root, invoke, write, legacy, saved, enabled):
    def mix(source, name, expected, clips=2):
        report = invoke("mix", source, out=name)
        path = root / name
        frames = len(expected) // 2
        info = dict(audioClips=clips, audioFrames=frames, sampleRate=HZ, channels=2, bytes=path.stat().st_size)
        require(all(type(report[k]) is int and report[k] == v for k, v in info.items()), report)
        with wave.open(str(path), "rb") as stream:
            require(stream.getparams()[:5] == (2, 2, HZ, frames, "NONE"), stream.getparams())
            samples = array("h", stream.readframes(frames + 1))
        if sys.byteorder != "little":
            samples.byteswap()
        require(len(samples) == 2*frames, (name, len(samples), frames))
        if samples != expected:
            index = next(i for i, (v, w) in enumerate(zip(samples, expected)) if v != w)
            raise AssertionError((name, "frame/channel", divmod(index, 2), samples[index], expected[index]))
        return samples

    dry = mix(legacy, "control.wav", reference(False))
    wet = mix(saved, "Mix \u0394.wav", reference(True))
    compare((len(dry), fit(dry, False)), (len(wet), fit(wet, True)))

    # A halfway boundary inside the shared pulse rounds up. Neither clip's
    # fade should be rescaled to fit the shorter scene.
    stop = 27188  # 145/256 s * 48000 = 27187.5
    require(all(wet[2*stop-2:2*stop+2]), "Expected both channels on both sides of the cut")
    short = dict(version=1, duration=145/256, entities=[], audio=enabled)
    mix(write("cut.meridian", short), "cut.wav", wet[:2*stop])
    # The even lower neighbor here distinguishes half-up from ties-to-even.
    late = dict(short, duration=91/256, audio=[dict(enabled[0], start=.75)])
    silence = 17063  # 91/256 s * 48000 = 17062.5
    mix(write("late.meridian", late), "late.wav", array("h", [0]) * (2*silence), clips=1)
    invoke("mix", write("empty.meridian", dict(short, audio=[])), out="empty.wav", reject=True)
    absent = dict(short, audio=[enabled[0], dict(enabled[1], path="absent.wav")])
    invoke("mix", write("absent.meridian", absent), out="absent-mix.wav", reject=True)
    invoke("mix", saved, reject=True)
    invoke("mix", saved, "--fps", FPS, out="rate.wav", reject=True)
    invoke("mix", saved, "--out", "one.wav", out="two.wav", reject=True)
    for name in ("wrong.mp4", "control.wav", SOURCES[0]["path"]):
        invoke("mix", saved, out=name, reject=True)
    print(f"PCM16 exact on 2 x {HZ} stereo pairs, {stop}-pair cut and {silence} silent pairs.")


def expected(ms, channel, shaped, delay=0):
    # Independent sample counts and channel factors, including the shared pulse.
    value = 0
    for i, (start, count, rise, fall, gain, lr) in enumerate(MIX):
        if ms not in MARKS[i]:
            continue
        n = 48 * ms + channel*delay - start - HALF
        level = 1
        if shaped:
            level = lr[channel] * sum(p*p * min(1, (n+j)/rise, (count-1-n-j)/fall)
                                      for j, p in enumerate(PULSE)) / POWER
        value += PEAKS[i][channel] * gain * level
    return value


def fit(samples, shaped, delay=0):
    # Signed matched filter. AAC can distort pulse edges, so measure level over all 384 samples.
    values = {}
    for c in (0, 1):
        channel = samples[c::2]
        silent = bytearray([1]) * len(channel)
        for t in CENTERS:
            center = 48*t + c*delay
            silent[center-480:center+480] = bytes(960)
        outside = max(abs(v) for v, gap in zip(channel, silent) if gap)
        require(outside < 450, f"Unexpected channel {c} peak outside markers: {outside}")
        for t in CENTERS:
            amplitude = expected(t, c, shaped, delay)

            def score(lag):
                first = 48*t + c*delay - HALF + lag
                return sum(x*p for x, p in zip(channel[first:first+len(PULSE)], PULSE)) / POWER

            lag = max(range(-64, 65), key=lambda shift: score(shift) / amplitude)
            level = score(lag)
            require(abs(lag) <= 48, (t, c, "late or early", lag))
            require(abs(level - amplitude) <= .04 * abs(amplitude) + 20, (t, c, level, amplitude))
            values[t, c] = (lag, level)
    lags = [lag for lag, _ in values.values()]
    require(max(lags) - min(lags) <= 12, "Pulse spacing or left/right timing drifted")
    return values


def measure(path, env, shaped, delay=0):
    def tool(*args):
        return run(args, path.parent, env)

    entries = ("stream=index,codec_name,time_base,sample_rate,channels,width,height:"
               "packet=stream_index,pts,duration:packet_side_data=side_data_type,skip_samples")
    data = json.loads(tool("ffprobe", "-v", "error", "-show_entries", entries, "-of", "json", path))
    streams = {s["codec_name"]: s for s in data["streams"]}
    require(len(data["streams"]) == 2 and set(streams) == {"aac", "h264"}, streams)
    audio, video = streams["aac"], streams["h264"]
    require((int(audio["sample_rate"]), audio["channels"]) == (HZ, 2), audio)
    require((video["width"], video["height"]) == (WIDTH, HEIGHT), video)

    def clock(stream):
        unit = Fraction(stream["time_base"])
        return [(p["pts"] * unit, p["duration"] * unit)
                for p in data["packets"] if p["stream_index"] == stream["index"]]

    a, v = clock(audio), clock(video)
    require(len(v) == FPS and 47 <= len(a) <= 49, (len(v), len(a)))
    first = next(p for p in data["packets"] if p["stream_index"] == audio["index"])
    # Decoder priming applies to both channels. The authored right marker
    # offset stays independent after decoding.
    skip = sum(int(s.get("skip_samples", 0)) for s in first.get("side_data_list", [])
               if s.get("side_data_type") == "Skip Samples")
    require(skip in (0, 1024, 2048), skip)
    require(all(abs(t - Fraction(i*1024 - skip, HZ)) <= Fraction(1, 10000)
                for i, (t, _) in enumerate(a)), "Unexpected AAC timeline")
    require(all(abs(t - Fraction(i, FPS)) <= Fraction(1, 10000)
                for i, (t, _) in enumerate(v)), "Unexpected video timeline")

    cmd = ["ffmpeg", "-nostdin", "-v", "error", "-threads", "1", "-filter_threads", "1", "-i", path]
    pcm = tool(*cmd, "-vn", "-f", "s16le", "pipe:1")
    require(len(pcm) % 4 == 0 and HZ <= len(pcm)//4 <= HZ + 2048, len(pcm))
    samples = array("h", pcm)
    if sys.byteorder != "little":
        samples.byteswap()
    values = fit(samples, shaped, delay)
    pixels = tool(*cmd, "-an", "-pix_fmt", "gray", "-fps_mode", "passthrough", "-f", "rawvideo", "pipe:1")
    require(len(pixels) == WIDTH * HEIGHT * FPS, "Wrong frame count")
    for i in range(FPS):
        row = WIDTH * (i * HEIGHT + HEIGHT//2)
        lit = [x + .5 for x, value in enumerate(pixels[row:row + WIDTH]) if value >= 48]
        u = i / FPS
        position = WIDTH/2 + (4*u*u*(3-2*u) - 2) * HEIGHT/4
        require(6 <= len(lit) <= 12 and abs(sum(lit)/len(lit) - position) < 2, ("Marker drift", i, lit))
    print(f"{path.name}: {len(v)} H.264 and {len(a)} stereo AAC packets, {len(pcm)//4} decoded frames")
    return (a, v, delay, len(pcm)), values


def compare(control, mix, delay=0):
    require(control[0] == mix[0], "Envelope changed stream timing")
    worst_ratio, worst_shift = 0, 0
    for marker, (lag, level) in control[1].items():
        shift, shaped = mix[1][marker]
        ratio = expected(*marker, True, delay) / expected(*marker, False, delay)
        error = abs(shaped/level - ratio)
        require(error <= .025 and abs(shift - lag) <= 12, (marker, error, shift, lag))
        worst_ratio, worst_shift = max(worst_ratio, error), max(worst_shift, abs(shift - lag))
    print(f"{len(CENTERS)} stereo markers, max gain ratio error {worst_ratio:.6f}, "
          f"max relative shift {worst_shift} samples.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    parser.add_argument("--render", action="store_true", help="Export and decode movies (Xvfb on Linux)")
    parser.add_argument("--correlated", action="store_true", help="Replay original paired movie peaks with --render")
    args = parser.parse_args()
    if args.correlated and not args.render:
        parser.error("--correlated requires --render")
    with tempfile.TemporaryDirectory(prefix="Meridian audio ") as folder:
        check(args.cli.resolve(strict=True), Path(folder).resolve(), args.render, args.correlated)
