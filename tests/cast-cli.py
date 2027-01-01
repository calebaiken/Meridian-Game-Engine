"""Check cast reports and validation using the installed CLI without a display."""
import argparse
import json
import math
import os
from pathlib import Path
import subprocess
import tempfile


ALL = (1 << 31) - 1


def require(condition, reason):
    if not condition:
        raise AssertionError(reason)


def hit(report, entity, distance, center, point, normal, *, sensor=False, initial=False):
    result = report["hit"]
    require(result is not None and type(result["id"]) is int and result["id"] == entity, report)
    require(result["sensor"] is sensor and result["initialOverlap"] is initial, report)

    def close(a, b):
        return type(a) in (float, int) and math.isclose(a, b, abs_tol=1e-6, rel_tol=0)

    require(close(result["distance"], distance), report)
    for key, expected in (("center", center), ("point", point), ("normal", normal)):
        vector = result[key]
        require(len(vector) == 3 and all(close(a, b) for a, b in zip(vector, expected)), report)


def check(cli, root):
    env = os.environ.copy()
    for name in ("DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY", "XDG_RUNTIME_DIR"):
        env.pop(name, None)
    env.update(SDL_VIDEODRIVER="unavailable", SDL_AUDIODRIVER="unavailable")
    calls = 0

    def scene(name, entities, dimension="3D"):
        (root / name).write_text(json.dumps(dict(version=1, dimension=dimension, entities=entities)),
                                 encoding="utf-8")
        return name

    def inventory():
        return {p.name: (p.stat().st_mtime_ns, p.read_bytes()) for p in root.iterdir()}

    def invoke(*args, reject=False):
        nonlocal calls
        before = inventory()
        p = subprocess.run([cli, *map(str, args)], cwd=root, env=env, timeout=10, stdin=subprocess.DEVNULL,
                           capture_output=True, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        calls += 1
        require(inventory() == before, f"Unexpected file change after {args}")
        require(p.returncode == int(reject) and not (p.stdout if reject else p.stderr),
                (args, p.returncode, p.stderr[-512:]))
        result = json.loads(p.stderr if reject else p.stdout)
        require(result["ok"] is (not reject), (args, result))
        if reject:
            require(isinstance(result["error"], str) and result["error"].strip(), (args, result))
        return result

    schema = invoke("schema")
    require(any(line.startswith("meridian-cli cast ") and "--radius" in line for line in schema["usage"]),
            "Missing cast help")
    spec = schema["cast"]
    for key, value in dict(units="m", required=["origin", "direction", "distance"], maxAbsOrigin=1_000_000,
                           minDistance=0, maxDistance=4_000_000, minRadius=0, maxRadius=1_000_000,
                           defaultRadius=0, minCategory=1, maxCategory=ALL, defaultCategory=ALL,
                           minMask=0, maxMask=ALL, defaultMask=ALL, minIgnore=1, maxIgnore=ALL,
                           defaultIgnore=None, defaultOnly="all", only=["all", "solids", "sensors"]).items():
        require(spec[key] == value, f"Bad schema.cast.{key}")

    # Coincident boxes are deliberately reversed in ID order. A clock advance or key sample
    # would move the nearer-ID box off the shared face. The sensor uses different filter bits.
    box = dict(id=30, body="static", position=[5, 0, 0], size=[2, 2, 2], category=2, mask=4)
    moving = dict(box, id=4, body="kinematic", velocity=[500, 0, 0],
                  keys=[dict(time=0, position=[50, 0, 0], size=[2, 2, 2])])
    sensor = dict(box, id=8, sensor=True, collider="sphere", position=[3, 0, 0], category=8, mask=16)
    source = scene("Cast \u0394 + sample.meridian", [dict(id=1), dict(box, id=2, enabled=False,
                   position=[0, 0, 0]), box, moving, sensor])

    def cast(*options, path=source, dimension="3D", origin=(0, 0, 0), direction=(3, 0, 0), distance=9):
        result = invoke("cast", path, "--direction", *direction, *options,
                        "--distance", distance, "--origin", *origin)
        require(result["units"] == "m" and result["dimension"] == dimension, result)
        return result

    ray = cast()
    require(ray["query"] == dict(origin=[0, 0, 0], direction=[3, 0, 0], radius=0, distance=9,
                                 category=ALL, mask=ALL, ignore=None, only="all"), ray)
    hit(ray, 8, 2, [2, 0, 0], [2, 0, 0], [-1, 0, 0], sensor=True)
    require(cast("--only", "all", "--radius", 0) == ray, "Default ray changed")
    hit(cast("--only", "sensors", "--radius", .5, distance=1.5), 8, 1.5, [1.5, 0, 0], [2, 0, 0],
        [-1, 0, 0], sensor=True)
    require(cast("--radius", .5, distance=1.499)["hit"] is None, "Accepted contact beyond range")
    solids = ("--only", "solids", "--radius", .5)
    for args in (solids, ("--category", 4, "--mask", 2, "--radius", .5), (*solids, "--ignore", ALL)):
        hit(cast(*args, direction=(1e-30, 0, 0)), 4, 3.5, [3.5, 0, 0], [4, 0, 0], [-1, 0, 0])
    hit(cast(*solids, "--ignore", 4), 30, 3.5, [3.5, 0, 0], [4, 0, 0], [-1, 0, 0])
    for args in (("--mask", 0), ("--mask", 8, "--category", 4), ("--only", "sensors", "--ignore", 8)):
        require(cast(*args)["hit"] is None, f"Filter failed for {args}")

    # A rounded edge is reached later than a slab expanded by the whole radius.
    dx = math.sqrt(1 - .75 ** 2)
    hit(cast("--only", "solids", "--radius", 1, origin=(0, 1.75, 0)), 4, 4 - dx,
        [4 - dx, 1.75, 0], [4, 1, 0], [-dx, .75, 0])
    hit(cast(*solids, origin=(3.5, 0, 0), distance=0, direction=(-1, 0, 0)), 4, 0,
        [3.5, 0, 0], [4, 0, 0], [-1, 0, 0], initial=True)
    inside = dict(origin=(5.25, 0, 0), distance=0, direction=(0, 2, 0))
    hit(cast(**inside), 4, 0, [5.25, 0, 0], [5.25, 0, 0], [0, -1, 0], initial=True)
    hit(cast(*solids, **inside), 4, 0, [5.25, 0, 0], [6, 0, 0], [1, 0, 0], initial=True)
    for dim in ("2D", "2.5D"):
        planar = scene(dim + ".meridian", [dict(box, position=[5, 0, -20])], dim)
        hit(cast(*solids, path=planar, dimension=dim, origin=(0, 0, 7), direction=(1, 0, 100)), 30,
            3.5, [3.5, 0, 7], [4, 0, 7], [-1, 0, 0])
        invoke("cast", planar, "--origin", 0, 0, 0, "--direction", 0, 0, 1, "--distance", 10, reject=True)
    bit = 1 << 30
    depth = scene("z.meridian", [dict(box, category=bit, mask=bit, position=[0, 0, 5])])
    hit(cast("--category", bit, "--mask", bit, path=depth, direction=(0, 0, 2)), 30, 4,
        [0, 0, 4], [0, 0, 4], [0, 0, -1])
    require(cast("--radius", 1_000_000, path=scene("empty.meridian", []),
                 origin=(-1_000_000, 1_000_000, 0), distance=4_000_000)["hit"] is None, "Boundary miss")

    base = ("--origin", 0, 0, 0, "--direction", 1, 0, 0, "--distance", 10)
    invoke("cast", reject=True)
    invoke("cast", "missing.meridian", *base, reject=True)
    invoke("cast", scene("invalid.meridian", [box, box]), *base, reject=True)
    for args in (base[4:], base[:4] + base[8:], base[:8], base[:-1], ("--origin", 1, 2, *base[4:]),
                 ("--origin", 1_000_000.01, 0, 0, *base[4:]), (*base[:5], 0, 0, 0, *base[8:]),
                 (*base[:5], "inf", 1, 0, *base[8:]), (*base[:5], 1, "1e-50", 0, *base[8:])):
        invoke("cast", source, *args, reject=True)
    for value in (-1, "nan", "1e-50", 4_000_000.01, "9m"):
        invoke("cast", source, *base[:-1], value, reject=True)
    for extra in (("--radius", -1), ("--radius", 1_000_000.01), ("--radius", "1e-50"),
                  ("--mask", -1), ("--category", 0), ("--category", -1), ("--ignore", 0),
                  ("--ignore", -1), ("--mask", ALL + 1), ("--category", ALL + 1), ("--ignore", ALL + 1),
                  ("--mask", "2.0"), ("--only", "sensor"), ("--radius", 0, "--radius", 1),
                  ("--distance", 1), ("--mask", 0, "--mask", 1), ("--out", "forbidden.json"),
                  ("--time", 0), ("--warp",), ("--origin", 1, 0, 0)):
        invoke("cast", source, *base, *extra, reject=True)
    require(cast() == ray, "Repeated query changed state")
    print(f"{calls} headless CLI calls passed, including analytical cast and validation checks.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="Meridian cast ") as temp:
        check(args.cli.resolve(strict=True), Path(temp).resolve())
