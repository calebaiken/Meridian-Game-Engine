"""Compare two Meridian executables on the same adapter. Requires Pillow.

  python tools/check-contact.py BASELINE_CLI CANDIDATE_CLI NEW_OUTPUT --hardware
  python tools/check-contact.py BASELINE_CLI CANDIDATE_CLI NEW_OUTPUT --warp

Software is the default. The output must be new. Both runs share the saved
scenes and produce lossless PNGs. The baseline measures previous behavior.
Only the candidate must pass the quality limits. Exit 0 for success, 1 for
failed limits, 2 for invalid inputs, render failure or incomparable evidence.
"""

import argparse
import hashlib
import json
import math
from pathlib import Path
from statistics import mean, median
import subprocess
import sys

from PIL import Image


STUDIO = (1280, 720)
STEP = (256, 192)
# Half-open output rectangles, origin at top left. Green measurements use
# signed 8-bit code differences, before any display scaling.
PATCHES = {"sphere": (530, 642, 580, 648), "wheel": (795, 552, 936, 555)}
EDGES = {"sphere": (642, 557, 660, 588), "wheel": (1150, 411, 1170, 448)}
CARD = (452, 112, 492, 300)
CONTACTS = [(337, 595), (565, 637), (1066, 490)]
LIMITS = {"roughness": {"sphere": 1.5, "wheel": 1.2}, "reduction": .40, "shadowDrop": 24,
          "edgeDriftPx": .5, "nearDrop": 4, "falloff": 2, "farError": 1, "redError": 1,
          "parallelRms": {"1x": 1.5, "1.5x": 1.15}, "parallelP95": 3,
          "coverageRatio": .75, "coverageRegression": 1}
SIDES = ("right", "left", "bottom", "top")
SCALES = {"1x": 2/3, "1.5x": 1.0}


class Invalid(RuntimeError):
    """Diagnostics contain fixture labels only. Native messages may contain private paths."""


def require(condition, message):
    if not condition:
        raise Invalid(message)


def digest(path):
    value = hashlib.sha256()
    with path.open("rb") as source:
        for block in iter(lambda: source.read(1 << 20), b""):
            value.update(block)
    return value.hexdigest()


def save(path, data):
    path.write_text(json.dumps(data, indent=2, allow_nan=False) + "\n", encoding="utf8")


def step_scene(mode, scale, raised):
    split, slant = mode == "split", mode == "slant"
    env = dict(ambient=0 if slant else 1, intensity=2 if split else 0,
               sun=[0, 1, 0], sunColor=[1, 0, 0], shadows=False, bloom=0, fog=0, exposure=1)
    if split:
        env.update(sky="cyan.hdr", skyGain=1, showSky=False)
    material = dict(shape="box", color=[1 if slant else .5] * 3, roughness=.8,
                    metallic=0, castShadow=False)
    entities = [dict(material, id=1, name="Receiver", position=[0, -.05, 0], size=[8, .1, 8],
                     emission=.125 if slant else 0)]
    if raised:
        entities.append(dict(material, id=2, name="Step", position=[0, .08, 0], size=[1.2, .16, 1.2],
                             rotation=[0, 17 if slant else 0, 0], emission=.375 if slant else 0))
    return dict(version=1, dimension="3D", style="cinematic", name="Contact measurement",
                camera=dict(position=[0, 0, -12], target=[0, 0, 0], span=4, view="topDown"),
                renderScale=scale, environment=env, entities=entities)


def fixtures(folder, studio):
    folder.mkdir()
    # Literal Radiance scanlines. Meridian decodes the midpoint of each bin.
    # A zero red byte therefore contributes 0.5/256 linear, below one output
    # code at the chosen direct intensity. Cyan channels each decode to 192.5/256.
    sky = b"#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 16 +X 32\n" + bytes((0, 192, 192, 128)) * 512
    (folder / "cyan.hdr").write_bytes(sky)
    base = json.loads(studio.read_text(encoding="utf8"))
    require(base["style"] == "cinematic" and base["environment"]["shadows"], "Invalid studio control")
    scenes = {"studio": base, "realistic": dict(base, style="realistic"),
              "no-shadow": dict(base, environment=dict(base["environment"], shadows=False)),
              "no-ambient": dict(base, environment=dict(base["environment"], ambient=0))}
    sizes = dict.fromkeys(scenes, STUDIO)
    for tag, scale in SCALES.items():
        for mode in ("ambient", "split", "slant"):
            for raised in ((True,) if mode == "slant" else (False, True)):
                label = f"{mode}-{tag}-{'step' if raised else 'clear'}"
                scenes[label] = step_scene(mode, scale, raised)
                sizes[label] = STEP
    for name, document in scenes.items():
        save(folder / (name + ".meridian"), document)
    return sizes


def capture(cli, inputs, folder, sizes, hardware, run):
    folder.mkdir()
    run["cliSha256"] = digest(cli)
    # On Windows the console launcher forwards to the sibling application.
    if cli.suffix.lower() == ".exe":
        run["engineSha256"] = digest(cli.with_name("Meridian.exe"))
    images = {}
    run["frames"] = {}
    for name, size in sizes.items():
        output = folder / (name + ".png")
        source = inputs / (name + ".meridian")
        args = [cli, "render", source, "--out", output, "--width", str(size[0]),
                "--height", str(size[1]), "--time", "0"]
        if not hardware:
            args.append("--warp")
        try:
            result = subprocess.run(args, capture_output=True, timeout=90)
        except subprocess.TimeoutExpired:
            raise Invalid(f"{name} timed out after 90 seconds") from None
        require(result.returncode == 0, f"{name} render failed with exit {result.returncode}")
        info = json.loads(result.stdout)
        stats = info["lastFrame"]
        device = {k: info[k] for k in ("adapter", "backend", "software")}
        require(device["software"] is (not hardware) and device["adapter"] and device["backend"] and
                run.setdefault("device", device) == device, f"{name} adapter missing or changed")
        require(info["ok"] and (info["width"], info["height"]) == size and info["time"] == 0 and
                info["frames"] == info["sampleFrames"] == info["renderedViews"] == 1 and
                stats["exposureViews"] == stats["exposureSamples"] == stats["lensSamples"] == 1,
                f"{name} must be a single sharp frame")
        factor = 1 if name == "realistic" or "-1x-" in name else 1.5
        require((stats["internalWidth"], stats["internalHeight"]) == tuple(int(n * factor) for n in size),
                f"{name} internal render scale changed")
        if name.startswith("split-"):
            require(stats["skyLoads"] > 0 and stats["skyBytes"] > 0, f"{name} missing cyan sky")
        if size == STEP:
            require(stats["visible"] == (2 if name.endswith("-step") else 1), f"{name} missing geometry")
        with Image.open(output) as image:
            require(image.format == "PNG" and image.size == size and image.mode in ("RGB", "RGBA"),
                    f"{name} incompatible PNG")
            if image.mode == "RGBA":
                require(image.getchannel("A").getextrema() == (255, 255), f"{name} lost opacity")
            images[name] = image.convert("RGB")
        frame = {key: stats[key] for key in ("internalWidth", "internalHeight", "targetBytes",
                                             "exposureViews", "visible", "shadowDraws", "skyBytes")}
        frame.update(size=size, pngSha256=digest(output))
        run["frames"][name] = frame
    return images


def points(rect):
    x0, y0, x1, y1 = rect
    return ((x, y) for y in range(y0, y1) for x in range(x0, x1))


def green_patch(p, rect):
    values = [p[x, y][1] for x, y in points(rect)]
    diffs = sorted(abs(p[x+1, y][1] - p[x, y][1]) for x, y in points(rect) if x+1 < rect[2])
    return dict(count=len(values), mean=mean(values), dxRms=math.sqrt(mean(v*v for v in diffs)),
                dxP95=diffs[math.ceil(.95 * len(diffs))-1])


def shadow_edge(p, rect):
    x0, y0, x1, y1 = rect
    widths, midpoints = [], []
    for x in range(x0, x1):
        line = [p[x, y][1] for y in range(y0, y1)]
        top, bottom = median(line[:4]), median(line[-4:])
        require(top-bottom >= LIMITS["shadowDrop"], f"Insufficient cast shadow contrast at x={x}")

        def crossing(q):
            target = bottom + q * (top-bottom)
            for i, (a, b) in enumerate(zip(line, line[1:])):
                if a >= target > b:
                    return y0 + i + (a-target)/(a-b)
            raise Invalid(f"Missing descending edge at x={x}")

        widths.append(crossing(.1) - crossing(.9))
        midpoints.append(crossing(.5))
    return dict(columns=len(widths), widthPx=median(widths), midpointPx=median(midpoints))


def studio_metrics(images):
    on, off = (images[name].load() for name in ("studio", "no-shadow"))
    patches = {}
    for frame in ("studio", "no-shadow", "realistic", "no-ambient"):
        p = images[frame].load()
        patches[frame] = {k: green_patch(p, rect) for k, rect in PATCHES.items()}
    return dict(patches=patches, cardChanges=sum(on[xy] != off[xy] for xy in points(CARD)),
                patchChanges=sum(on[xy] != off[xy] for rect in PATCHES.values() for xy in points(rect)),
                shadowDrops=[off[xy][1] - on[xy][1] for xy in CONTACTS],
                edges={k: shadow_edge(on, rect) for k, rect in EDGES.items()})


def strip(side, start, stop):
    # Half-width = (1.2 m / 2) * (192 px / 4 m). Pixel centers are half-integers.
    for i in range(60):
        if start <= i + .5 - 28.8 < stop:
            for j in range(-16, 16):
                yield {"right": (128+i, 96+j), "left": (127-i, 96+j),
                       "bottom": (128+j, 96+i), "top": (128+j, 95-i)}[side]


def contact(clear, raised):
    a, b = clear.load(), raised.load()
    result = {}
    parallel = []
    for side in SIDES:
        def drops(start, stop):
            return [tuple(c-d for c, d in zip(a[pt], b[pt])) for pt in strip(side, start, stop)]

        near, middle, far = drops(2, 8), drops(9, 14), drops(23, 31)
        require((len(near), len(middle), len(far)) == (192, 160, 256), "Invalid contact strips")
        # Measure green-drop variation along the edge at fixed distance.
        # Never pair the end of a 32-pixel line with the next offset.
        for start in range(0, len(near), 32):
            line = near[start:start+32]
            parallel.extend(abs(u[1]-v[1]) for u, v in zip(line, line[1:]))
        result[side] = dict(nearDropRGB=[mean(v) for v in zip(*near)],
                            middleDropG=mean(v[1] for v in middle),
                            farMaxAbsRGB=max(abs(q) for v in far for q in v),
                            redMaxAbs=max(abs(v[0]) for v in drops(2, 31)))
    require(len(parallel) == 4 * 6 * 31, "Invalid parallel contact sample count")
    parallel.sort()
    return dict(clearRGB=a[128, 96], sides=result, parallelPairs=len(parallel),
                parallelRms=math.sqrt(mean(d*d for d in parallel)),
                parallelP95=parallel[math.ceil(.95 * len(parallel))-1])


def coverage_reference():
    # Exact angular orientation from the authored transform. Estimate pixel
    # coverage independently with 32 x 32 subpixel centers in output space.
    c, s = math.cos(math.radians(17)), math.sin(math.radians(17))

    def distance(x, y):
        return max(abs(x*c+y*s), abs(y*c-x*s)) - 28.8

    reference = {}
    samples = [(i+.5)/32 for i in range(32)]
    for x in range(-40, 40):
        for y in range(-40, 40):
            if abs(distance(x+.5, y+.5)) <= 1.5:
                fraction = sum(distance(x+i, y+j) <= 0 for i in samples for j in samples) / 1024
                light = .125 + .25 * fraction
                tone = light * (2.51*light+.03) / (light*(2.43*light+.59)+.14)
                reference[x+128, y+96] = round(255 * (1.055 * tone**(1/2.4) - .055))
    require(len(reference) == 688, "Invalid rotated edge reference")
    return reference


def measure(images, reference):
    report = studio_metrics(images)
    report["step"] = {}
    report["coverageRms"] = {}
    for tag in SCALES:
        for mode in ("ambient", "split"):
            key = f"{mode}-{tag}"
            report["step"][key] = contact(images[key+"-clear"], images[key+"-step"])
        pixels = images[f"slant-{tag}-step"].load()
        report["coverageRms"][tag] = math.sqrt(mean((pixels[pt][1]-value)**2 for pt, value in reference.items()))
    return report


def assess(baseline, candidate):
    failures = []

    def check(ok, label):
        if not ok:
            failures.append(label)

    check(candidate["cardChanges"] == 0, "gray card changed with shadows")
    check(min(candidate["shadowDrops"]) >= LIMITS["shadowDrop"], "cast shadow lost contact")
    check(candidate["patchChanges"] == 0, "grain patches intersected cast shadows")
    for region, limit in LIMITS["roughness"].items():
        for name in ("studio", "no-shadow", "no-ambient"):
            old = baseline["patches"][name][region]["dxRms"]
            new = candidate["patches"][name][region]["dxRms"]
            ceiling = min(limit, (1-LIMITS["reduction"])*old) if old > limit else limit
            check(new <= ceiling, f"{name} {region} roughness {new:.3f} exceeds {ceiling:.3f}")
        for field in ("widthPx", "midpointPx"):
            delta = candidate["edges"][region][field] - baseline["edges"][region][field]
            check(abs(delta) <= LIMITS["edgeDriftPx"], f"{region} shadow {field} drift {delta:+.3f}")
    for label, step in candidate["step"].items():
        limit = LIMITS["parallelRms"][label.split("-")[1]]
        check(step["parallelRms"] <= limit,
              f"{label} parallel RMS {step['parallelRms']:.4f} exceeds {limit:.2f}")
        check(step["parallelP95"] <= LIMITS["parallelP95"],
              f"{label} parallel P95 {step['parallelP95']} exceeds {LIMITS['parallelP95']}")
        split = label.startswith("split-")
        if split:
            check(all(70 <= q <= 180 for q in step["clearRGB"]), f"{label} missing direct or ambient light")
        for side, values in step["sides"].items():
            near = values["nearDropRGB"][1]
            check(near >= LIMITS["nearDrop"], f"{label} {side} weak contact {near:.3f}")
            check(near-values["middleDropG"] >= LIMITS["falloff"], f"{label} {side} missing falloff")
            check(values["farMaxAbsRGB"] <= LIMITS["farError"], f"{label} {side} distant halo")
            if split:
                check(values["redMaxAbs"] <= LIMITS["redError"], f"{label} {side} attenuated direct red")
    rms = candidate["coverageRms"]
    check(rms["1.5x"] <= LIMITS["coverageRatio"] * rms["1x"], "insufficient slanted-edge improvement")
    check(rms["1.5x"] <= baseline["coverageRms"]["1.5x"] + LIMITS["coverageRegression"],
          "slanted edge degraded from baseline")
    return failures


def summary(role, metrics):
    dx = [metrics["patches"]["studio"][k]["dxRms"] for k in PATCHES]
    widths = [metrics["edges"][k]["widthPx"] for k in EDGES]
    print(f"{role}  sphere/wheel roughness {dx[0]:.3f}/{dx[1]:.3f}  "
          f"shadow widths {widths[0]:.3f}/{widths[1]:.3f} px  drops {metrics['shadowDrops']}  "
          f"card changes {metrics['cardChanges']}")
    for tag in SCALES:
        ambient, split = (metrics["step"][mode+"-"+tag] for mode in ("ambient", "split"))
        drops = [min(v["nearDropRGB"][1] for v in step["sides"].values()) for step in (ambient, split)]
        print(f"  {tag}  min ambient/split green drop "
              f"{drops[0]:.3f}/{drops[1]:.3f}"
              f"  parallel RMS {ambient['parallelRms']:.3f}/{split['parallelRms']:.3f}"
              f"  P95 {ambient['parallelP95']}/{split['parallelP95']}"
              f"  max red change {max(v['redMaxAbs'] for v in split['sides'].values())}  "
              f"slanted-edge RMS {metrics['coverageRms'][tag]:.3f}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("baseline", type=Path, help="0.14 meridian-cli")
    parser.add_argument("candidate", type=Path, help="Candidate meridian-cli")
    parser.add_argument("output", type=Path, help="New results directory for one adapter")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--hardware", action="store_true", help="Require a hardware adapter")
    mode.add_argument("--warp", dest="hardware", action="store_false", help="Require software (default)")
    parser.set_defaults(hardware=False)
    options = parser.parse_args()
    # The isolated QA copy and the release tool share this same repository fixture.
    relative = Path("docs/checks/studio.meridian")
    studio = next((p/relative for p in Path(__file__).resolve().parents if (p/relative).is_file()), None)
    if not studio or not all(path.is_file() for path in (options.baseline, options.candidate)):
        parser.error("Both CLI files and docs/checks/studio.meridian are required")
    output = options.output.resolve()
    try:
        output.mkdir(parents=True, exist_ok=False)
    except OSError:
        parser.error("Use a new, writable output directory")
    report = dict(status="error", protocol="Meridian Cinematic contact 0.15", limits=LIMITS,
                  requested="hardware" if options.hardware else "software",
                  regions=dict(patches=PATCHES, edges=EDGES, card=CARD, shadowProbes=CONTACTS),
                  units="8-bit output codes, edge positions in pixels, half-open rectangles",
                  strips=dict(near=[2, 8], middle=[9, 14], far=[23, 31], length=32), runs={})
    try:
        inputs = output / "inputs"
        sizes = fixtures(inputs, studio)
        report["inputs"] = {path.name: digest(path) for path in sorted(inputs.iterdir())}
        reference = coverage_reference()
        report["coveragePixels"] = len(reference)
        for role in ("baseline", "candidate"):
            run = report["runs"][role] = {}
            print(f"Capturing {role} ({len(sizes)} frames)", flush=True)
            images = capture(getattr(options, role).resolve(), inputs, output/role, sizes, options.hardware, run)
            require(run["device"] == report["runs"]["baseline"]["device"], "Adapter/backend mismatch")
            run["realisticRgbSha256"] = hashlib.sha256(images["realistic"].tobytes()).hexdigest()
            run["metrics"] = measure(images, reference)
            summary(role, run["metrics"])
            del images
        old, new = report["runs"]["baseline"], report["runs"]["candidate"]
        failures = assess(old["metrics"], new["metrics"])
        if old["realisticRgbSha256"] != new["realisticRgbSha256"]:
            failures.append("Realistic control RGB changed")
        report.update(status="fail" if failures else "pass", failures=failures)
    except (Invalid, OSError, ValueError, KeyError, TypeError) as exc:
        report["error"] = str(exc) if isinstance(exc, Invalid) else f"Invalid input or result ({type(exc).__name__})"
    try:
        save(output / "report.json", report)
    except OSError:
        print("Failed to write report.json", file=sys.stderr)
        return 2
    if report["status"] == "error":
        print(report["error"], file=sys.stderr)
        return 2
    for failure in failures:
        print("FAIL", failure)
    print(report["status"].upper(), "report.json")
    return int(bool(failures))


if __name__ == "__main__":
    raise SystemExit(main())
