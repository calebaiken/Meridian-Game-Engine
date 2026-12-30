"""Measure a Meridian camera's focus in rendered PNGs and an independently decoded movie.

Example: python tools/check-lens.py bin/meridian-cli qa/lens-01
Use --hardware for a second run without --warp. The destination must be new.
"""

import argparse
from fractions import Fraction
from hashlib import sha256
import json
import math
from pathlib import Path
import subprocess
import time

from PIL import Image


WIDTH, HEIGHT, FPS, FRAMES = 320, 180, 16, 16
FOV, PUPIL, SPOKES = 25, 140, 16
FOCAL_PX = HEIGHT / (2 * math.tan(math.radians(FOV / 2)))
# Image centers in movie pixels, then axial distance in meters.
TARGETS = ((55, 90, 2), (160, 73, 3), (261, 56, 6))
FOCUS = (("near", 0), ("middle", 7), ("far", 15))
FLOOR = -.36


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def camera(focus, pupil=PUPIL):
    return {"position": [0, 0, 0], "target": [0, 0, 4.5], "fov": FOV, "span": 3.6,
            "apertureMm": pupil, "focusMeters": focus}


def scene(pupil=PUPIL, points=False):
    # Match angular frequency at every depth. The only movement is the rack focus.
    keys = [{"time": frame / FPS, "camera": camera(z, pupil)}
            for frame, z in ((0, 2), (2, 2), (7, 3), (8, 3), (13, 6), (15, 6))]
    objects = []

    def put(name, position, size, gray, shape="box", **options):
        objects.append({"id": len(objects) + 1, "name": name, "shape": shape,
                        "position": [round(x, 8) for x in position],
                        "size": [round(x, 8) for x in size], "color": [gray] * 3, **options})

    if points:
        put("Absorber", (0, 0, 10), (30, 20, .1), 0, material=1)
    else:
        put("Bench", (0, FLOOR - .1, 5), (20, .2, 15), .19, roughness=.55)
        put("Dark surround", (0, 3, 10), (20, 8, .1), .29, roughness=.8)
        for name, position, power, color in (("Softbox", (-1.65, 2.5, 7.4), 96, [.82, .91, 1]),
                                             ("Kicker", (1.3, .85, 1.45), 8, [1, .95, .88])):
            put(name, position, (.1, .1, .1), 1, light={"kind": "point", "intensity": power,
                "color": color, "range": 5, "radius": .3, "hideMesh": True, "shadows": False})

    for index, (u, v, depth) in enumerate(TARGETS):
        unit = depth / FOCAL_PX
        x, y = (u - WIDTH / 2) * unit, (HEIGHT / 2 - v) * unit
        label = f"{depth} m "
        if points:
            put(label + "pinhole", (x, y, depth + .0001), (2 * unit, 2 * unit, .0002), 1, material=1)
            continue

        def disc(name, radius, front, thickness, gray, **options):
            put(label + name, (x, y, depth + unit * (front + thickness / 2)),
                (2 * radius * unit, thickness * unit, 2 * radius * unit), gray,
                "cylinder", rotation=[90, 0, 0], segments=96, **options)

        def radial(name, angle, r, length, width, gray, **options):
            a = math.radians(angle)
            put(label + name, (x + r * unit * math.cos(a), y + r * unit * math.sin(a), depth),
                (length * unit, width * unit, .00025), gray, material=1, rotation=[0, 0, angle], **options)

        # A machined stand carrying an inset radial resolution chart.
        foot = depth + 7 * unit
        for name, base, h, diameter, gray, metal in (
                ("Rubber sole", 0, 1.5, 54, .075, .05),
                ("Flange", 1.5, 2.8, 55, .26, .4),
                ("Lip", 4.3, .65, 54.5, .79, .55),
                ("Shoulder", 4.95, 1.5, 34, .19, .25),
                ("Collar", 6.45, 5.55, 14, .53, .83)):
            put(label + name, (x, FLOOR + (base + h / 2) * unit, foot),
                (diameter * unit, h * unit, diameter * unit), gray, "cylinder",
                segments=64, metallic=metal, roughness=.28)
        stem = y - FLOOR - 12 * unit
        put(label + "Column", (x, y - stem / 2, foot), (8 * unit, stem, 8 * unit),
            .82, "cylinder", segments=40, metallic=.75, roughness=.21)
        radius = 43 - index * 2
        disc("Barrel", radius, .85, 8, .115, roughness=.35, metallic=.42)
        disc("Silver rim", radius - .55, .32, 1, .63, material=1)
        disc("Bezel", radius - 1.35, .2, .4, .17, roughness=.49)
        disc("Fine rule", 31.1, .12, .2, .58, material=1)
        disc("Ink", 30.45, .055, .1, .105, material=1)
        for n in range(32):
            length = 4.4 if n % 8 == 0 else (2.7 if n % 2 == 0 else 1.35)
            radial("Scale", n * 360 / 32, radius - 2.75 - length / 2, length, .78, .79)
        # Half of each angular period is white. The tapered faces meet a small central hub.
        inner, outer = 2.4, 28.5
        for n in range(SPOKES):
            radial("Sector", n * 360 / SPOKES, (inner + outer) / 2, outer - inner,
                   2 * outer * math.tan(math.pi / (2 * SPOKES)), .925,
                   taper={"face": "negativeX", "scale": inner / outer})
        disc("Hub", 2.9, -.25, .3, .74, metallic=.9, roughness=.28)
        disc("Center", 1.25, -.36, .14, .12, material=1)

    return {"version": 1, "name": "Optical bench", "dimension": "3D",
            "style": "clean" if points else "realistic", "duration": FRAMES / FPS,
            "camera": keys[0]["camera"], "keys": keys,
            "environment": {"background": [.05] * 3, "exposure": 1, "ambient": .45,
                            "sun": [-.7, 1, -.4], "intensity": 3.7, "sunColor": [1, .97, .94],
                            "shadows": not points, "bloom": 0, "fog": 0},
            "materials": [{"id": 1, "unlit": True}], "entities": objects}


def modulation(image):
    """Amplitude of the known angular frequency in a common angular-size annulus."""
    scale = image.height / HEIGHT
    pixels = image.convert("L").load()
    values = []
    for cx, cy, _ in TARGETS:
        samples = []
        for j in range(int(-23 * scale), int(23 * scale)):
            for i in range(int(-23 * scale), int(23 * scale)):
                if 11 <= math.hypot(i + .5, j + .5) / scale < 23:
                    angle = SPOKES * math.atan2(j + .5, i + .5)
                    value = pixels[round(cx * scale) + i, round(cy * scale) + j] / 255
                    samples.append((value, math.cos(angle), math.sin(angle)))
        mean = sum(v for v, _, _ in samples) / len(samples)
        a = sum((v - mean) * c for v, c, _ in samples)
        b = sum((v - mean) * s for v, _, s in samples)
        values.append(round(2 * math.hypot(a, b) / len(samples), 5))
    return values


def check_focus(values, index, label):
    focused = values[index]
    other = max(v for i, v in enumerate(values) if i != index)
    require(focused > .30 and other < .45 * focused, f"{label}: lost focus separation {values}")


def measure_points(image):
    """Infer the projected pupil diameter from the spread of three square apertures."""
    scale = image.height / HEIGHT
    pixels = image.convert("L").load()
    # Clean style encodes the linear irradiance as sRGB. Integrate energy in linear light.
    linear = [v / 12.92 if v <= .04045 else ((v + .055) / 1.055) ** 2.4
              for v in (i / 255 for i in range(256))]
    result = []
    for x, y, depth in TARGETS:
        diameter = (PUPIL / 1000) * scale * FOCAL_PX * abs(1 / depth - 1 / 3)
        pts = [(i + .5, j + .5, linear[pixels[round(x * scale) + i, round(y * scale) + j]])
               for i in range(-24, 24) for j in range(-24, 24)]
        flux = sum(p[2] for p in pts)
        require(abs(flux / (2 * scale) ** 2 - 1) < .08, f"{depth} m: incorrect energy {flux}")
        inferred = []
        for axis in range(2):
            center = sum(p[axis] * p[2] for p in pts) / flux
            require(abs(center) < .45, f"{depth} m: aperture shifted center by {center:.2f} px")
            variance = sum((p[axis] - center) ** 2 * p[2] for p in pts) / flux
            # Independent variances add. Subtract the pixel-center variance of a square
            # n samples wide. A uniformly illuminated disk has variance diameter² / 16.
            excess = variance - ((2 * scale) ** 2 - 1) / 12
            actual = 4 * math.sqrt(max(0, excess))
            require(excess >= -.16 and abs(actual - diameter) < max(1.2, .085 * diameter),
                    f"{depth} m axis {axis}: {actual:.2f} px, expected {diameter:.2f} px")
            inferred.append(round(actual, 3))
        result.append({"depth_m": depth, "expected_px": round(diameter, 3),
                       "inferred_xy_px": inferred, "linear_flux": round(flux, 3)})
    return result


def run(*args, timeout=90):
    p = subprocess.run(args, capture_output=True, stdin=subprocess.DEVNULL,
                       creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0), timeout=timeout)
    require(p.returncode == 0, f"{args[0]} exited {p.returncode}: {p.stderr.decode('utf8', 'replace')[-1400:]}")
    return p.stdout


def decode(movie, ffmpeg, ffprobe):
    meta = json.loads(run(ffprobe, "-v", "error", "-select_streams", "v",
                          "-show_entries", "stream=codec_name,width,height,time_base:frame=best_effort_timestamp",
                          "-of", "json", movie, timeout=20))
    require(len(meta["streams"]) == 1 and len(meta["frames"]) == FRAMES, "Unexpected video length")
    stream = meta["streams"][0]
    require((stream["codec_name"], stream["width"], stream["height"]) == ("h264", WIDTH, HEIGHT),
            "Expected a 320 × 180 H.264 stream")
    for i, item in enumerate(meta["frames"]):
        pts = Fraction(stream["time_base"]) * int(item["best_effort_timestamp"])
        require(abs(pts - Fraction(i, FPS)) <= Fraction(1, 10000), f"Frame {i}: timestamp drift")
    data = run(ffmpeg, "-nostdin", "-v", "error", "-threads", "1", "-filter_threads", "1",
               "-i", movie, "-an", "-pix_fmt", "gray", "-fps_mode", "passthrough",
               "-f", "rawvideo", "pipe:1", timeout=30)
    size = WIDTH * HEIGHT
    require(len(data) == FRAMES * size, "Unexpected decoded frame count")
    return [modulation(Image.frombytes("L", (WIDTH, HEIGHT), data[i:i + size]))
            for i in range(0, len(data), size)]


def check_rack(scores):
    # The holds must resolve the correct star. Between holds the two neighboring
    # stars must pass through partial defocus. Simply cutting between three poses fails.
    for index, frames in enumerate(((0, 1, 2), (7, 8), (13, 14, 15))):
        for i in frames:
            check_focus(scores[i], index, f"Decoded frame {i}")
    for a, b, start in ((0, 1, 2), (1, 2, 8)):
        transition = scores[start + 1:start + 5]
        require(transition[0][a] > .23 and transition[-1][a] < .16 and
                transition[0][b] < .16 and transition[-1][b] > .23,
                f"Wrong pull between targets {a + 1} and {b + 1}: {transition}")
        require(.025 < max(transition[1]) < .32 and min(map(max, transition)) > .025,
                f"Expected intermediate focus after frame {start}: {transition}")


def check(cli, folder, ffmpeg, ffprobe, hardware):
    folder.mkdir(parents=True, exist_ok=False)
    started = time.monotonic()
    sources = {"rack": scene(), "pinhole": scene(0), "points": scene(points=True)}
    for name, document in sources.items():
        (folder / f"{name}.meridian").write_text(json.dumps(document, indent=2) + "\n", encoding="utf8")
    report = {"depths_m": [p[2] for p in TARGETS], "pupil_mm": PUPIL, "fov_deg": FOV,
              "fps": FPS, "renders": {}, "modulation": {}}

    def export(name, src="rack", frame=0, scale=1, samples=1, pupil_samples=16, ortho=False):
        movie = frame is None
        size = WIDTH * scale, HEIGHT * scale
        output = folder / (name + (".mp4" if movie else ".png"))
        args = [cli, "movie" if movie else "render", folder / f"{src}.meridian", "--out", output,
                "--width", str(size[0]), "--height", str(size[1]), "--fps", str(FPS),
                "--samples", str(samples), "--shutter", "180", "--lens-samples", str(pupil_samples)]
        if not movie:
            args.extend(["--time", str(frame / FPS)])
        if ortho:
            args.extend(["--view", "isometric"])
        if not hardware:
            args.append("--warp")
        info = json.loads(run(*args, timeout=120 if movie else 60))
        frames = FRAMES if movie else 1
        lenses = 1 if src == "pinhole" or ortho else pupil_samples
        last = info["lastFrame"]
        require(info["ok"] and info["software"] == (not hardware) and info["frames"] == frames and
                (info["width"], info["height"]) == size and info["lensSamples"] == pupil_samples and
                info["sampleFrames"] == samples * frames and info["renderedViews"] == samples * frames * lenses
                and last["exposureSamples"] == samples and last["lensSamples"] == lenses
                and last["exposureViews"] == samples * lenses, f"{name}: inconsistent render counters {info}")
        details = {k: info[k] for k in ("adapter", "software", "frames", "sampleFrames",
                                         "lensSamples", "renderedViews", "elapsedSeconds")}
        details["sha256"] = sha256(output.read_bytes()).hexdigest()
        report["renders"][name] = details
        print(f"{output.name}: {info['renderedViews']} raster views, {info['elapsedSeconds']:.2f} s", flush=True)
        if movie:
            return output
        with Image.open(output) as image:
            require(image.format == "PNG" and image.size == size, f"{name}: invalid still")
            return image.convert("RGB")

    sharp = modulation(export("sharp", "pinhole"))
    require(min(sharp) > .40 and max(sharp) - min(sharp) < .04, f"Unequal pinhole charts: {sharp}")
    report["modulation"]["sharp"] = sharp
    for i, (name, frame) in enumerate(FOCUS):
        image = export("preview" if i == 1 else name, frame=frame, scale=3 if i == 1 else 2,
                       pupil_samples=32 if i == 1 else 24)
        values = modulation(image)
        print(f"{name} focus, near/middle/far modulation {values}")
        check_focus(values, i, name)
        require(values[i] > .85 * sharp[i], f"{name}: in-plane detail degraded")
        report["modulation"][name] = values

    # Exercise the product of temporal and lens samples inside the 3 m focus hold.
    points = export("points", "points", frame=7.5, scale=2, samples=2)
    report["point_spread"] = measure_points(points)
    print("Point spread", json.dumps(report["point_spread"]))
    fixed = export("ortho-sharp", "pinhole", ortho=True)
    opened = export("ortho-open", ortho=True)
    require(fixed.convert("L").getextrema()[1] > 180 and fixed.tobytes() == opened.tobytes(),
            "Orthographic image missing targets or changed with aperture")

    movie = export("rack", frame=None)
    scores = decode(movie, ffmpeg, ffprobe)
    for i, values in enumerate(scores):
        print(f"Decoded {i:02d}  {i/FPS:.4f} s  {values}")
    check_rack(scores)
    report["decoded_modulation"] = scores
    report["seconds"] = round(time.monotonic() - started, 3)
    (folder / "report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf8")
    print(f"Verified stills, projected blur and {FRAMES} decoded rack-focus frames in {report['seconds']} s")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    parser.add_argument("output", type=Path, help="New directory for scenes, PNGs, film and report")
    parser.add_argument("--ffmpeg", default="ffmpeg")
    parser.add_argument("--ffprobe", default="ffprobe")
    parser.add_argument("--hardware", action="store_true", help="Require a hardware adapter instead of software")
    options = parser.parse_args()
    check(options.cli.resolve(strict=True), options.output.resolve(), options.ffmpeg, options.ffprobe,
          options.hardware)
