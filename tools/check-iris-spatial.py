"""Check the moving blade edges of tools/check-transition.py, using stdlib only.

  python -B tools/check-iris-spatial.py iris.meridian --predict
  python -B tools/check-iris-spatial.py iris.meridian NEW_DIR --cli PATH [--warp] [--visual]
  python -B tools/check-iris-spatial.py iris.meridian EXISTING_DIR

The exact projected polygon is the primary reference. A separate 10x10
raster per pixel checks the camera, phase and reconstruction. Optional
metal stills preserve the authored materials and are for visual review.
"""
import argparse
from hashlib import sha256
import json
import math
from pathlib import Path
import struct
import subprocess
import zlib


TIMES = (35, 36, 37)
COUNTS = (1, 4, 8, 16)
SIZE, CROP, GRID = 640, 288, 10
OFFSET = (SIZE-CROP)//2
X, Y, WIDTH = 248, 188, 144
ROI = [(x, y) for y in range(Y, Y+WIDTH) for x in range(X, X+WIDTH)]
# Positive Y points down. This table predicts phase only, never true area.
PAIRS = {4: [(34, 83), (83, -34)],
         8: [(18, 100), (39, -6), (87, -81), (106, 57)],
         16: [(12, 89), (26, -39), (39, 26), (55, -104),
              (77, 113), (89, -12), (104, 55), (113, -77)]}
TAPS = {n: [(s*x/256, s*y/256) for x, y in pairs for s in (1, -1)] for n, pairs in PAIRS.items()}
TAPS[1] = [(0, 0)]
TAPS[100] = [((x+.5)/GRID-.5, (y+.5)/GRID-.5) for y in range(GRID) for x in range(GRID)]


def require(ok, diagnostic):
    if not ok:
        raise ValueError(diagnostic)


def clip(poly, a, b, c):
    if not poly:
        return []
    result = []
    x, y = poly[-1]
    u = a*x + b*y + c
    for p, q in poly:
        v = a*p + b*q + c
        if (u <= 0) != (v <= 0):
            f = u / (u-v)
            result.append((x + f*(p-x), y + f*(q-y)))
        if v <= 0:
            result.append((p, q))
        x, y, u = p, q, v
    return result


def area(poly):
    return .5*math.fsum(y*poly[i-1][0] - x*poly[i-1][1] for i, (x, y) in enumerate(poly))


def silhouette(camera, frame):
    # Positive camera-space Z. In this ROI each blade blocks a half-plane
    # at its straight edge. Clip against BOTH faces to include side walls.
    eye = [v*1000 for v in camera["position"]]
    direction = [1000*v-e for v, e in zip(camera["target"], eye)]
    x, y, z = forward = [v / math.hypot(*direction) for v in direction]
    h = math.hypot(x, z)
    right, up = (z/h, 0, -x/h), (-x*y/h, h, -z*y/h)
    f = SIZE / (2 * math.tan(math.radians(camera["fov"])/2))
    t = frame / 30
    # These frames lie inside the linear sections of both moving clips.
    u = t - .7
    w = u*u*(3 - 2*u)
    q = (1-w)*(t-.1)/6.4 + w*(.75 + u/6.4)
    beta = (1-q)*math.acos(78.5/130) + q*math.acos(28.5/130)
    radius = 130*math.cos(beta) - 6
    poly = [(0, 0), (SIZE, 0), (SIZE, SIZE), (0, SIZE)]
    for i in range(8):
        angle = beta + i*math.pi/4
        nx, ny = math.cos(angle), math.sin(angle)
        for side in (0, .12):
            depth = (i-3.5)*.25 + side

            def line(d):
                return ((nx*eye[0] + ny*eye[1] - radius)*d[2]
                        + (depth-eye[2])*(nx*d[0] + ny*d[1]))

            a, b = line(right)/f, -line(up)/f
            poly = clip(poly, a, b, line(forward) - SIZE/2*(a+b))
    require(len(poly) == 8 and all(X+2 < x < X+WIDTH-2 and Y+2 < y < Y+WIDTH-2
                                   for x, y in poly), "Aperture outside calibration window")
    return poly


def geometry(camera, frame):
    poly = silhouette(camera, frame)
    edges = []
    for i, (x, y) in enumerate(poly):
        u, v = poly[i-1]
        length = math.hypot(x-u, y-v)
        a, b = (y-v)/length, (u-x)/length
        edges.append((a, b, -a*x-b*y))
    exact, single, near = [], set(), {}
    for i, (x, y) in enumerate(ROI):
        distances = [(a, b, a*(x+.5)+b*(y+.5)+c) for a, b, c in edges]
        d = max(row[2] for row in distances)
        if abs(d) > .72:  # half-diagonal plus rasterization tolerance
            exact.append(float(d < 0))
            continue
        square = [(-.5,-.5), (.5,-.5), (.5,.5), (-.5,.5)]
        for edge in distances:
            square = clip(square, *edge)
        exact.append(area(square))
        if sum(abs(c) < (abs(a)+abs(b))/2 for a, b, c in distances) == 1:
            single.add(i)
        near[i] = [row for row in distances if row[2] > -.72]
    require(abs(math.fsum(exact)-area(poly)) < 1e-7, "Pixel area sum disagrees with polygon")
    return exact, single, near


def occupancy(exact, near, n, pixels):
    # A phase error must not be excused as a general coverage improvement.
    # Allow uncertain hit order only for samples within 1/128 px of an edge.
    values = exact.copy() if pixels is None else pixels
    for i, edges in near.items():
        d = [max(a*x+b*y+c for a, b, c in edges) for x, y in TAPS[n]]
        if pixels is None:
            values[i] = sum(s <= 0 for s in d) / n
        else:
            low = sum(s < -1/128 for s in d) / n
            high = sum(s <= 1/128 for s in d) / n
            require(low-.02 <= values[i] <= high+.02, (n, ROI[i], "phase", values[i], low, high))
    require(all(abs(p-exact[i]) <= .02 for i,p in enumerate(values) if i not in near),
            "Aperture interior or guard changed")
    return values


def display(linear):
    y = linear*(2.51*linear+.03)/(linear*(2.43*linear+.59)+.14)
    return 12.92*y if y <= .0031308 else 1.055*y**(1/2.4)-.055


def green(path, size):
    """Read only green from the renderer's RGBA8 PNG. PNG filters act per channel."""
    stride = 1 + 4*size
    require(path.stat().st_size < stride*size*2, "Oversized input")
    data = path.read_bytes()
    require(data[:8] == b"\x89PNG\r\n\x1a\n" and data[12:16] == b"IHDR" and
            struct.unpack_from(">IIBBBBB", data, 16) == (size, size, 8, 6, 0, 0, 0), path.name)
    cursor, blocks = 8, bytearray()
    while cursor < len(data):
        n, kind = struct.unpack_from(">I4s", data, cursor)
        end = cursor+8+n
        require(zlib.crc32(data[cursor+4:end]) == struct.unpack_from(">I", data, end)[0], "PNG CRC")
        if kind == b"IDAT":
            blocks.extend(data[cursor+8:end])
        cursor = end+4
    codec = zlib.decompressobj()
    image = codec.decompress(blocks, stride*size+1)
    require(kind == b"IEND" and len(image) == stride*size and codec.eof, "PNG length")
    previous = bytes(size)
    for start in range(0, len(image), stride):
        mode = image[start]
        require(mode <= 4, "Invalid PNG filter")
        row = bytearray(image[start+2:start+stride:4])
        if mode == 2 and not any(row):
            row = previous
        elif mode:
            left = corner = 0
            for j, value in enumerate(row):
                up = previous[j]
                if mode == 4:
                    dl, du, dc = abs(up-corner), abs(left-corner), abs(left+up-2*corner)
                    base = left if dl <= du and dl <= dc else up if du <= dc else corner
                else:
                    base = left if mode == 1 else up if mode == 2 else (left+up)//2
                left = row[j] = (value+base) & 255
                corner = up
        previous = row
        yield row


def read(path, n):
    # Invert the quantized transfer via its finite forward codebook. The
    # smallest separation at 16 taps is three codes, allowing ±1 without ties.
    grid = n == 100
    scale, offset = (GRID, OFFSET) if grid else (1, 0)
    count = 1 if grid else n
    lut = {}
    for i in range(count+1):
        code = round(255*display(.5*i/count))
        for value in range(code-1,code+2):
            require(value not in lut, "Ambiguous level")
            lut[value] = i
    result = [0]*len(ROI)
    x0, y0 = (X-offset)*scale, (Y-offset)*scale
    for j, row in enumerate(green(path, CROP*GRID if grid else SIZE)):
        if not y0 <= j < y0+WIDTH*scale:
            continue
        base = (j-y0)//scale*WIDTH
        for i, value in enumerate(row[x0:x0+WIDTH*scale]):
            if value not in lut:
                raise ValueError((path.name, i+x0, j, "uncalibrated green", value))
            result[base+i//scale] += lut[value]
    return [v/n for v in result]


def rms(values):
    return math.sqrt(math.fsum(v*v for v in values)/len(values))


def compare(camera, folder):
    # Limits specified independently before evaluating these positions.
    limits = {4: (.135,.70,.190,.31,.04), 8: (.088,.50,.130,.22,.03), 16: (.058,.32,.085,.15,.02)}
    frames = {}
    for frame in TIMES:
        exact, single, near = geometry(camera, frame)
        partial = {i for i, f in enumerate(exact) if 0 < f < 1}
        require(len(partial) >= 250, "Insufficient blade samples")
        errors = {}
        for n in (*COUNTS, 100):
            stem = "grid" if n == 100 else f"mask-{n}"
            measured = None if folder is None else read(folder / f"{stem}-{frame}.png", n)
            values = occupancy(exact, near, n, measured)
            errors[n] = [v-f for v,f in zip(values, exact)]
        frames[frame] = (partial, single, errors)
        print(f"Frame {frame}, {len(partial)} partial pixels, aperture area {math.fsum(exact):.4f} px")
    print("Taps   area RMS   signed mean   adjacent RMS   single-edge peak   RMS vs grid")
    for n in (*COUNTS, 100):
        spatial, temporal, peaks, difference = [], [], [], []
        previous = None
        for partial, single, errors in frames.values():
            residual = errors[n]
            spatial.extend(residual[i] for i in partial)
            peaks.extend(abs(residual[i]) for i in partial & single)
            difference.extend(residual[i]-errors[100][i] for i in partial)
            if previous:
                region, before = previous
                temporal.extend(residual[i]-before[i] for i in partial | region)
            previous = partial, residual
        s, bias, t, p = rms(spatial), math.fsum(spatial)/len(spatial), rms(temporal), max(peaks)
        print(f"{n:4} {s:10.6f} {bias:13.6f} {t:14.6f} {p:18.6f} {rms(difference):13.6f}")
        if n == 1:
            baseline = s
        elif n == 100:
            require(s <= .045 and abs(bias) <= .025, "High-resolution control failed")
        else:
            a, ratio, b, c, d = limits[n]
            require(s <= min(a, ratio*baseline) and t <= b and p <= c and abs(bias) <= d,
                    f"Coverage failed at {n} taps")


def captures(visual):
    for frame in TIMES:
        yield "grid", frame, CROP*GRID, 1
        for n in COUNTS:
            yield f"mask-{n}", frame, SIZE, n
            if visual:
                yield f"metal-{n}", frame, SIZE, n


def render(scene, asset, out, cli, warp, visual):
    out.mkdir()
    (out / "iris.glb").write_bytes(asset)
    # Aim just above the representable .5 so a truncating or rounding
    # R11G11B10 conversion gives exactly the same half-unit green.
    model = dict(scene["entities"][0], material=1, color=[0]*3)
    plate = dict(id=2, name="Calibration plate", shape="box", color=[display(.501)]*3,
                 material=1, size=[.16,.16,.0002], position=[0,0,.0025])
    mask = dict(scene, renderScale=2/3, entities=[model, plate], materials=[dict(id=1, unlit=True)],
                environment=dict(ambient=0, intensity=0, shadows=False, bloom=0, fog=0, exposure=1))
    camera = scene["camera"]
    fov = 2*math.degrees(math.atan(CROP/SIZE * math.tan(math.radians(camera["fov"])/2)))
    docs = dict(mask=mask, grid=dict(mask, camera=dict(camera, fov=fov)))
    if visual:
        docs["metal"] = dict(scene, renderScale=2/3)
    for name, doc in docs.items():
        (out / f"{name}.meridian").write_text(json.dumps(doc, indent=2), encoding="utf-8")
    reports = {}
    for kind, frame, side, count in captures(visual):
        name = f"{kind}-{frame}.png"
        src = out / (kind.split("-")[0]+".meridian")
        cmd = [cli, "render", src, "--width", str(side), "--height", str(side), "--time", str(frame/30),
               "--spatial-samples", str(count), "--out", out/name]
        if warp:
            cmd.append("--warp")
        run = subprocess.run(cmd, timeout=120, stdin=subprocess.DEVNULL, capture_output=True,
                             creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        require(run.returncode == 0, (name, run.stderr[-700:]))
        report = json.loads(run.stdout)
        require(report["software"] == warp, "Unexpected renderer")
        report.pop("output", None)
        reports[name] = report
    (out / "reports.json").write_text(json.dumps(reports, indent=2), encoding="utf-8")


def check_reports(folder):
    data = json.loads((folder / "reports.json").read_bytes())
    adapters = set()
    for stem, frame, side, count in captures(any(key.startswith("metal-") for key in data)):
        name = f"{stem}-{frame}.png"
        report = data[name]
        stats = report["lastFrame"]
        adapters.add((report["adapter"], report["software"]))
        require(report["ok"] and report["width"] == report["height"] == side and
                report["frames"] == report["sampleFrames"] == 1 and abs(report["time"] - frame/30) < 1e-6 and
                report["bytes"] == (folder/name).stat().st_size and
                stats["internalWidth"] == stats["internalHeight"] == side and
                stats["lensSamples"] == stats["exposureSamples"] == 1 and stats["bloomPasses"] == 0 and
                stats["spatialSamples"] == stats["exposureViews"] == report["renderedViews"] ==
                report["spatialSamples"] == count, f"Unexpected renderer report for {name}")
    require(len(adapters) == 1, "Mismatched devices")
    print("Native PNG coverage", next(iter(adapters)))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("scene", type=Path)
    parser.add_argument("folder", type=Path, nargs="?")
    parser.add_argument("--cli", type=Path)
    parser.add_argument("--predict", action="store_true")
    parser.add_argument("--warp", action="store_true")
    parser.add_argument("--visual", action="store_true")
    args = parser.parse_args()
    if args.predict == bool(args.folder) or (args.cli and args.predict) or ((args.warp or args.visual) and not args.cli):
        parser.error("Use SCENE --predict, SCENE EXISTING_DIR or SCENE NEW_DIR --cli PATH [--warp] [--visual]")
    source = args.scene.read_bytes()
    asset = args.scene.with_name("iris.glb").read_bytes()
    require(sha256(source).hexdigest() == "68e2fff3b58b8d3d74686eb038e6ad501da35eb8ddadeba19820aed5d2f6e4fc" and
            sha256(asset).hexdigest() == "9f1299c8886c549372a7eb0acd5f755f53b228f4f62e3486190ed0d0b3639216",
            "Use the original files from tools/check-transition.py")
    doc = json.loads(source)
    if args.predict:
        print("Ideal sample positions only. No native measurement.")
    else:
        if args.cli:
            render(doc, asset, args.folder, args.cli.resolve(strict=True), args.warp, args.visual)
        check_reports(args.folder)
    compare(doc["camera"], args.folder)


if __name__ == "__main__":
    main()
