"""Check three pinned local Khronos exports. See docs/blender.md for input provenance."""
from argparse import ArgumentParser
from hashlib import sha256
import json
from math import isclose, sqrt
from pathlib import Path
import subprocess

# File digest, rendered primitive count, vertex count, triangle count, image bytes,
# optional features unsupported by this version of the loader.
CASES = {
    "AnimatedColorsCube": (
        "995bb9db5bd011b64bc9fc2235c60e5455e2931e509db5e715b4d20afc5ba71e",
        4, 96, 48, 0, ["KHR_animation_pointer"],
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


def verify(cli, folder):
    for name, (digest, meshes, vertices, triangles, pixels, missing) in CASES.items():
        asset = folder / (name + ".glb")
        if sha256(asset.read_bytes()).hexdigest() != digest:
            raise ValueError(f"Unexpected bytes for {name}")
        moving = name == "AnimatedColorsCube"
        args = [cli, "inspect-model", asset]
        if moving:
            args.extend(["--clip", "0", "--time", "0.25"])
        output = subprocess.run(args, capture_output=True, check=True, timeout=30,
                                creationflags=subprocess.CREATE_NO_WINDOW)
        report = json.loads(output.stdout)
        expected = dict(ok=True, meshCount=meshes, vertices=vertices, triangles=triangles,
                        textureCount=2 if pixels else 0, textureBytes=pixels,
                        clipCount=int(moving), skippedChannels=int(moving),
                        unsupportedExtensions=missing, unlistedExtensions=0,
                        clips=[dict(index=0, name="Cube Animation", duration=3,
                                    channels=2, skippedChannels=1)] if moving else [])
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
        if sha256(asset.read_bytes()).hexdigest() != digest:
            raise ValueError(f"Input changed for {name}")
        print(name, digest, json.dumps(report, separators=(",", ":")))
    print("Verified three Khronos GLBs, import diagnostics and rotated pose bounds.")


if __name__ == "__main__":
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    parser.add_argument("folder", type=Path, help="Folder with all three unmodified .glb files")
    opts = parser.parse_args()
    verify(opts.cli.resolve(strict=True), opts.folder.resolve(strict=True))
