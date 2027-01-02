"""Offline visual probes for strips.meridian. Requires Pillow.

  python -B tools/check-strips.py NEW_PATH --cli CLI --samples 16 [--warp]
  python -B tools/check-strips.py EXISTING_PATH

Render lossless 640 x 360 stills at t=i/24 seconds to 00.png ... 24.png,
one directory per device and sample count. Use Realistic, renderScale 1,
one shutter instant, no pupil. Run python -B tools/check-strips.py DIR. Subsets report
diagnostics only. Include frame 24 as a separate still at the endpoint.

16-tap goals for this 1:1 grid: partial-pixel RMS <= .060,
adjacent-frame error RMS <= .085, mean line energy within 5% per strip,
unchanged fixed row, <= 1 code inside opaque guards, specular integrated
energy range <= 8% of mean, relative centroid drift <= .15 px. Compare 1,
4, 8 and 16. For Cinematic use renderScale 2/3 for the same footprint.
Report Cinematic 1.5x separately because its resolve adds a spatial filter.
"""

import argparse
import json
import math
import subprocess
from pathlib import Path
from statistics import mean

from PIL import Image


def linear(code):
    """Invert the display transfer and filmic curve at unit exposure."""
    s = code / 255
    y = s / 12.92 if s <= .04045 else ((s + .055) / 1.055) ** 2.4
    a, b = 2.51 - 2.43 * y, .03 - .59 * y
    return (math.sqrt(b*b + .56*a*y) - b) / (2*a)


LIGHT = [linear(i) for i in range(256)]
COVER = [(v - LIGHT[34]) / (LIGHT[219] - LIGHT[34]) for v in LIGHT]
FANS = ((108, 7), (320, -17), (532, 36))
STRIPS = ((-9, .5), (0, .875), (9, 1.5))


def travel(i):
    t = i / 24
    return 4 * t*t * (3 - 2*t)


def section(t, a, b):
    """Area of a pixel below a line at normal distance t, |normal| = (a,b)."""
    u = t + (a+b) / 2
    if u <= 0:
        return 0.
    if u >= a+b:
        return 1.
    return (u*u - max(0, u-a)**2 - max(0, u-b)**2) / (2*a*b)


def strips(sample, shift):
    # Compare each line away from its endpoints, neighboring lines and guard.
    # Keep one column integral per line to catch fading thin details.
    errors, energies = {}, {}
    for cx, angle in FANS:
        theta = math.radians(angle)
        a, b = math.sin(theta), math.cos(theta)
        for dy, width in STRIPS:
            integrals = []
            for x in range(cx-50, cx+51):
                if abs(x+.5 - (cx+37.25)) < 6:
                    continue
                center = 200.25 + dy + shift + (x+.5-cx)*a/b
                data = []
                for y in range(math.floor(center)-3, math.floor(center)+4):
                    t = (y+.5-center)*b
                    target = section(width/2-t, abs(a), b) - section(-width/2-t, abs(a), b)
                    value = sample(x, y, t, a, b, width)
                    errors[x, y] = (value-target, .000001 < target < .999999)
                    data.append(value)
                integrals.append(sum(data)*b/width)
            energies[angle, width] = mean(integrals)
    return errors, energies


def rms(values):
    return math.sqrt(mean(v*v for v in values)) if values else None


def coverage(frames):
    spatial, temporal = [], []
    energies, previous, last = {}, {}, None
    for i, sample in frames:
        errors, lines = strips(sample, travel(i))
        for key, (err, partial) in errors.items():
            if partial:
                spatial.append(err)
            if last == i-1 and key in previous and (partial or previous[key][1]):
                temporal.append(err-previous[key][0])
        for key, value in lines.items():
            energies.setdefault(key, []).append(value)
        previous, last = errors, i
    return dict(partialPixels=len(spatial), partialRms=rms(spatial),
                temporalPixels=len(temporal), temporalRms=rms(temporal),
                worstMeanEnergyError=max(abs(mean(v)-1) for v in energies.values()))


def guards(p):
    # Check actual occlusion at all six stripe crossings and both roller guards.
    centers = [(x+37.25, y+37.25*math.tan(math.radians(a))+2)
               for x, a in FANS for y in (68.25, 200.25)]
    centers += [(198.25, 304.25), (514.25, 304.25)]
    return max(abs(p[x, y][1]-89) for u, v in centers
               for x in range(int(u)-1, int(u)+2) for y in range(int(v)-15, int(v)+16))


def glint(p, x, center):
    # The polished cylinder is horizontal. Integrate the sun lobe above its
    # dim diffuse pedestal. A single brightest pixel is phase dependent.
    rows = range(int(center)-4, int(center)+13)
    levels = [mean(LIGHT[p[col, y][1]] for col in range(x-4, x+4)) for y in rows]
    excess = [max(0, q-levels[0]) for q in levels]
    power = sum(excess)
    if power < .1:
        raise ValueError("Missing specular highlight")
    return power, sum((y+.5-center)*v for y, v in zip(rows, excess)) / power


def inspect(folder):
    indices = [i for i in range(25) if (folder / f"{i:02d}.png").is_file()]
    if not indices:
        raise ValueError("Expected 00.png ... 24.png")
    powers, drifts, leaks, fixed = [], [], [], []
    first_row = None
    static_score = {}

    def images():
        nonlocal first_row
        for i in indices:
            with Image.open(folder / f"{i:02d}.png") as raw:
                if raw.format != "PNG" or raw.size != (640, 360):
                    raise ValueError("Expected 640 x 360 PNG")
                im = raw.convert("RGB")
            p = im.load()
            if abs(p[24, 22][1]-219) > 1 or abs(p[60, 22][1]-34) > 1:
                raise ValueError("Check the printed references, camera and exposure")
            row = im.crop((0, 0, 640, 132)).tobytes()
            if first_row is None:
                first_row = row
                # The fixed group is the time-zero geometry translated up 132 px.
                ref = coverage([(0, lambda x, y, *_: COVER[p[x, y-132][1]])])
                static_score.update(staticPartialRms=ref["partialRms"],
                                    staticLineEnergyError=ref["worstMeanEnergyError"])
            fixed.append(row != first_row)
            leaks.append(guards(p))
            _, reference = glint(p, 162, 302.25)
            energy, centroid = glint(p, 478, 302.25 + travel(i))
            powers.append(energy)
            drifts.append(abs(reference-centroid))
            yield i, lambda x, y, *_: COVER[p[x, y][1]]

    result = coverage(images())
    result.update(static_score, frames=indices, complete=len(indices)==25,
                  staticChanges=sum(fixed),
                  guardMaxError=max(leaks), glintMean=mean(powers),
                  glintRange=(max(powers)-min(powers))/mean(powers),
                  centroidDriftPx=max(drifts))
    return result


GOALS = {"partialRms": .060, "temporalRms": .085, "worstMeanEnergyError": .05,
         "staticChanges": 0, "guardMaxError": 1, "glintRange": .08, "centroidDriftPx": .15}


def render(cli, root, warp, taps):
    scene = Path(__file__).resolve().parents[1] / "docs/checks/strips.meridian"
    root.mkdir()
    reports = []
    for frame in range(25):
        output = root / f"{frame:02}.png"
        cmd = [cli, "render", scene, "--width", "640", "--height", "360", "--time", str(frame/24),
               "--samples", "1", "--shutter", "0", "--spatial-samples", str(taps), "--out", output]
        if warp:
            cmd.append("--warp")
        result = subprocess.run(cmd, stdin=subprocess.DEVNULL, capture_output=True, timeout=120,
                                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        if result.returncode:
            raise RuntimeError((output, result.returncode, result.stderr[-500:]))
        data = json.loads(result.stdout)
        stats = data["lastFrame"]
        if not (data["ok"] and data["bytes"] == output.stat().st_size and data["frames"] == data["sampleFrames"] == 1
                and data["spatialSamples"] == data["renderedViews"] == stats["exposureViews"] == taps
                and stats["spatialSamples"] == taps and stats["lensSamples"] == stats["exposureSamples"] == 1
                and data["software"] == warp and not data.get("warnings")
                and (data["width"], data["height"]) == (stats["internalWidth"], stats["internalHeight"]) == (640, 360)
                and abs(data["time"] - frame / 24) < 1e-6):
            raise ValueError((frame, data))
        data.pop("output", None)
        reports.append(data)
    if len({r["adapter"] for r in reports}) != 1:
        raise ValueError("Renderer changed during the sweep")
    (root / "reports.json").write_text(json.dumps(reports, indent=2), encoding="utf-8")
    return reports[0]["adapter"]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--cli", type=Path, help="Render the 25 PNGs in a new folder")
    parser.add_argument("--samples", type=int, choices=[1, 4, 8, 16], help="Sample count for a new render")
    parser.add_argument("--warp", action="store_true", help="Use software rendering with --cli")
    args = parser.parse_args()
    if bool(args.samples) != bool(args.cli) or (args.warp and not args.cli):
        parser.error("Use DIRECTORY for readback or NEW_DIRECTORY --cli PATH --samples N [--warp]")
    adapter = None
    if args.cli:
        adapter = render(args.cli.resolve(strict=True), args.directory, args.warp, args.samples)
    metrics = inspect(args.directory)
    if args.cli and not metrics["complete"]:
        raise ValueError("Incomplete strip sequence")
    missed = [k for k, limit in GOALS.items() if metrics[k] > limit]
    metrics.update(adapter=adapter, samples=args.samples, goals16=GOALS, aboveThreshold=missed)
    print(json.dumps(metrics, indent=2, allow_nan=False))
    # Only a fresh 16-sample run establishes the device and sample budget.
    if args.samples == 16 and missed:
        raise SystemExit("16-sample checks failed: " + ", ".join(missed))


if __name__ == "__main__":
    main()
