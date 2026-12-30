"""Compare an optical bench PNG with a continuous circular pupil. Requires Pillow.

After tools/check-lens.py generates scenes in qa/lens-01, measure frame 7 at 16 fps
  meridian-cli render qa/lens-01/rack.meridian --out bench.png --width 960 --height 540 --time 0.4375 --fps 16 --shutter 180 --samples 32 --lens-samples 8
  meridian-cli render qa/lens-01/pinhole.meridian --out bench-sharp.png --width 960 --height 540 --time 0.4375
  python tools/check-pupil.py bench.png --time 7/16 --samples 32 --lens-samples 8 --sharp bench-sharp.png

For check-lens.py's preview.png use --samples 1 --lens-samples 32. Its small
sharp.png is unsuitable. A new 960x540 pinhole is needed only for contrast.
RMS and absolute P95 pool the 2 m and 6 m spoke interiors. Hubs, bezels and
other scenes are outside this model. Counts are supplied by the caller.
Shutter count sets the midpoint times. Lens count only labels the finite render.
Exit 0 for measurement or passing limits, 1 for failed limits, 2 for invalid input.
"""

import argparse
from fractions import Fraction
from functools import lru_cache
import json
import math
from pathlib import Path
from statistics import pstdev

from PIL import Image


SIZE = (960, 540)
CENTERS = ((165, 270), (480, 219), (783, 168))
TIME = Fraction(7, 16)
HALF = math.pi / 32  # 16 light sectors, each half the angular period.


def read(path):
    with Image.open(path) as image:
        if image.format != "PNG" or image.size != SIZE:
            raise ValueError(f"{path.name}: expected an uncropped 960x540 PNG")
        return image.convert("L")


def scene_light(code):
    # Invert the Realistic curve in engine/shaders/scene.hlsl at exposure 1.
    # Both inks are above the toe of the sRGB transfer function.
    y = ((code + .055) / 1.055) ** 2.4
    a, b = 2.51 - 2.43 * y, .03 - .59 * y
    return (math.sqrt(b*b + .56*a*y) - b) / (2*a)


BLACK, WHITE = scene_light(.105), scene_light(.925)


def radii(samples, depth):
    # The 180 degree shutter is half a frame wide. The focus track smoothsteps
    # from 2 to 3 meters over frames 2..7, then holds through frame 8.
    focal = SIZE[1] / (2 * math.tan(math.radians(12.5)))
    for i in range(samples):
        frame = float(TIME) * 16 + .5 * ((i + .5) / samples - .5)
        u = min(1., (frame - 2) / 5)
        focus = 2 + u*u*(3 - 2*u)
        yield .070 * focal * abs(1 / focus - 1 / depth)


def segment(t):
    """Fraction of disk on one side of a line at signed distance t in radii."""
    if abs(t) >= 1:
        return float(t > 0)
    return .5 + (math.asin(t) + t * math.sqrt(1 - t*t)) / math.pi


def reference(x, y, pupil):
    r = math.hypot(x, y)
    theta = (math.atan2(y, x) + 2*HALF) % (4*HALF) - 2*HALF
    # At r >= 27 px the blur radius stays below 14.28 px, reaching at most
    # two neighboring sectors per side. All footprints stay between the
    # 8.7 px hub and the spoke ends at 85.5 px.
    area = 0.
    for k in range(-2, 3):
        lo = r * math.sin(theta + (4*k - 1)*HALF)
        hi = r * math.sin(theta + (4*k + 1)*HALF)
        area += sum(segment(hi / radius) - segment(lo / radius) for radius in pupil)
    c = BLACK + (WHITE - BLACK) * area / len(pupil)
    tone = c * (2.51*c + .03) / (c * (2.43*c + .59) + .14)
    return 255 * (1.055 * tone ** (1/2.4) - .055)


def measure(image, samples, sharp):
    offsets = [(x, y) for y in range(-68, 68) for x in range(-68, 68)
               if 27 <= math.hypot(x + .5, y + .5) <= 68]
    errors, spans = [], {}
    pixels = image.load()
    # Reflections and x/y exchange preserve the ideal star, including half-pixel centers.
    code = lru_cache(maxsize=None)(reference)
    for depth, (cx, cy) in ((2, CENTERS[0]), (6, CENTERS[2])):
        pupil = tuple(radii(samples, depth))
        spans[str(depth)] = [round(min(pupil), 6), round(max(pupil), 6)]
        for x, y in offsets:
            a, b = sorted((abs(x + .5), abs(y + .5)))
            errors.append(abs(pixels[cx+x, cy+y] - code(a, b, pupil)))
    errors.sort()
    rank = .95 * (len(errors) - 1)
    i = int(rank)
    result = {
        "reference": {"model": "continuous uniform circular pupil, linear-light sector overlap",
                      "fixture": "tools/check-lens.py rack.meridian", "size": SIZE,
                      "timeSeconds": float(TIME), "fps": 16, "shutterDegrees": 180,
                      "apertureMm": 140, "verticalFovDegrees": 25, "centersPx": CENTERS,
                      "lightSectors": 16, "unlitSrgb": [.105, .925], "pooledDepthsM": [2, 6],
                      "annulusPx": [27, 68], "blurRadiusPxByDepthM": spans,
                      "scope": "ideal spoke interiors only, excludes hubs, rims and finite mesh thickness"},
        "pooledPixels": len(errors), "units": "8-bit luma levels for RMS and absolute P95",
        "rms": math.sqrt(math.fsum(e*e for e in errors) / len(errors)),
        "p95": errors[i] + (rank - i) * (errors[i+1] - errors[i]),
    }
    if sharp is not None:
        cx, cy = CENTERS[1]

        def contrast(src):
            px = src.load()
            return pstdev(px[cx+x, cy+y] for x, y in offsets)

        baseline = contrast(sharp)
        if baseline == 0:
            raise ValueError("Sharp reference lacks central contrast")
        result["centerContrast"] = contrast(image) / baseline
        result["reference"]["centerContrast"] = "3 m luma standard deviation divided by sharp, same annulus"
    return result


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("image", type=Path, help="Optical bench render")
    p.add_argument("--samples", "--time-samples", type=int, default=1, help="Shutter samples, 1..32 (default 1)")
    p.add_argument("--lens-samples", type=int, default=8, help="Pupil samples, 2..64 (default 8)")
    p.add_argument("--time", default="7/16", help="Fixed sample time, 7/16 or 0.4375 seconds")
    p.add_argument("--sharp", type=Path, help="960x540 pinhole PNG for the middle-star contrast ratio")
    p.add_argument("--max-rms", type=float, help="Optional maximum pooled RMS in luma levels")
    p.add_argument("--max-p95", type=float, help="Optional maximum 95th percentile of absolute error")
    p.add_argument("--min-contrast", type=float, help="Optional minimum ratio of center luma standard deviations")
    args = p.parse_args()
    try:
        if Fraction(args.time) != TIME:
            p.error("This reference is defined only at 7/16 seconds")
    except (ValueError, ZeroDivisionError):
        p.error("Time must be 7/16 or 0.4375 seconds")
    if not (1 <= args.samples <= 32 and 2 <= args.lens_samples <= 64 and args.samples * args.lens_samples <= 256):
        p.error("Expected 1..32 shutter samples, 2..64 pupil samples and at most 256 views")
    if args.min_contrast is not None and args.sharp is None:
        p.error("--min-contrast requires --sharp")
    limits = {name: n for name, n in (("rms", args.max_rms), ("p95", args.max_p95),
                                      ("centerContrast", args.min_contrast)) if n is not None}
    if any(not math.isfinite(n) or n < 0 for n in limits.values()):
        p.error("Limits must be finite and nonnegative")
    try:
        report = measure(read(args.image), args.samples, read(args.sharp) if args.sharp else None)
    except (OSError, ValueError) as error:
        p.error(str(error))
    report.update(image=args.image.name, samples=args.samples, lensSamples=args.lens_samples)
    if args.sharp:
        report["sharp"] = args.sharp.name
    if limits:
        report["limits"] = limits
        report["passed"] = all(report[k] >= v if k == "centerContrast" else report[k] <= v
                               for k, v in limits.items())
    print(json.dumps(report, indent=2, allow_nan=False))
    return 0 if report.get("passed", True) else 1


if __name__ == "__main__":
    raise SystemExit(main())
