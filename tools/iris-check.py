"""Measure the visible opening of the machinist's iris with Python 3.10+.

python -B iris-check.py iris.meridian NEW_DIR --cli PATH_TO_MERIDIAN_CLI [--warp]
python -B iris-check.py iris.meridian EXISTING_DIR  # repeat measurements only
python -B iris-check.py iris.meridian EXISTING_DIR --movie iris.mp4

Each run uses 11 authored frames and 4 single-clip controls. Preserve the
PNG directory for review, including on failure. The optional 640 by 640
movie check requires FFmpeg and FFprobe. The still check uses only Python.
"""
import argparse
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import zlib


SIZE = 640
FRAMES = (20, 21, 22, 28, 35, 36, 37, 44, 50, 51, 52)  # 30 fps
CASES = [("fade", i) for i in FRAMES] + [("a", 20), ("a", 36), ("b", 36), ("b", 52)]


def require(test, reason):
    if not test:
        raise ValueError(reason)


def render(cli, scene, folder, warp):
    doc = json.loads(scene.read_bytes())
    models = [e for e in doc["entities"] if e.get("shape") == "model"]
    iris, = [e for e in models if Path(e["path"]).name.lower() == "iris.glb"]
    for model in models:
        model["path"] = str((scene.parent / model["path"]).resolve(strict=True))
    folder.mkdir()
    with tempfile.TemporaryDirectory(dir=folder) as tmp:
        sources = {"fade": scene}
        for name, clip, offset in (("a", 0, 0), ("b", 1, -.7)):
            iris["animation"] = dict(clip=clip, offset=offset, loop=False, speed=1)
            sources[name] = Path(tmp) / f"{name}.meridian"
            sources[name].write_text(json.dumps(doc), encoding="utf-8")
        for name, frame in CASES:
            out = folder / f"{name}-{frame}.png"
            args = [cli, "render", sources[name], "--time", str(frame / 30),
                    "--width", str(SIZE), "--height", str(SIZE), "--out", out]
            if warp:
                args.append("--warp")
            run = subprocess.run(args, capture_output=True, timeout=60,
                                 creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
            require(run.returncode == 0, (out.name, run.stderr[-600:]))
            report = json.loads(run.stdout)
            require(report["ok"] and report["software"] == warp and
                    abs(report["time"] - frame / 30) < 1e-6 and report["bytes"] == out.stat().st_size,
                    f"Unexpected renderer report for {out.name}")


def rgba(path):
    """Decode Meridian's non-interlaced 8-bit RGBA PNG, including all five row filters."""
    data = path.read_bytes()
    require(data[:8] == b"\x89PNG\r\n\x1a\n" and data[12:16] == b"IHDR" and
            struct.unpack_from(">IIBBBBB", data, 16) == (SIZE, SIZE, 8, 6, 0, 0, 0),
            f"Unexpected PNG format in {path.name}")
    blocks = bytearray()
    cursor = 8
    while True:
        n, kind = struct.unpack_from(">I4s", data, cursor)
        end = cursor + 8 + n
        require(zlib.crc32(data[cursor + 4:end]) == struct.unpack_from(">I", data, end)[0],
                f"CRC failure in {path.name}")
        if kind == b"IDAT":
            blocks.extend(data[cursor + 8:end])
        if kind == b"IEND":
            break
        cursor = end + 4
    raw = zlib.decompress(blocks)
    stride = 4 * SIZE
    require(len(raw) == (stride + 1) * SIZE, f"Bad row count in {path.name}")
    prior = bytearray(stride)
    image = bytearray()
    for start in range(0, len(raw), stride + 1):
        mode = raw[start]
        require(mode < 5, "Invalid PNG filter")
        row = bytearray(raw[start + 1:start + 1 + stride])
        if mode:
            for i in range(stride):
                left = row[i - 4] if i >= 4 else 0
                up = prior[i]
                if mode == 4:
                    corner = prior[i - 4] if i >= 4 else 0
                    p = left + up - corner
                    a, b, c = abs(p-left), abs(p-up), abs(p-corner)
                    base = left if a <= b and a <= c else up if b <= c else corner
                else:
                    base = left if mode == 1 else up if mode == 2 else (left + up) // 2
                row[i] = (row[i] + base) & 255
        image.extend(row)
        prior = row
    return image


def blade_plane(camera):
    """Cast pixel centers through the authored camera onto z=0 in millimeters."""
    ex, ey, ez = [1000 * v for v in camera["position"]]
    d = [1000 * v - e for v, e in zip(camera["target"], (ex, ey, ez))]
    dx, dy, dz = [v / math.hypot(*d) for v in d]
    h = math.hypot(dx, dz)
    rx, rz = dz / h, -dx / h
    f = SIZE / (2 * math.tan(math.radians(camera["fov"]) / 2))
    plane = {}
    for j in range(SIZE):
        v = (SIZE / 2 - j - .5) / f
        for i in range(SIZE):
            u = (i + .5 - SIZE / 2) / f
            z = dz + u * rz - v * rx * dy
            x = ex - ez * (dx + u * rx + v * rz * dy) / z
            y = ey - ez * (dy + v * h) / z
            if x*x + y*y < 83**2:  # well inside the fixed front lip
                # Jacobian of this inverse perspective map in mm² per pixel.
                plane[i + SIZE*j] = (x, y, (ez / f)**2 / z**3)
    return plane


def opening(name, frame):
    t = frame / 30
    a = min(1, max(0, (t - .1) / 1.6)) / 4
    b = .75 + min(1, max(0, (t - .7) / 1.6)) / 4
    u = min(1, max(0, t - .7))
    w = {"a": 0, "b": 1, "fade": u*u*(3 - 2*u)}[name]
    q = a + (b - a) * w
    beta = (1 - q)*math.acos(78.5 / 130) + q*math.acos(28.5 / 130)
    return 130*math.cos(beta) - 6, beta


def measure(image, plane, name, frame):
    # The connected ivory patch excludes isolated glints on the nickel.
    center = min(plane, key=lambda i: plane[i][0]**2 + plane[i][1]**2)
    rgb = image[4*center:4*center+3]
    require(all(abs(a-b) <= 5 for a, b in zip(rgb, (242, 228, 189))),
            f"{name}-{frame} expected ivory backing, got {tuple(rgb)}")
    pool = {i for i in plane if all(abs(image[4*i+j]-rgb[j]) <= 14 for j in range(3))}
    return measure_opening(pool, center, plane, name, frame)[0]


def measure_opening(pool, center, plane, name, frame, detail=True):
    todo = [center]
    pupil = set()
    while todo:
        i = todo.pop()
        if i in pool:
            pool.remove(i)
            pupil.add(i)
            todo.extend((i-1, i+1, i-SIZE, i+SIZE))
    # An octagon with inradius r has area 8*tan(pi/8)*r².
    area = math.fsum(plane[i][2] for i in pupil)
    measured = math.sqrt(area / (8 * math.tan(math.pi/8)))
    expected, angle = opening(name, frame)
    normals = [(math.cos(angle + k*math.pi/4), math.sin(angle + k*math.pi/4)) for k in range(4)]
    # Four pairs of opposing blade edges bound the pupil. The worst signed
    # error counts both a blocked inner point and a bright outer point.
    worst = 0
    for i, (x, y, _) in plane.items():
        excess = max(abs(nx*x + ny*y) for nx, ny in normals) - expected
        worst = max(worst, excess if i in pupil else -excess)
    if detail:
        print(f"{name:>4} {frame:2}   pupil {len(pupil):5} px   radius {measured:6.2f} mm   "
              f"predicted {expected:6.2f}   worst contour error {worst:5.2f} mm")
    # Across the 83 mm ROI, <1 mm of blade depth shifts a ray <.43 mm.
    # Cinematic's bilinear resolve reaches ~1.2 mm diagonally. Allow 2 mm
    # locally and 1.2 mm for the equivalent radius, including rasterization.
    require(worst <= 2 and abs(measured - expected) <= 1.2, f"{name}-{frame} pupil geometry")
    return measured, worst


def check_movie(movie, plane, radii):
    """Check every presentation time and opening using a separate H.264 decoder."""
    metadata = subprocess.check_output(
        ["ffprobe", "-v", "error", "-select_streams", "v", "-show_entries",
         "stream=codec_name,width,height:frame=best_effort_timestamp_time", "-of", "json", movie],
        timeout=60)
    stream = json.loads(metadata)
    require(stream["streams"] == [dict(codec_name="h264", width=SIZE, height=SIZE)],
            "Expected one 640 × 640 H.264 video track")
    stamps = [float(x["best_effort_timestamp_time"]) for x in stream["frames"]]
    require(len(stamps) == 72 and all(abs(t - i/30) < .0001 for i, t in enumerate(stamps)),
            "Expected 72 frames at 30 frames per second")
    center = min(plane, key=lambda i: plane[i][0]**2 + plane[i][1]**2)
    command = ["ffmpeg", "-nostdin", "-v", "error", "-threads", "1", "-filter_threads", "1",
               "-i", movie, "-an", "-fps_mode", "passthrough", "-pix_fmt", "gray", "-f", "rawvideo", "-"]
    peak_radius = peak_edge = peak_png = peak_step = 0.
    last_error = None
    with subprocess.Popen(command, stdout=subprocess.PIPE) as decoder:
        try:
            for i in range(len(stamps)):
                image = decoder.stdout.read(SIZE * SIZE)
                require(len(image) == SIZE * SIZE and image[center] > 185, f"Bad video frame {i}")
                # Separate the bright backing from the dark leaves by luma.
                # The independent PNG path above uses RGB proximity instead.
                pool = {k for k in plane if image[k] > 135}
                radius, edge = measure_opening(pool, center, plane, "fade", i, False)
                error = radius - opening("fade", i)[0]
                peak_radius = max(peak_radius, abs(error))
                peak_edge = max(peak_edge, edge)
                if last_error is not None:
                    peak_step = max(peak_step, abs(error - last_error))
                last_error = error
                if i in FRAMES:
                    peak_png = max(peak_png, abs(radius - radii["fade", i]))
            require(not decoder.stdout.read(1) and decoder.wait(timeout=30) == 0, "Incomplete movie decode")
        finally:
            if decoder.poll() is None:
                decoder.kill()
    print(f"72 decoded frames, peak errors in mm: radius {peak_radius:.4f}, edge {peak_edge:.4f}, "
          f"change per frame {peak_step:.4f}, difference from 11 PNG radii {peak_png:.4f}")
    require(peak_step <= .75 and peak_png <= .75, "Movie motion or opening differs from the reference")


def check(scene, folder, movie=None):
    plane = blade_plane(json.loads(scene.read_bytes())["camera"])
    radii, controls = {}, {}
    for name, frame in CASES:
        pixels = rgba(folder / f"{name}-{frame}.png")
        radii[name, frame] = measure(pixels, plane, name, frame)
        if frame in (20, 52):
            if name == "fade":
                controls[frame] = pixels
            else:
                require(controls[frame] == pixels, f"Single-clip mismatch at frame {frame}")
    mid = radii["fade", 36]
    require(radii["a", 36] - mid > 12 and mid - radii["b", 36] > 12, "Midpoint collapsed onto a clip")
    # True changes around the two seams are below .45 mm per frame.
    # Common threshold bias cancels between neighboring exposures.
    for i, j in zip(FRAMES, FRAMES[1:]):
        dr = radii["fade", i] - radii["fade", j]
        require(dr > 0, f"Non-closing aperture on frames {i} to {j}")
        if j == i + 1:
            predicted = opening("fade", i)[0] - opening("fade", j)[0]
            require(abs(dr - predicted) < .75, f"Discontinuous motion at frame {j}")
    print("Iris checks passed for 11 transition frames and 4 single-clip controls.")
    if movie:
        check_movie(movie.resolve(strict=True), plane, radii)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("scene", type=Path)
    parser.add_argument("folder", type=Path)
    parser.add_argument("--cli", type=Path)
    parser.add_argument("--movie", type=Path)
    parser.add_argument("--warp", action="store_true")
    args = parser.parse_args()
    if args.cli:
        render(args.cli.resolve(strict=True), args.scene.resolve(strict=True), args.folder.resolve(), args.warp)
    elif args.warp:
        parser.error("--warp needs --cli")
    check(args.scene, args.folder, args.movie)
