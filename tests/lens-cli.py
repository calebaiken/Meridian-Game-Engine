"""Exercise a built Meridian CLI with --warp. On Linux use a private Xvfb display."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile


def require(ok, reason):
    if not ok:
        raise AssertionError(reason)


def counts(report, **expected):
    for key, value in expected.items():
        actual = report[key]
        require(type(actual) is int and actual == value, f"{key}: expected {value}, got {actual!r}")


def triangle():
    """A single translated triangle. All pupil positions share its pose at each time."""
    data = struct.pack("<17f", -1, -1, 0, 0, 1, 0, 1, -1, 0, 0, 1, 0, 0, 0, .25, 0, 0)
    model = {
        "asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0}],
        "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "material": 0}]}],
        "materials": [{"doubleSided": True}], "buffers": [{"byteLength": len(data)}],
        "bufferViews": [{"buffer": 0, "byteOffset": offset, "byteLength": length}
                        for offset, length in ((0, 36), (36, 8), (44, 24))],
        "accessors": [
            {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
             "min": [-1, -1, 0], "max": [1, 1, 0]},
            {"bufferView": 1, "componentType": 5126, "count": 2, "type": "SCALAR",
             "min": [0], "max": [1]},
            {"bufferView": 2, "componentType": 5126, "count": 2, "type": "VEC3"}],
        "animations": [{"samplers": [{"input": 1, "output": 2}],
                        "channels": [{"sampler": 0, "target": {"node": 0, "path": "translation"}}]}],
    }
    doc = json.dumps(model, separators=(",", ":")).encode()
    doc += b" " * (-len(doc) % 4)
    chunks = struct.pack("<I4s", len(doc), b"JSON") + doc + struct.pack("<I4s", len(data), b"BIN\0") + data
    return struct.pack("<4sII", b"glTF", 2, 12 + len(chunks)) + chunks


def check(cli, root):
    launches = 0
    env = dict(os.environ, DXVK_LOG_LEVEL="error", DXVK_LOG_PATH="none", SDL_AUDIODRIVER="dummy")

    def write(name, doc):
        (root / name).write_text(json.dumps(doc, allow_nan=False), encoding="utf-8")
        return name

    def inventory():
        return {p.name: hashlib.sha256(p.read_bytes()).digest() for p in root.iterdir()}

    def invoke(*words, out=None, reject=False):
        nonlocal launches
        before = inventory()
        args = [cli, *map(str, words)]
        if out:
            args.extend(("--out", root / out))
        process = subprocess.run(args, cwd=root, env=env, stdin=subprocess.DEVNULL, capture_output=True,
                                 creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0), timeout=35)
        launches += 1
        diagnostic = f"{args[1:]} returned {process.returncode}: {process.stderr[-900:]!r}"
        require(process.returncode == int(reject), diagnostic)
        require(not (process.stdout if reject else process.stderr), diagnostic)
        report = json.loads(process.stderr if reject else process.stdout)
        require(report["ok"] is (not reject), diagnostic)
        after = inventory()
        if reject:
            require(isinstance(report["error"], str) and report["error"].strip(), diagnostic)
        elif out:
            target = root / out
            require(out not in before and target.stat().st_size and Path(report["output"]) == target,
                    f"Wrong export destination for {out}")
            del after[out]
        require(before == after, f"Unexpected output or modified input after {args[1:]}")
        return report

    schema = invoke("schema")
    require(schema["playback"]["player"] == ("MeridianPlayer.exe" if os.name == "nt" else "MeridianPlayer"),
            "Incorrect native player name")
    for command in ("render", "movie"):
        require(any(line.startswith(f"meridian-cli {command} ") and "--lens-samples" in line
                    for line in schema["usage"]), f"Missing {command} lens help")
    lens = schema["lens"]
    counts(lens, minSamples=2, maxSamples=64, defaultSamples=8, maxExposureViews=256)
    for key, expected in (("minApertureMm", 0), ("maxApertureMm", 250), ("defaultApertureMm", 0),
                          ("minFocusMeters", .05), ("maxFocusMeters", 3500), ("defaultFocusMeters", 5)):
        require(type(lens[key]) in (float, int) and lens[key] == expected, f"Invalid schema.lens.{key}")

    camera = {"position": [0, 0, -5], "target": [0, 0, 0], "fov": 60, "span": 6}
    scene = {"version": 1, "dimension": "3D", "style": "clean", "duration": .25, "camera": camera,
             "environment": {"background": [0, 0, 0], "shadows": False},
             "materials": [{"id": 1, "unlit": True}],
             "entities": [{"id": 1, "material": 1, "color": [1, 1, 1], "size": [2, 2, .2]}]}
    old = write("legacy.meridian", scene)
    for defaults in (schema["sceneDefaults"], invoke("inspect", old)["scene"]):
        require(defaults["camera"]["apertureMm"] == 0 and defaults["camera"]["focusMeters"] == 5,
                "A legacy camera must expand to a sharp camera focused at five metres")
    active = "Focus \u0394.meridian"
    optics = {"apertureMm": 200, "focusMeters": 1.25}
    patch = write("lens.json", [{"op": "replace", "path": "/camera/" + k, "value": v}
                                for k, v in optics.items()])
    invoke("patch", old, patch, out=active)
    actual = invoke("inspect", active)["scene"]["camera"]
    require(all(actual[k] == v for k, v in optics.items()), "Lens patch did not survive a save")
    track = [{"time": 0, "camera": camera}, {"time": .125, "camera": dict(camera, **optics), "cut": True}]
    keyed = "cut.meridian"
    invoke("patch", old, write("keys.json", {"keys": track}), out=keyed)
    saved = json.loads((root / keyed).read_bytes())
    require(not optics.keys() & saved["keys"][0]["camera"].keys(), "Redundant default lens on disk")
    keys = invoke("inspect", keyed)["scene"]["keys"]
    require(keys[0]["camera"]["apertureMm"] == 0 and keys[1]["camera"]["apertureMm"] == 200 and
            keys[1]["camera"]["focusMeters"] == 1.25, "Camera key optics lost")

    for aperture, focus in ((0, .05), (250, 3500)):
        invoke("validate", write("edge.json", dict(scene, camera={"apertureMm": aperture, "focusMeters": focus})))
    # Test the double input limits before conversion can round to a permitted float.
    for field, value in (("apertureMm", -1e-50), ("apertureMm", 250.000001), ("apertureMm", "1"),
                         ("focusMeters", .0499999999), ("focusMeters", 3500.000001),
                         ("focusMeters", False), ("apertureMM", 12)):
        edit = [{"op": "add", "path": "/camera/" + field, "value": value}]
        invoke("patch", old, write("bad.json", edit), out="invalid.meridian", reject=True)
    edit = [{"op": "replace", "path": "/keys/1/camera/focusMeters", "value": 0}]
    invoke("patch", keyed, write("bad.json", edit), out="invalid.meridian", reject=True)

    for command, suffix in (("render", "png"), ("movie", "mp4")):
        target = "invalid." + suffix
        for values in ((), ("1",), ("65",), ("2.5",), ("2", "--lens-samples", "3")):
            invoke(command, old, "--warp", "--lens-samples", *values, out=target, reject=True)
        # The first instant is sharp, but a later perspective key opens the pupil.
        error = invoke(command, keyed, "--warp", "--samples", 5, "--lens-samples", 64,
                       out=target, reject=True)
        require("256" in error["error"], "Expected the full-track view budget check")
    invoke("render", active, "--warp", "--fps", 24, "--lens-samples", 8, out="rate.png", reject=True)
    print(f"{launches} schema, scene and validation calls passed", flush=True)

    def export(source, name, *options, requested=8, effective=None, samples=1, times=None, total=None,
               views=None, animated=False):
        movie = name.endswith(".mp4")
        width, height = (320, 180) if movie else (96, 64)
        result = invoke("movie" if movie else "render", source, "--warp", "--width", width,
                        "--height", height, *options, out=name)
        data = (root / name).read_bytes()
        frames = 6 if movie else 1
        times = samples if times is None else times
        effective = requested if effective is None else effective
        views = times * effective if views is None else views
        counts(result, width=width, height=height, bytes=len(data), frames=frames, samples=samples,
               lensSamples=requested, sampleFrames=frames * times,
               renderedViews=total if total is not None else frames * views)
        require(result["software"] is True, f"{name}: software rendering requested")
        # One pose for each sampled time, three packed 48-byte vertices per pose.
        poses = times if animated else 0
        counts(result["lastFrame"], exposureSamples=times, lensSamples=effective, exposureViews=views,
               exposurePoses=poses, exposureAnimatedBytes=poses * 3 * 48)
        if movie:
            require(data[4:8] == b"ftyp" and all(tag in data for tag in (b"mdat", b"moov", b"avc1")),
                    "Expected a finalized H.264 MP4")
            counts(result, fps=24)
        else:
            require(data.startswith(b"\x89PNG\r\n\x1a\n") and data[12:16] == b"IHDR"
                    and struct.unpack_from(">II", data, 16) == (width, height) and data[-8:-4] == b"IEND",
                    f"{name}: invalid PNG signature or dimensions")
        return data

    sharp = export(old, "sharp.png", effective=1)
    require(export(old, "unused.png", "--lens-samples", 64, requested=64, effective=1) == sharp,
            "A zero aperture must ignore pupil quality")
    opened = export(active, "active.png")
    require(opened != sharp, "The defocused and sharp calibration plates are identical")
    require(export(keyed, "before.png", "--time", .124, effective=1) == sharp, "Cut opened early")
    require(export(keyed, "at.png", "--time", .125) == opened, "Cut did not select incoming optics")
    # The first tap sees a closing pupil. The centre and last tap are sharp.
    # The effective maximum is four, even though the last tap draws once.
    closing = write("closing.meridian", dict(scene, keys=[
        {"time": 0, "camera": dict(camera, **optics)}, {"time": .125, "camera": camera}]))
    export(closing, "closing.png", "--time", .125, "--samples", 3, "--lens-samples", 4,
           requested=4, samples=3, views=4 + 1 + 1)
    export(active, "collapsed.png", "--shutter", 0, "--samples", 32, "--lens-samples", 64,
           requested=64, samples=32, times=1)
    export(active, "cap.png", "--samples", 4, "--lens-samples", 64, requested=64, samples=4)
    export(active, "ortho.png", "--lens-samples", 64, "--view", "topDown", "--samples", 5,
           requested=64, effective=1, samples=5)

    (root / "triangle.glb").write_bytes(triangle())
    entity = {"id": 1, "shape": "model", "path": "triangle.glb", "animation": {"clip": 0}}
    model = write("model.meridian", dict(scene, camera=dict(camera, **optics), entities=[entity]))
    for n in (2, 8):
        export(model, f"model-{n}.png", "--lens-samples", n, "--samples", 3, "--time", .1,
               requested=n, samples=3, animated=True)
    print("Sharp, aperture, camera cut, view budget and animation counters passed", flush=True)

    # Six frames at 24 fps. Three sharp frames and three with three views per time.
    export(keyed, "focus.mp4", "--samples", 2, "--fps", 24, "--lens-samples", 3,
           samples=2, requested=3, total=3 * 2 + 3 * 2 * 3)
    invoke("render", old, "--warp", "--lens-samples", 4, out="active.png", reject=True)
    invoke("movie", old, "--warp", "--lens-samples", 4, out="focus.mp4", reject=True)
    missing = write("missing.meridian", dict(scene, camera=dict(camera, **optics),
                                             entities=[dict(entity, path="missing.glb")]))
    for command, suffix in (("render", "png"), ("movie", "mp4")):
        invoke(command, missing, "--warp", "--width", 320, "--height", 180, "--lens-samples", 2,
               out="partial." + suffix, reject=True)
    print(f"{launches} lens CLI calls passed. Movie reported 6 frames, 12 times, 24 views.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="Meridian lens ") as temp:
        check(args.cli.resolve(strict=True), Path(temp).resolve())
