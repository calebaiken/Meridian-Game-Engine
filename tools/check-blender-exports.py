"""Check three pinned local Khronos exports. See docs/blender.md for input provenance."""
from argparse import ArgumentParser
from hashlib import sha256
import json
from math import isclose, sqrt
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

# File digest, rendered primitive count, vertex count, triangle count, image bytes,
# optional features unsupported by this version of the loader.
CASES = {
    "AnimatedColorsCube": (
        "995bb9db5bd011b64bc9fc2235c60e5455e2931e509db5e715b4d20afc5ba71e",
        4, 96, 48, 0, [],
    ),
    "AnisotropyDiscTest": (
        "649b47c896f078fa56070f0ddaf07c57d6a7d109324acdd7d9f2d6748d9842ec",
        12, 3279, 2788, 0, ["KHR_materials_anisotropy"],
    ),
    "NegativeScaleTest": (
        "ea8c41fd0630f03adcf7a5c06bf86d7b850fa510b6f07cc51eb1fccc205a50f2",
        11, 3958, 7724, 2097152, [],
    ),
}


def invoke(args):
    output = subprocess.run(args, capture_output=True, check=True, timeout=30,
                            creationflags=subprocess.CREATE_NO_WINDOW)
    return json.loads(output.stdout)


# Time, horizontal center, red, green and blue from the pinned translation and
# color keys. The final half second holds the last color after its 151st key.
KEYS = (
    (0, -3, .8, .02, .02), (.25, -1.5, .41, .41, .02), (.5, 0, .02, .8, .02),
    (1.25, 1.5, .02, .41, .41), (1.5, 3, .02, .02, .8), (2.25, 0, .02, .8, .02),
    (2.5, -3, .8, .02, .02), (3, -3, .8, .02, .02),
)


def check_colors(cli, asset):
    for time, _, r, g, b in KEYS:
        pose = invoke([cli, "inspect-model", asset, "--clip", "0", "--time", str(time)])["pose"]
        colors = pose["baseColors"]
        if pose["time"] != time or len(colors) != 1 or colors[0]["mesh"] != 0:
            raise ValueError(f"Unexpected targets or time at {time} s")
        actual = colors[0]["baseColorFactor"]
        if len(actual) != 4 or any(not isclose(x, y, abs_tol=1e-6)
                                   for x, y in zip(actual, (r, g, b, 1))):
            raise ValueError(f"Unexpected linear base color {actual} at {time} s")
    print("Eight motion and color samples matched, including the hold through 3 s.")


def check_render(cli, asset, renderer):
    # Optional, requires Pillow. Use a separate scene without changing the GLB.
    from PIL import Image
    model = dict(id=1, shape="model", path=str(asset.resolve()), size=[8, 5, 2],
                 color=[1, 1, 1], animation=dict(clip=0, loop=False))
    scene = dict(version=1, dimension="3D", style="clean", duration=3, entities=[model],
                 camera=dict(position=[0, 0, -10], target=[0, 0, 0], fov=48),
                 environment=dict(intensity=0, ambient=1, shadows=False, background=[0, 0, 0]))

    def srgb(c):
        return round(255 * (1.055 * c ** (1 / 2.4) - .055))

    def probe(image, x, y, channels):
        # 512x320, 48 degree vertical FOV. Each test region is well inside a
        # known visible face and clear of antialiasing or the background.
        expected = tuple(map(srgb, channels))
        for dx in (-3, 0, 3):
            for dy in (-3, 0, 3):
                p = (round(256 + x * 36) + dx, round(160 - y * 36) + dy)
                actual = image.getpixel(p)
                if max(abs(a - b) for a, b in zip(actual, expected)) > 2:
                    raise ValueError(f"Unexpected pixel {p} at {time} s, expected {expected}, got {actual}")

    with TemporaryDirectory(prefix="Meridian-color-") as tmp:
        source = Path(tmp) / "color.meridian"
        source.write_text(json.dumps(scene), encoding="utf8")
        for i, (time, x, r, g, b) in enumerate(KEYS):
            frame = Path(tmp) / f"frame-{i}.png"
            args = [cli, "render", source, "--width", "512", "--height", "320",
                    "--time", str(time), "--out", frame]
            if renderer == "warp":
                args.append("--warp")
            result = invoke(args)
            if not result["ok"] or result["software"] != (renderer == "warp"):
                raise ValueError(f"Requested {renderer}, received {result['adapter']}")
            with Image.open(frame) as raw:
                rgb = raw.convert("RGB")
                probe(rgb, x, 1.5, (r, g, b))
                probe(rgb, -3, -1.5, (.8, .02, .02))
                probe(rgb, 0, -1.5, (.02, .8, .02))
                probe(rgb, 3, -1.5, (.02, .02, .8))
        print(f"{result['adapter']} matched 288 RGB probes on eight frames, tolerance two display codes.")


def verify(cli, folder, renderer=None):
    for name, (digest, meshes, vertices, triangles, pixels, missing) in CASES.items():
        asset = folder / (name + ".glb")
        if sha256(asset.read_bytes()).hexdigest() != digest:
            raise ValueError(f"Unexpected bytes for {name}")
        moving = name == "AnimatedColorsCube"
        args = [cli, "inspect-model", asset]
        if moving:
            args.extend(["--clip", "0", "--time", "0.25"])
        report = invoke(args)
        expected = dict(ok=True, meshCount=meshes, vertices=vertices, triangles=triangles,
                        textureCount=2 if pixels else 0, textureBytes=pixels,
                        clipCount=int(moving), skippedChannels=0,
                        unsupportedExtensions=missing, unlistedExtensions=0,
                        clips=[dict(index=0, name="Cube Animation", duration=3,
                                    channels=3, colorChannels=1, skippedChannels=0)] if moving else [])
        for key, value in expected.items():
            if report[key] != value:
                raise ValueError(f"{name} {key} expected {value}, got {report[key]}")
        if moving:
            # At 0.25 s the upper cube is centered at (-1.5,3,0), rotated 45°
            # about Y. Its z half-extent grows from 1 to sqrt(2) and the three
            # bottom cubes still determine the combined x extent.
            pose = report["pose"]
            if report["size"] != [8, 5, 2] or pose["time"] != .25 or pose["clip"] != 0:
                raise ValueError("Wrong rest dimensions or sample")
            for key, sign in (("min", -1), ("max", 1)):
                extent = [.5, .5, sqrt(.5)]
                if len(pose[key]) != 3 or any(not isclose(x, sign*y, abs_tol=1e-6)
                                              for x, y in zip(pose[key], extent)):
                    raise ValueError(f"Unexpected sampled {key} {pose[key]}")
            check_colors(cli, asset)
            if renderer:
                check_render(cli, asset, renderer)
        if sha256(asset.read_bytes()).hexdigest() != digest:
            raise ValueError(f"Input changed for {name}")
        print(name, digest, json.dumps(report, separators=(",", ":")))
    print("Verified three Khronos GLBs, import diagnostics and rotated pose bounds.")


if __name__ == "__main__":
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    parser.add_argument("folder", type=Path, help="Folder with all three unmodified .glb files")
    parser.add_argument("--render", choices=("warp", "hardware"), help="Check eight PNGs with Pillow")
    opts = parser.parse_args()
    verify(opts.cli.resolve(strict=True), opts.folder.resolve(strict=True), opts.render)
