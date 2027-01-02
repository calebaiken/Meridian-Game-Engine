"""Check box bevel authoring and collider independence without a display."""
import argparse
import json
import math
import os
from pathlib import Path
import subprocess
import tempfile


def require(condition, reason):
    if not condition:
        raise AssertionError(reason)


def check(cli, root):
    env = os.environ.copy()
    for name in ("DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY", "XDG_RUNTIME_DIR"):
        env.pop(name, None)
    env.update(SDL_VIDEODRIVER="unavailable", SDL_AUDIODRIVER="unavailable")
    calls = 0

    def write(name, value):
        (root / name).write_text(json.dumps(value, allow_nan=False), encoding="utf-8")
        return name

    def inventory():
        return {p.name: (p.stat().st_mtime_ns, p.read_bytes()) for p in root.iterdir()}

    def invoke(*args, out=None, reject=False):
        nonlocal calls
        before = inventory()
        command = [cli, *map(str, args)]
        if out:
            command.extend(["--out", out])
        p = subprocess.run(command, cwd=root, env=env, timeout=10, stdin=subprocess.DEVNULL,
                           capture_output=True, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        calls += 1
        after = inventory()
        if out and not reject:
            require(out not in before and out in after, command)
            after.pop(out)
        require(after == before, f"Unexpected file change after {command}")
        require(p.returncode == int(reject) and not (p.stdout if reject else p.stderr),
                (command, p.returncode, p.stderr[-512:]))
        result = json.loads(p.stderr if reject else p.stdout)
        if reject:
            require(result["ok"] is False and isinstance(result["error"], str) and result["error"].strip(),
                    (command, result))
        elif not out and args[0] in ("patch", "step"):
            require(result["version"] == 1, command)
        else:
            require(result["ok"] is True and (not out or result["output"] == out), command)
        return result

    def bevel(value, radius, segments):
        require(type(value["radius"]) in (int, float) and value["radius"] == radius and
                type(value["segments"]) is int and value["segments"] == segments, value)

    schema = invoke("schema")
    spec = schema["boxBevel"]
    for key, expected in dict(minimumRadius=0, maximumRadius=49000, maximumFraction=.49).items():
        tolerance = 2e-8 if key == "maximumFraction" else 0
        require(type(spec[key]) in (int, float) and
                math.isclose(spec[key], expected, rel_tol=0, abs_tol=tolerance), (key, spec))
    for key, expected in dict(minimumSegments=1, maximumSegments=8, defaultSegments=3).items():
        require(type(spec[key]) is int and spec[key] == expected, (key, spec))
    bevel(schema["entityDefaults"]["bevel"], 0, 3)

    old = dict(id=23, body="static", size=[4, 2, 2], segments=48)
    source = write("Box \u0394.meridian", dict(version=1, entities=[old]))
    bevel(invoke("inspect", source)["scene"]["entities"][0]["bevel"], 0, 3)
    edit = write("round.json", [
        dict(op="test", path="/entities/0/id", value=23),
        dict(op="test", path="/entities/0/bevel", value=dict(radius=0, segments=3)),
        dict(op="replace", path="/entities/0/bevel/radius", value=49000),
        dict(op="replace", path="/entities/0/bevel/segments", value=8),
        dict(op="replace", path="/entities/0/taper", value=dict(face="positiveY", scale=.5))])
    rounded = invoke("patch", source, edit)
    entity = rounded["entities"][0]
    bevel(entity["bevel"], 49000, 8)
    require(entity["segments"] == 48 and entity["taper"] == dict(face="positiveY", scale=.5), entity)
    saved = "Round \u0394.meridian"
    invoke("patch", source, edit, out=saved)
    invoke("patch", source, edit, out=saved, reject=True)
    invoke("patch", saved, edit, out="stale.meridian", reject=True)
    bevel(json.loads((root / saved).read_bytes())["entities"][0]["bevel"], 49000, 8)
    require(invoke("inspect", saved)["scene"] == rounded, "Stored radius or taper changed")

    # This ray clips the sharp upper corner outside both visible modifications.
    for dimension in ("2D", "2.5D", "3D"):
        patch = write("mode.json", dict(dimension=dimension))
        mode = dimension + ".meridian"
        invoke("patch", saved, patch, out=mode)
        scene = invoke("step", mode, 1)
        require(scene["dimension"] == dimension and scene["entities"] == [entity], dimension)
        hit = invoke("cast", mode, "--origin", -4, .99, .99, "--direction", 1, 0, 0, "--distance", 10)["hit"]
        require(hit and hit["id"] == 23 and hit["distance"] == 2 and hit["normal"] == [-1, 0, 0], hit)

    # A zero-radius segment preference survives a compact save. Missing nested keys use defaults.
    merge = write("variants.json", dict(entities=[
        dict(id=1, bevel=dict(segments=1)), dict(id=2, bevel=dict(radius=.125)),
        dict(id=3, bevel={}), dict(id=4, shape="sphere", bevel=dict(radius=0, segments=3))]))
    invoke("patch", saved, merge, out="variants.meridian")
    variants = json.loads((root / "variants.meridian").read_bytes())["entities"]
    require(variants[0]["bevel"]["segments"] == 1 and variants[1]["bevel"]["radius"] == .125 and
            all("bevel" not in item for item in variants[2:]), variants)
    expanded = invoke("inspect", "variants.meridian")["scene"]["entities"]
    bevel(expanded[0]["bevel"], 0, 1)
    bevel(expanded[1]["bevel"], .125, 3)
    for item in expanded[2:]:
        bevel(item["bevel"], 0, 3)

    convert = dict(op="replace", path="/entities/0/shape", value="sphere")
    clear = dict(op="remove", path="/entities/0/bevel")
    write("convert.json", [dict(op="remove", path="/entities/0/taper"), convert])
    invoke("patch", saved, "convert.json", out="wrong-shape.meridian", reject=True)
    invoke("patch", saved, write("clear.json", [clear]), out="sharp.meridian")
    sharp = json.loads((root / "sharp.meridian").read_bytes())["entities"][0]
    require("bevel" not in sharp and sharp["taper"] == entity["taper"], sharp)
    bevel(invoke("inspect", "sharp.meridian")["scene"]["entities"][0]["bevel"], 0, 3)

    # Both near-boundary radii round onto a valid endpoint in binary32.
    invalid = [None, False, 0, [], "round", dict(width=.25)]
    invalid += [dict(radius=x) for x in (True, "1", None, -1, -1e-50, 49000.00001, 49001)]
    invalid += [dict(segments=x) for x in (False, "3", None, 3.0, 2.5, -1, 0, 9, 2**32 + 3)]
    for i, value in enumerate(invalid):
        invalid_scene = dict(version=1, entities=[dict(old, bevel=value)])
        invoke("validate", write(f"invalid-{i}.meridian", invalid_scene), reject=True)
    for shape, value in (("sphere", dict(segments=1)), ("cylinder", dict(radius=.25))):
        scene = dict(version=1, entities=[dict(id=1, shape=shape, bevel=value)])
        invoke("validate", write(shape + ".meridian", scene), reject=True)
    overflow = [dict(op="replace", path="/entities/0/bevel/radius", value=49000.00001)]
    invoke("patch", source, write("overflow.json", overflow), out="overflow.meridian", reject=True)
    print(f"{calls} headless CLI calls passed for bevel data, guarded edits and sharp box casts.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="Meridian bevel ") as temp:
        check(args.cli.resolve(strict=True), Path(temp).resolve())
