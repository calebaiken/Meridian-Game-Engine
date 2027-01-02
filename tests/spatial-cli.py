"""Export spatial samples through the installed CLI. Requires Pillow and, on Linux, X11 or Xvfb."""
import argparse
from io import BytesIO
import json
import math
import os
from pathlib import Path
import subprocess
import tempfile
import wave

from PIL import Image


CHOICES = (1, 4, 8, 16)
FRACTIONS = [(i + .5) / 24 for i in range(24)]


def require(ok, diagnostic):
    if not ok:
        raise AssertionError(diagnostic)


def counts(doc, **items):
    for key, value in items.items():
        require(type(doc[key]) is int and doc[key] == value, (key, doc[key], value))


def target():
    # A 128 x 128 orthographic image with 32 pixels per metre. The two banks
    # have vertical and horizontal edges covering the same 24 fractions.
    # Even a zero scene background has the renderer's subtle colored vignette.
    # Put a solid black card first in 2D painter order to measure coverage alone.
    objects = [dict(id=1, color=[0, 0, 0], material=1, size=[5, 5, .1])]

    def box(x, y, w, h, angle=0):
        objects.append(dict(id=len(objects) + 1, color=[1, 1, 1], material=1, rotation=[0, 0, angle],
                            position=[(x-64)/32, (64-y)/32, 0], size=[w/32, h/32, .1]))

    for i, fraction in enumerate(FRACTIONS):
        box(24 + fraction, 2.5 + 5*i, 16, 3)
        box(65.5 + 2*i, 88 + fraction, 1.75, 16)
    # A diagonal through pixel centers. Subpixel patterns can miss this whole stroke.
    box(96, 32, 24, 1/16, -45)
    return dict(version=1, dimension="2D", style="clean", duration=.25,
                camera=dict(position=[0, 0, -12], target=[0, 0, 0], span=4, apertureMm=100),
                environment=dict(background=[0, 0, 0], shadows=False, exposure=1),
                materials=[dict(id=1, unlit=True)], entities=objects)


def coverage(image, spatial):
    def linear(x, y):
        r, g, b = image.getpixel((x, y))
        require(r == g == b, (x, y, r, g, b))
        code = r / 255
        return code / 12.92 if code <= .04045 else ((code + .055) / 1.055) ** 2.4

    errors = []
    for i, truth in enumerate(FRACTIONS):
        for x, y, dx, dy in ((32, 2 + 5*i, 1, 0), (65 + 2*i, 96, 0, 1)):
            require(linear(x-dx, y-dy) == 1 and linear(x+dx, y+dy) == 0, ("Edge moved", x, y))
            measured = linear(x, y)
            quantized = round(measured * spatial) / spatial
            require(abs(measured - quantized) < .007, ("Wrong sample weight", spatial, x, y, measured))
            errors.append(measured - truth)
    rms = math.sqrt(sum(e*e for e in errors) / len(errors))
    peak = max(map(abs, errors))
    # These thresholds apply only to the two uniform axis sweeps, in linear area units.
    limit, bound = {1: (.30, .51), 4: (.10, .18), 8: (.061, .13), 16: (.035, .065)}[spatial]
    require(rms < limit and peak < bound, (spatial, rms, peak))
    diagonal = sum(linear(96+i, 32+i) for i in range(-5, 6)) / 11
    if spatial == 1:
        require(diagonal == 1 and rms > .28, "The center-sample control was already filtered")
    print(f"{spatial:2} samples, 48 edges, RMS {rms:.6f}, peak {peak:.6f}, diagonal {diagonal:.6f}")
    return rms


def check(cli, root):
    calls = 0
    env = dict(os.environ, DXVK_LOG_LEVEL="error", DXVK_LOG_PATH="none", SDL_AUDIODRIVER="dummy")

    def write(name, scene):
        (root / name).write_text(json.dumps(scene, allow_nan=False), encoding="utf-8")
        return name

    def inventory():
        return {p.name: (p.stat().st_mtime_ns, p.read_bytes()) for p in root.iterdir()}

    def invoke(*words, out=None, reject=False):
        nonlocal calls
        before = inventory()
        args = [cli, *map(str, words)]
        if out:
            args.extend(("--out", root / out))
        p = subprocess.run(args, cwd=root, env=env, stdin=subprocess.DEVNULL, capture_output=True,
                           creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0), timeout=60)
        calls += 1
        diagnostic = (words, p.returncode, p.stderr[-700:])
        require(p.returncode == int(reject) and not (p.stdout if reject else p.stderr), diagnostic)
        result = json.loads(p.stderr if reject else p.stdout)
        require(result["ok"] is (not reject), diagnostic)
        after = inventory()
        if reject:
            require(isinstance(result["error"], str) and result["error"].strip(), diagnostic)
        elif out:
            require(out in after and out not in before and Path(result["output"]) == root / out, diagnostic)
            del after[out]
        require(after == before, f"Unexpected file change after {words}")
        return result

    schema = invoke("schema")
    spec = schema["spatialSamples"]
    counts(spec, default=1, maxExposureViews=256)
    require(spec["choices"] == list(CHOICES) and all(type(n) is int for n in spec["choices"])
            and spec["units"] == "internal pixel", spec)
    for cmd in ("render", "movie"):
        require(any(line.startswith(f"meridian-cli {cmd} ") and "--spatial-samples" in line
                    for line in schema["usage"]), f"Missing {cmd} sampling help")

    plate = target()
    flat = write("Coverage \u0394.meridian", plate)
    camera = dict(position=[0, 0, -4], target=[0, 0, 0], fov=60)
    optics = dict(camera, apertureMm=125, focusMeters=2)
    shot = dict(plate, dimension="3D", camera=optics,
                entities=[dict(id=1, material=1, color=[1, 1, 1], size=[1, 1, 1])])
    active = write("lens.meridian", shot)
    track = [dict(time=0, camera=camera), dict(time=.125, camera=optics, cut=True)]
    keyed = write("cut.meridian", dict(shot, keys=track))

    for command, suffix in (("render", "png"), ("movie", "mp4")):
        bad = "bad." + suffix
        for values in ((), ("0",), ("2",), ("-4",), ("4.0",), ("12",), ("17",), ("4294967300",),
                       ("4", "--spatial-samples", "8")):
            invoke(command, flat, "--warp", "--spatial-samples", *values, out=bad, reject=True)
        # The first request exceeds the limit only on the later perspective shot.
        # At zero shutter width the final request still has 17 * 16 pupil and pixel views.
        for source, times, lens, spatial, shutter in ((keyed, 9, 8, 4, 180),
                                                     (flat, 17, 64, 16, 180),
                                                     (active, 32, 17, 16, 0)):
            error = invoke(command, source, "--warp", "--samples", times, "--lens-samples", lens,
                           "--spatial-samples", spatial, "--shutter", shutter, out=bad, reject=True)
            require("256" in error["error"], ("Wrong budget diagnostic", error))
    invoke("profile", flat, "--warp", "--spatial-samples", 4, reject=True)
    invoke("new", "3D", "--spatial-samples", 4, out="bad.meridian", reject=True)
    invoke("render", flat, "--warp", "--fps", 24, "--spatial-samples", 4, out="bad.png", reject=True)

    def export(source, name, *options, spatial=None, samples=1, lens=8, pupil=1, times=None,
               views=None, total=None, size=(128, 128)):
        movie = name.endswith(".mp4")
        w, h = size
        count = 1 if spatial is None else spatial
        flag = [] if spatial is None else ["--spatial-samples", count]
        report = invoke("movie" if movie else "render", source, "--warp", "--width", w, "--height", h,
                        *flag, *options, out=name)
        data = (root / name).read_bytes()
        frames = 6 if movie else 1
        times = samples if times is None else times
        views = times * pupil * count if views is None else views
        counts(report, frames=frames, bytes=len(data), width=w, height=h, samples=samples, lensSamples=lens,
               spatialSamples=count, sampleFrames=times*frames,
               renderedViews=frames*views if total is None else total)
        require(report["software"] is True, f"{name} requires a software adapter")
        stats = report["lastFrame"]
        counts(stats, spatialSamples=count, lensSamples=pupil, exposureSamples=times, exposureViews=views)
        require((stats["accumulationBytes"] > 0) == (views > 1), (name, stats))
        if movie:
            counts(report, fps=24, audioClips=1)
            require(data[4:8] == b"ftyp" and all(tag in data for tag in (b"mdat", b"moov", b"avc1", b"mp4a")),
                    "Expected finalized H.264 and AAC tracks")
            return
        with Image.open(BytesIO(data)) as image:
            require(image.format == "PNG" and image.size == size, name)
            return image.convert("RGB")

    legacy = export(flat, "legacy.png")
    errors = []
    for count in CHOICES:
        image = export(flat, f"area-{count}.png", spatial=count)
        if count == 1:
            require(legacy.tobytes() == image.tobytes(), "Explicit center sample changed pixels")
            require((root / "legacy.png").read_bytes() == (root / "area-1.png").read_bytes(),
                    "Default and explicit center PNGs differ")
        errors.append(coverage(image, count))
    require(all(a > b for a, b in zip(errors, errors[1:])), ("Axis coverage regression", errors))
    invoke("render", flat, "--warp", "--spatial-samples", 16, out="legacy.png", reject=True)

    # Pixel art retains the palette. More taps can introduce intermediate codes on boundaries.
    retro = write("pixel.meridian", dict(plate, style="pixel16"))
    base = export(retro, "center.png")
    filtered = export(retro, "filtered.png", spatial=8)
    require(set(base.getchannel("R").tobytes()) == {0, 255}, "Unexpected Pixel16 control colors")
    codes = set(filtered.getchannel("R").tobytes())
    require(len(codes) > 2 and codes.issubset(range(0, 256, 17)), ("Wrong Pixel16 palette", codes))
    # 64 internal pixels upscaled twofold must use the same pattern as a native 64-pixel export.
    reduced = write("half.meridian", dict(plate, style="pixel16", renderScale=.5))
    small = export(retro, "small.png", spatial=8, size=(64, 64))
    half = export(reduced, "upsampled.png", spatial=8)
    require(half.tobytes() == small.resize(half.size, resample=Image.Resampling.NEAREST).tobytes(),
            "Spatial offsets changed with output resolution at the same internal dimensions")

    # Even with an aperture key later, an earlier sharp instant counts one pupil per time.
    before = export(keyed, "before.png", "--time", .1, spatial=4)
    after = export(keyed, "after.png", "--time", .125, spatial=4, pupil=8)
    require(before.tobytes() != after.tobytes(), "Opening a defocused lens changed no pixels")
    closing = write("closing.meridian", dict(shot, keys=[dict(time=0, camera=optics),
                                                        dict(time=.125, camera=camera)]))
    # Only the earliest time sees an open lens. Sum views across times instead of multiplying maxima.
    export(closing, "closing.png", "--time", .125, "--samples", 3, "--lens-samples", 4,
           spatial=4, samples=3, lens=4, pupil=4, views=4*(4+1+1))
    export(active, "limit.png", "--samples", 32, "--shutter", 0, "--lens-samples", 16,
           spatial=16, samples=32, times=1, lens=16, pupil=16, size=(32, 32))
    export(flat, "inactive.png", "--samples", 2, "--lens-samples", 64, spatial=8, samples=2, lens=64)
    mixed = ("--time", .1875, "--samples", 2, "--lens-samples", 4)
    old = export(keyed, "old-lens.png", *mixed, samples=2, lens=4, pupil=4)
    one = export(keyed, "one-lens.png", *mixed, spatial=1, samples=2, lens=4, pupil=4)
    require(old.tobytes() == one.tobytes(), "A single pixel sample changed the combined exposure")

    # The only visible surface is the front of a unit box at axial depth 3.5 m.
    # Pupil shifts cancel there. Pixel offsets must remain on this non-square frame.
    pinhole = write("pinhole.meridian", dict(shot, camera=dict(camera, fov=90)))
    focus = write("focus.meridian", dict(shot, camera=dict(optics, fov=90, focusMeters=3.5)))
    still = export(pinhole, "centered.png", size=(160, 96))
    sampled = export(pinhole, "sampled.png", spatial=8, size=(160, 96))
    focused = export(focus, "focused.png", "--lens-samples", 4, lens=4, pupil=4, spatial=8, size=(160, 96))
    require(still.tobytes() != sampled.tobytes() == focused.tobytes(),
            "The in-focus edge must retain the same pixel filtering at every pupil position")

    # A quarter-second sequence cut at frame 3. Two shutter times per frame,
    # three sharp frames and three with four active pupil positions.
    pcm = bytearray(12000 * 4)
    pcm[6400:6784] = b"\0\x20\0\0" * 96
    pcm[36000:36384] = b"\0\0\0\x20" * 96
    with wave.open(str(root / "ticks.wav"), "wb") as audio:
        audio.setparams((2, 2, 48000, 0, "NONE", "PCM"))
        audio.writeframes(pcm)
    sequence = dict(shot, keys=track, audio=[dict(path="ticks.wav", duration=.25)])
    movie = write("movie.meridian", sequence)
    export(movie, "mixed.mp4", "--fps", 24, "--samples", 2, "--lens-samples", 4, spatial=4,
           samples=2, lens=4, pupil=4, total=3*2*4 + 3*2*4*4, size=(320, 180))
    invoke("movie", movie, "--warp", "--spatial-samples", 4, out="mixed.mp4", reject=True)
    broken = write("missing.meridian", dict(sequence, audio=[dict(path="missing.wav", duration=.25)]))
    invoke("movie", broken, "--warp", "--width", 320, "--height", 180, "--spatial-samples", 4,
           out="partial.mp4", reject=True)
    print(f"{calls} CLI calls passed, including a six-frame movie with 12 shutter times and 120 views.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="Meridian samples ") as folder:
        check(args.cli.resolve(strict=True), Path(folder).resolve())
