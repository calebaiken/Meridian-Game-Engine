"""Check ordered clearance batches on a built Meridian CLI without a display."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile


MAX_ROWS = 4096
MAX_BYTES = 2 * 1024 * 1024
ALL = (1 << 31) - 1


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def encode(value):
    return json.dumps(value, allow_nan=False, separators=(",", ":")).encode("utf-8")


def check(cli, root):
    env = os.environ.copy()
    for name in ("DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY", "XDG_RUNTIME_DIR"):
        env.pop(name, None)
    env.update(SDL_VIDEODRIVER="unavailable", SDL_AUDIODRIVER="unavailable")
    calls = 0
    name = "Clearance \u0394.json"
    filename = root / name

    def inventory():
        return {p.name: (p.stat().st_mtime_ns, p.read_bytes()) for p in root.iterdir()}

    def invoke(*words, reject=False, index=None):
        nonlocal calls
        before = inventory()
        p = subprocess.run([cli, *map(str, words)], cwd=root, env=env, timeout=20, stdin=subprocess.DEVNULL,
                           capture_output=True, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        calls += 1
        require(inventory() == before, f"Unexpected writes for {words}")
        diagnostic = f"{words} returned {p.returncode}: {p.stderr[:300]!r}"
        require(p.returncode == int(reject) and not (p.stdout if reject else p.stderr), diagnostic)
        result = json.loads(p.stderr if reject else p.stdout)
        require(result["ok"] is (not reject), diagnostic)
        if reject:
            require(isinstance(result["error"], str) and result["error"].strip(), diagnostic)
            if index is not None:
                require(f"queries[{index}]" in result["error"], diagnostic)
        return result

    def batch(scene, rows, **options):
        filename.write_bytes(rows if isinstance(rows, bytes) else encode(rows))
        return invoke("cast", scene, "--queries", name, **options)

    def verify(report, dimension, expected):
        require(report["units"] == "m" and report["dimension"] == dimension, "Wrong space or units")
        require(type(report["queryCount"]) is int and report["queryCount"] == len(expected),
                "Wrong query count")
        count = sum(hit is not None for hit in expected)
        require(type(report["hitCount"]) is int and report["hitCount"] == count, "Wrong hit count")
        require(report["hits"] == expected, "Order, miss slots or scalar hit values changed")

    schema = invoke("schema")
    require(any("cast scene-file --queries" in line for line in schema["usage"]), "Missing batch help")
    spec = schema["cast"]["batch"]
    require(spec["minQueries"] == 0 and spec["maxQueries"] == MAX_ROWS and spec["maxBytes"] == MAX_BYTES
            and spec["indexBase"] == 0 and spec["vectorLength"] == 3
            and spec["ignoreNullable"] is True and spec["option"] == "--queries" and spec["input"] == "array"
            and set(spec["fields"]) == {"origin", "direction", "distance", "radius", "category",
                                       "mask", "ignore", "only"}, "Bad batch schema")

    box = dict(id=7, body="static", position=[5, 0, 0], size=[2, 2, 2], category=2, mask=4)
    trigger = dict(box, id=2, sensor=True, position=[3, 0, 0], collider="sphere", category=8, mask=16)
    scenes = {}
    for dim in ("3D", "2D", "2.5D"):
        scenes[dim] = dim + " probe.meridian"
        (root / scenes[dim]).write_bytes(encode(dict(version=1, dimension=dim, entities=[box, trigger])))
    scene = scenes["3D"]
    q = dict(origin=[0, 0, 0], direction=[3, 0, 0], distance=10)
    verify(batch(scene, []), "3D", [])
    requests = [q, dict(q, mask=0), dict(q, only="solids", radius=.5, distance=3.5),
                dict(q, category=16, mask=8, only="sensors", radius=.25),
                dict(q, ignore=2), dict(q, direction=[-1, 0, 0]),
                dict(q, origin=[5.25, 0, 0], radius=.5, distance=0), dict(q, ignore=ALL)]
    scalar = []
    for row in requests:
        args = []
        for key, value in row.items():
            args.append("--" + key)
            args.extend(value if isinstance(value, list) else [value])
        scalar.append(invoke("cast", scene, *args))
    expected = [item["hit"] for item in scalar]
    require([h and h["id"] for h in expected] == [2, None, 7, 2, 7, None, 7, 2], "Filter fixture")
    require(expected[2]["center"] == [3.5, 0, 0] and expected[2]["point"] == [4, 0, 0]
            and expected[6]["initialOverlap"] is True, "Contact geometry fixture")
    verify(batch(scene, requests), "3D", expected)
    verify(batch(scene, [r["query"] for r in reversed(scalar)]), "3D", expected[::-1])
    # Vary each native block, including a short tail. Repeating identical blocks
    # would miss a reset of the output index or an accidental block permutation.
    order = [(i + i // 7 + i // 31) % len(requests) for i in range(MAX_ROWS)]
    for n in (33, 65, MAX_ROWS):
        rows = [requests[i] for i in order[:n]]
        verify(batch(scene, rows), "3D", [expected[i] for i in order[:n]])
    for dim in ("2D", "2.5D"):
        row = dict(q, direction=[1, 0, 50], origin=[0, 0, -7])
        reference = dict(expected[0], point=[2, 0, -7], center=[2, 0, -7])
        verify(batch(scenes[dim], [row, dict(row, mask=0)]), dim, [reference, None])
        batch(scenes[dim], [row, dict(row, direction=[0, 0, 1])], reject=True, index=1)

    # File limit includes whitespace. No valid prefix may escape even if the final row fails.
    exact = encode([q]).ljust(MAX_BYTES)
    verify(batch(scene, exact), "3D", expected[:1])
    batch(scene, exact + b" ", reject=True)
    batch(scene, [q] * (MAX_ROWS + 1), reject=True, index=MAX_ROWS)
    batch(scene, [q] * (MAX_ROWS - 1) + [dict(q, distance=-1)], reject=True, index=MAX_ROWS - 1)
    for invalid in (None, 1, [], "cast", {}, dict(q, radius=None), dict(q, origin=True),
                    dict(q, direction=[0, 0, 0]), dict(q, origin=[0, 0]), dict(q, origin=[0, 0, 0, 1]),
                    dict(q, origin=[False, 0, 0]), dict(q, direction=[0, {}, 0]), dict(q, origin=[[], 0, 0]),
                    dict(q, origin=[1_000_000.01, 0, 0]), dict(q, direction=[0, 1e-50, 1]),
                    dict(q, distance=4_000_000.01), dict(q, distance="9"), dict(q, radius=-1),
                    dict(q, radius=1e-50), dict(q, radius=1_000_000.01), dict(q, ignore=0),
                    dict(q, ignore=ALL + 1), dict(q, ignore=True), dict(q, mask=-1), dict(q, mask=2.0),
                    dict(q, category=0), dict(q, category="2"), dict(q, category=ALL + 1),
                    dict(q, only="sensor"), dict(q, only=None), dict(q, extra=0), dict(q, filter={})):
        batch(scene, [q, invalid], reject=True, index=1)
    for bad in (br'{"direction":[1,0,0],"direct\u0069on":[1,0,0],"distance":1,"origin":[0,0,0]}',
                encode(q)[:-1] + b',"radius":1e-900}', encode(q)[:-1] + b',"radius":1e900}',
                b'{"radius":NaN}', b'{"only":"\xff"}', b'[' * 5000 + b']' * 5000):
        batch(scene, b'[' + encode(q) + b',' + bad + b']', reject=True, index=1)
    for bad in (b"", b"{}", b"null", b"[] []", b"[]\x00ignored", b"[", b"[{},]"):
        batch(scene, bad, reject=True)
    filename.write_bytes(encode([q]))
    options = ("--queries", name)
    for bad in (("--queries",), ("--queries", "missing.json"), (*options, *options),
                (*options, "--origin", 0, 0, 0), ("--mask", 0, *options), (*options, "--out", "out.json")):
        invoke("cast", scene, *bad, reject=True)
    verify(batch(scene, [q]), "3D", expected[:1])
    print(f"{calls} headless CLI calls passed, including {MAX_ROWS} ordered casts and the {MAX_BYTES}-byte limit.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="Meridian cast batch ") as temp:
        check(args.cli.resolve(strict=True), Path(temp).resolve())
