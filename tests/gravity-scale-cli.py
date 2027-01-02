"""Check per-body gravity, scene edits and contact reports without a display."""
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

    def scale(entity, expected):
        value = entity["gravityScale"]
        require(type(value) in (int, float) and value == expected, (expected, entity))

    schema = invoke("schema")
    for key, expected in dict(minimum=-10, maximum=10, default=1).items():
        value = schema["gravityScale"][key]
        require(type(value) in (int, float) and value == expected, (key, value))
    scale(schema["entityDefaults"], 1)

    legacy = write("Legacy \u0394.meridian", dict(version=1, entities=[dict(id=7, body="dynamic")]))
    scale(invoke("inspect", legacy)["scene"]["entities"][0], 1)
    guarded = write("edit.json", [dict(op="test", path="/entities/0/id", value=7),
                                  dict(op="test", path="/entities/0/gravityScale", value=1),
                                  dict(op="replace", path="/entities/0/gravityScale", value=-.5)])
    edited = invoke("patch", legacy, guarded)
    scale(edited["entities"][0], -.5)
    saved = "Reversed \u0394.meridian"
    invoke("patch", legacy, guarded, out=saved)
    invoke("patch", legacy, guarded, out=saved, reject=True)
    invoke("patch", saved, guarded, out="stale.meridian", reject=True)
    require(invoke("inspect", saved)["scene"] == edited, "Guarded edit changed on disk")
    scale(json.loads((root / saved).read_bytes())["entities"][0], -.5)
    remove = write("reset.json", [dict(op="remove", path="/entities/0/gravityScale")])
    invoke("patch", saved, remove, out="reset.meridian")
    require("gravityScale" not in json.loads((root / "reset.meridian").read_bytes())["entities"][0],
            "Compact save retained a default")
    scale(invoke("inspect", "reset.meridian")["scene"]["entities"][0], 1)

    # Dyadic inputs keep the kick and drift exactly representable. The field is independent
    # of uniform gravity. All moving bodies stay separated and below the subdivision threshold.
    gravity, hz, ticks = [2, -8, 4], 32, 3
    field = dict(id=1, kind="directional", direction=[1, 0, 0], radius=100, strength=4)
    bodies = [dict(body="dynamic"), *[dict(body="dynamic", gravityScale=s)
                                      for s in (1, 0, .5, -1, -10, 10)]]
    bodies += [dict(body="dynamic", sensor=True, gravityScale=-.5),
               dict(body="dynamic", enabled=False, gravityScale=3),
               dict(body="kinematic", gravityScale=-10), dict(body="static", gravityScale=10),
               dict(body="none", gravityScale=.25)]
    for i, body in enumerate(bodies):
        body.update(id=i + 1, mass=i + 1, position=[4 * i - 20, 1, 2],
                    velocity=[0, 0, 0] if body["body"] == "static" else [.5, -.25, 1])

    for dimension in ("2D", "2.5D", "3D"):
        for mode in ("locked", "rigid", "continuous"):
            settings = dict(gravity=gravity, hz=hz, damping=0, continuous=mode == "continuous")
            bodies[0]["rotateBody"] = mode == "rigid"
            name = f"{dimension}-{mode}"
            source = write("motion.meridian", dict(version=1, dimension=dimension, physics=settings,
                                                    entities=bodies, fields=[field]))
            result = invoke("step", source, ticks)
            out = name + ".meridian"
            report = invoke("step", source, ticks, out=out)
            require(report["ticks"] == ticks and report["seconds"] == ticks / hz and
                    report["limits"]["firstTick"] is None and report["contacts"] == [], (name, report))
            totals = report["fieldTotals"]
            require(totals["bodies"] == totals["contributions"] == 8 * ticks and
                    totals["firstLimitTick"] is None, (name, totals))
            require(invoke("inspect", out)["scene"] == result, f"Saved and stdout poses differ in {name}")
            compact = json.loads((root / out).read_bytes())["entities"]
            require(len(compact) == len(result["entities"]) == len(bodies), name)
            for before, after, stored in zip(bodies, result["entities"], compact):
                factor = before.get("gravityScale", 1)
                scale(after, factor)
                require(after["id"] == before["id"] == stored["id"], name)
                if factor == 1:
                    require("gravityScale" not in stored, (name, stored))
                else:
                    scale(stored, factor)
                moving = before.get("enabled", True) and before["body"] in ("dynamic", "kinematic")
                velocity, position = list(before["velocity"]), list(before["position"])
                if moving:
                    for axis in range(3 if dimension == "3D" else 2):
                        a = 0
                        if before["body"] == "dynamic":
                            a = gravity[axis] * factor + (4 if axis == 0 else 0)
                        position[axis] += velocity[axis] * ticks / hz + a * ticks * (ticks + 1) / (2 * hz * hz)
                        velocity[axis] += a * ticks / hz
                require(after["velocity"] == velocity and after["position"] == position,
                        (name, before["id"], velocity, position, after["velocity"], after["position"]))

    # A 1 kg sphere at rest against either side of a shelf receives 2 N s of support.
    # A gravity-free sphere approaching at 1 m/s rebounds with the same impulse.
    for rotate in (False, True):
        shelf = dict(id=1, body="static", size=[12, 1, 2], restitution=1, friction=0)
        sphere = dict(body="dynamic", shape="sphere", collider="sphere", rotateBody=rotate,
                      restitution=1, friction=0)
        balls = [dict(sphere, id=2, position=[-4, 1, 0], gravityScale=2),
                 dict(sphere, id=3, position=[0, -1, 0], gravityScale=-2),
                 dict(sphere, id=4, position=[4, 1, 0], velocity=[0, -1, 0], gravityScale=0)]
        physics = dict(hz=8, gravity=[0, -8, 0], damping=0)
        source = write("shelf.meridian", dict(version=1, physics=physics, entities=[shelf, *balls]))
        out = f"support-{rotate}.meridian"
        contacts = invoke("step", source, 1, out=out)["contacts"]
        require(len(contacts) == 3 and {(c["a"], c["b"]) for c in contacts} == {(1, 2), (1, 3), (1, 4)}
                and all(math.isclose(c["normalImpulse"], 2, abs_tol=1e-6) for c in contacts), contacts)
        spheres = invoke("inspect", out)["scene"]["entities"][1:]
        require([s["velocity"] for s in spheres] == [[0, 0, 0], [0, 0, 0], [0, 1, 0]], (rotate, spheres))

    # These near-boundary doubles both round to valid binary32 endpoints.
    for i, value in enumerate((False, True, "1", None, {}, [], -11, 11, -10.0000001, 10.0000001)):
        bad = dict(entities=[dict(id=7, gravityScale=value)])
        invoke("validate", write(f"invalid-{i}.meridian", dict(bad, version=1)), reject=True)
        if value in (-10.0000001, 10.0000001):
            invoke("patch", legacy, write("overflow.json", bad), out="overflow.meridian", reject=True)
    print(f"{calls} headless CLI calls passed for gravity scale, field separation and contacts.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="Meridian gravity ") as temp:
        check(args.cli.resolve(strict=True), Path(temp).resolve())
