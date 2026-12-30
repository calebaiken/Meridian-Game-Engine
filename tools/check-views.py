"""Check all six Meridian camera modes against independent image-space landmarks."""
import argparse
import json
import math
from pathlib import Path
import subprocess
import tempfile

from PIL import Image

WIDTH, HEIGHT = 320, 200
CASES = [
    ("2D", "free", [(2, 0, 0), (0, 2, 0), (-2, -2, 0)]),
    ("2.5D", "free", [(2, 0, 0), (0, 2, 0), (-2, -2, 3)]),
    ("2.5D", "isometric", [(2, 0, 0), (0, 2, 0), (0, 0, 2)]),
    ("3D", "free", [(2, 0, 0), (0, 2, 0), (-2, -2, 3)]),
    ("3D", "isometric", [(2, 0, 0), (0, 2, 0), (0, 0, 2)]),
    ("3D", "topDown", [(2, 0, 0), (-2, 0, -2), (0, 0, 2)]),
]


def project(dimension, view, point):
    x, y, z = point
    if view == "topDown":
        x, y = x, z
    elif view == "isometric":
        if dimension == "2.5D":
            x, y = (x - y) / math.sqrt(2), (x + y - 2 * z) / math.sqrt(6)
        else:
            x, y = (x + z) / math.sqrt(2), (-x + 2 * y + z) / math.sqrt(6)
    elif dimension != "2D":
        x, y = 10 * x / (10 + z), 10 * y / (10 + z)
    return WIDTH / 2 + HEIGHT * x / 10, HEIGHT / 2 - HEIGHT * y / 10


def centroids(path):
    with Image.open(path) as frame:
        if frame.size != (WIDTH, HEIGHT) or frame.format != "PNG":
            raise ValueError(f"Unexpected image {path.name}")
        data = frame.convert("RGB").tobytes()
    hits = [[0, 0, 0] for _ in range(3)]
    for i in range(0, len(data), 3):
        rgb = data[i:i + 3]
        peak = max(rgb)
        if peak < 135 or sum(rgb) - peak > 80:
            continue
        bucket = hits[rgb.index(peak)]
        bucket[0] += 1
        bucket[1] += (i // 3) % WIDTH + 0.5
        bucket[2] += (i // 3) // WIDTH + 0.5
    if min(n for n, _, _ in hits) < 16:
        raise RuntimeError(f"{path.name} missing a landmark: {hits}")
    return [(x / n, y / n) for n, x, y in hits]


def verify(cli, output):
    output.mkdir(parents=True, exist_ok=False)
    report = []
    with tempfile.TemporaryDirectory(prefix="Meridian-views-") as tmp:
        scene = Path(tmp) / "Landmarks.meridian"
        for mode, view, points in CASES:
            fixture = {
                "version": 1, "dimension": mode, "style": "clean",
                "camera": {"view": view, "position": [0, 0, -10], "target": [0, 0, 0],
                           "span": 10, "fov": math.degrees(2 * math.atan(0.5))},
                "environment": {"background": [0, 0, 0], "shadows": False},
                "materials": [{"id": 1, "unlit": True}],
                "entities": [{"id": n + 1, "material": 1, "shape": "sphere",
                              "color": [int(i == n) for i in range(3)],
                              "position": p, "size": [.5, .5, .5], "detailPixels": .25}
                             for n, p in enumerate(points)]}
            scene.write_text(json.dumps(fixture), encoding="utf-8")
            path = output / f"{mode}-{view}.png"
            run = subprocess.run([cli, "render", scene, "--width", str(WIDTH), "--height",
                                  str(HEIGHT), "--warp", "--out", path], capture_output=True,
                                 creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0), timeout=30)
            if run.returncode:
                raise RuntimeError(run.stderr.decode("utf-8", "replace"))
            data = json.loads(run.stdout)
            detail = data["lastFrame"]["curves"]
            if (not data["software"] or detail["meshes"] != 3 or detail["clipped"]
                    or detail["saturated"] or not 6 <= detail["minSegments"] <= detail["maxSegments"] <= 128):
                raise RuntimeError(f"Unexpected {path.name} render: {detail}")
            projected = [project(mode, view, p) for p in points]
            observed = centroids(path)
            errors = [math.dist(a, b) for a, b in zip(projected, observed)]
            print(f"{mode:4} {view:10} peak center error {max(errors):.4f} px, "
                  f"{detail['minSegments']} to {detail['maxSegments']} segments")
            if max(errors) > 0.9:
                raise RuntimeError(f"{path.name}: expected {projected}, observed {observed}")
            report.append(dict(dimension=mode, view=view, adapter=data["adapter"],
                               expected=projected, measured=observed, errors=errors, curves=detail))
    (output / "measurements.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    parser.add_argument("output", type=Path, help="New directory for PNGs and measurements")
    options = parser.parse_args()
    verify(options.cli.resolve(strict=True), options.output.resolve())
