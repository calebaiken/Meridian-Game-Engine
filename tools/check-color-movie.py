"""Verify a Meridian color animation through H.264 encode and independent decode.

Uses Ed Mackey's Animated Colors Cube (CC0). See docs/blender.md for the exact
input. Supply a local copy, FFmpeg and FFprobe. No download or editor is used.
"""
import argparse
from hashlib import sha256
import json
from math import radians, sqrt, tan
from pathlib import Path
import struct
import subprocess
import tempfile

DIGEST = "995bb9db5bd011b64bc9fc2235c60e5455e2931e509db5e715b4d20afc5ba71e"
RATE, FRAMES = 30, 90
WIDTH, HEIGHT = 320, 180  # Independent decoder downsamples the 960 x 540 export.
EYE = (3, 3.5, -12)
FOV, TARGET_Y = 35, -.42


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def run(*args):
    p = subprocess.run(args, stdin=subprocess.DEVNULL, capture_output=True,
                       creationflags=subprocess.CREATE_NO_WINDOW, timeout=120)
    if p.returncode:
        raise RuntimeError(p.stderr.decode("utf8", errors="replace"))
    return p.stdout


def reference(data):
    # This pinned file has one translation and one RGB key for each 1/60 s.
    # Read its numeric arrays independently of the Meridian sampler.
    length, = struct.unpack_from("<I", data, 12)
    document = json.loads(data[20:20+length])

    def at(accessor, index, n):
        a = document["accessors"][accessor]
        view = document["bufferViews"][a["bufferView"]]
        require(0 <= index < a["count"] and a["componentType"] == 5126, "Wrong reference stream")
        offset = 28 + length + view.get("byteOffset", 0) + a.get("byteOffset", 0)
        return struct.unpack_from(f"<{n}f", data, offset + index * view.get("byteStride", n*4))

    for i in range(FRAMES):
        key = min(2*i, 150)
        require(abs(at(9, 2*i, 1)[0] - i/RATE) < 1e-6 and
                abs(at(12, key, 1)[0] - key/60) < 1e-6, "Unexpected key spacing")
        x, y, _ = at(10, 2*i, 3)
        yield [(x, y - 1.5, at(13, key, 4)[:3]),
               (-3, -1.5, (.8, .02, .02)), (0, -1.5, (.02, .8, .02)), (3, -1.5, (.02, .02, .8))]


def project(x, y):
    # View basis built independently relative to the center of the frame.
    y -= TARGET_Y
    a, b, c = EYE
    h = sqrt(a*a + c*c)
    d = sqrt(h*h + b*b)
    z = d - (a*x + b*y)/d
    pixels = HEIGHT / (2 * tan(radians(FOV)/2) * z)
    return (int(WIDTH/2 - pixels*c*x/h), int(HEIGHT/2 - pixels*(h*y - a*b*x/h)/d))


def relative(rgb):
    return tuple(v/sum(rgb) for v in rgb)


def linear(code):
    v = code/255
    return v/12.92 if v <= .04045 else ((v + .055)/1.055)**2.4


def verify(movie, data):
    meta = json.loads(run("ffprobe", "-v", "error", "-select_streams", "v:0", "-show_entries",
                          "stream=codec_name,width,height:frame=best_effort_timestamp_time", "-of", "json", movie))
    stream, = meta["streams"]
    require(stream["codec_name"] == "h264" and (stream["width"], stream["height"]) == (960, 540),
            "Unexpected video stream")
    require(len(meta["frames"]) == FRAMES, "Unexpected number of frames")
    for i, item in enumerate(meta["frames"]):
        require(abs(float(item["best_effort_timestamp_time"])-i/RATE) < .0001, "Unexpected presentation time")
    pixels = run("ffmpeg", "-v", "error", "-threads", "1", "-i", movie, "-an",
                 "-vf", f"scale={WIDTH}:{HEIGHT}:flags=area", "-fps_mode", "passthrough",
                 "-pix_fmt", "rgb24", "-f", "rawvideo", "-")
    require(len(pixels) == WIDTH * HEIGHT * 3 * FRAMES, "Incomplete decode")
    peak = 0.0
    for i, points in enumerate(reference(data)):
        for x, y, color in points:
            cx, cy = project(x, y)
            require(2 <= cx < WIDTH-2 and 2 <= cy < HEIGHT-2, "Clipped test point")
            for dy in (-2, 0, 2):
                for dx in (-2, 0, 2):
                    index = ((i*HEIGHT + cy + dy)*WIDTH + cx + dx)*3
                    actual = [linear(v) for v in pixels[index:index+3]]
                    require(sum(actual) > .15, f"Missing colored face at frame {i}")
                    # Neutral shading can change brightness between faces.
                    # Check relative linear light, allowing chroma subsampling.
                    error = max(abs(v-w) for v, w in zip(relative(color), relative(actual)))
                    require(error <= .10, f"Wrong color at frame {i}, point {cx+dx},{cy+dy}, error {error:.5f}")
                    peak = max(peak, error)
    print(f"90 H.264 frames at 30 fps, 270 samples, 3240 RGB checks, peak linear channel share error {peak:.6f}.")


def check(cli, asset, warp=False, save=None):
    data = asset.read_bytes()
    require(sha256(data).hexdigest() == DIGEST, "Unexpected AnimatedColorsCube bytes")
    scene = dict(version=1, dimension="3D", style="clean", duration=3,
                 camera=dict(position=[EYE[0], EYE[1] + TARGET_Y, EYE[2]], target=[0, TARGET_Y, 0], fov=FOV),
                 environment=dict(background=[.085, .078, .107], intensity=1.65, ambient=.58,
                                  sunColor=[1, 1, 1], shadows=True),
                 entities=[dict(id=1, shape="model", path=str(asset.resolve()), size=[8, 5, 2],
                                color=[1, 1, 1], animation=dict(clip=0, loop=False)),
                           dict(id=2, shape="box", position=[0, -2.65, 0], size=[10, .3, 4],
                                color=[.41, .39, .46])])
    with tempfile.TemporaryDirectory(prefix="Meridian-color-film-") as folder:
        src = Path(folder)/"colors.meridian"
        movie = Path(folder)/"colors.mp4"
        src.write_text(json.dumps(scene), encoding="utf8")
        args = [cli, "movie", src, "--out", movie, "--width", "960", "--height", "540", "--fps", "30",
                "--samples", "3", "--shutter", "120"]
        if warp:
            args.append("--warp")
        result = json.loads(run(*args))
        require(result["software"] == warp and result["frames"] == FRAMES and result["sampleFrames"] == FRAMES*3,
                "Unexpected renderer or sample count")
        print(result["adapter"], movie.stat().st_size, "bytes")
        verify(movie, data)
        require(asset.read_bytes() == data, "GLB input was changed")
        if save is not None:
            with save.open("xb") as out:
                out.write(movie.read_bytes())
            print("Verified copy", sha256(save.read_bytes()).hexdigest())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    parser.add_argument("asset", type=Path)
    parser.add_argument("--warp", action="store_true")
    parser.add_argument("--save", type=Path, help="Optional new MP4 path for a verified copy")
    opts = parser.parse_args()
    check(opts.cli.resolve(strict=True), opts.asset.resolve(strict=True), opts.warp, opts.save)
