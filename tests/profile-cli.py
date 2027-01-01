"""Check the native offscreen profiler. Defaults to WARP or Lavapipe under Xvfb."""
import argparse
import json
import math
import os
from pathlib import Path
from statistics import median
import subprocess
import tempfile


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def integers(record, **expected):
    for key, value in expected.items():
        actual = record[key]
        require(type(actual) is int and actual == value, f"{key}: expected {value}, got {actual!r}")


def duration(value):
    return type(value) in (float, int) and math.isfinite(value) and value >= 0


def check_report(report, software, width, height, start, fps, warmup, override, views, visible, total):
    rows = report["timings"]
    integers(report, frames=len(visible), width=width, height=height, fps=fps, warmup=warmup, entityCount=total)
    require(len(rows) == len(visible) and report["time"] == start and report["view"] == override,
            "Wrong schedule, override or number of rows")
    require(report["software"] is software and report["adapter"].strip(), "Unverified adapter")
    require(report["backend"] == ("Direct3D 11" if os.name == "nt" else "Vulkan (DXVK Native)"),
            "Unexpected graphics backend")
    require("output" not in report and "bytes" not in report, "Unexpected file output")
    states = dict.fromkeys(("ready", "pending", "busy", "disjoint", "unavailable"), 0)
    for index, row in enumerate(rows):
        integers(row, serial=index + 1)
        require(row["time"] == start + index / fps and row["view"] == views[index],
                f"Wrong camera or sample time at {index}")
        require(duration(row["cpuMs"]) and duration(row["prepareMs"]) and row["prepareMs"] <= row["cpuMs"],
                f"Invalid CPU intervals at {index}")
        state = row["gpuState"]
        states[state] += 1
        require(duration(row["gpuMs"]) if state == "ready" else row["gpuMs"] is None,
                f"Invalid {state} GPU interval at {index}")
        count = visible[index]
        integers(row["stats"], visible=count, culled=total - count, instances=count, draws=1,
                 triangles=12 * count, uploadBytes=96 * count, shadowDraws=0, shadowInstances=0,
                 posesEvaluated=0, animatedBytes=0, poseScratchBytes=0, exposureSamples=1, lensSamples=1,
                 exposureViews=1, accumulationBytes=0, internalWidth=width, internalHeight=height)
    integers(report["gpuStates"], **states)
    require(set(report["gpuStates"]) == set(states), "Unexpected GPU states")
    for key in ("cpuMs", "prepareMs", "gpuMs"):
        samples = sorted(row[key] for row in rows if row[key] is not None)
        metric = report["summary"][key]
        integers(metric, count=len(samples))
        expected = (samples[0], median(samples), samples[math.ceil(.95 * len(samples)) - 1],
                    samples[-1]) if samples else (None,) * 4
        for name, value in zip(("min", "median", "p95", "max"), expected):
            actual = metric[name]
            require(actual is None if value is None else duration(actual) and actual == value,
                    f"{key}.{name}: expected {value}, got {actual!r}")


def check(cli, root, software):
    launches = 0
    env = dict(os.environ, DXVK_LOG_LEVEL="error", DXVK_LOG_PATH="none", SDL_AUDIODRIVER="dummy")
    adapter = ["--warp"] if software else []

    def write(name, data):
        (root / name).write_text(json.dumps(data, allow_nan=False), encoding="utf-8")
        return name

    def inventory():
        return {p.name: p.read_bytes() for p in root.iterdir()}

    def invoke(*args, reject=False):
        nonlocal launches
        before = inventory()
        process = subprocess.run([cli, *map(str, args)], cwd=root, env=env, stdin=subprocess.DEVNULL,
                                 capture_output=True, timeout=35, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        launches += 1
        diagnostic = f"{args} returned {process.returncode}: {process.stderr[-900:]!r}"
        require(process.returncode == int(reject), diagnostic)
        require(not (process.stdout if reject else process.stderr), diagnostic)
        data = process.stderr if reject else process.stdout
        if args[0] == "profile":
            require(len(data) < 512 * 1024 and len(data.splitlines()) == 1, "Expected compact profile JSON")
        result = json.loads(data)
        require(result["ok"] is (not reject), diagnostic)
        if reject:
            require(isinstance(result["error"], str) and result["error"].strip(), diagnostic)
        require(inventory() == before, f"Modified input or unexpected file after {args}")
        return result

    schema = invoke("schema")
    integers(schema["profile"], minFrames=1, maxFrames=240, defaultFrames=1, minWarmup=0, maxWarmup=240,
             defaultWarmup=0, minFps=1, maxFps=240, defaultFps=24, defaultWidth=1280, defaultHeight=720)
    require(any(line.startswith("meridian-cli profile ") and "--warmup" in line for line in schema["usage"]),
            "Missing CLI help for profile")
    camera = {"position": [0, 0, -4], "target": [0, 0, 0], "fov": 90, "span": 4, "apertureMm": 200}
    # A simulated box would quickly leave the frame. Ordinary draws keep it centered and sharp.
    center = {"id": 1, "body": "dynamic", "velocity": [100, 0, 0]}
    scene = {"version": 1, "dimension": "3D", "style": "clean", "duration": 1, "camera": camera,
             "environment": {"shadows": False}, "entities": [center]}
    source = write("Profile \u0394.meridian", scene)
    flat = write("flat.meridian", dict(scene, dimension="2D"))
    missing = write("missing.meridian", dict(scene, entities=[{"id": 1, "shape": "model", "path": "absent.glb"}]))
    invoke("profile", reject=True)
    for options in (("--frames",), ("--frames", 0), ("--frames", 241), ("--frames", "2.0"),
                    ("--warmup", -1), ("--warmup", 241), ("--fps", 0), ("--fps", 241),
                    ("--time", "-0.1"), ("--time", "nan"), ("--time", "inf"), ("--time", 1.1),
                    ("--time", 1, "--frames", 2), ("--width", 0), ("--height", 8193),
                    ("--width", 8192, "--height", 2049), ("--view", "TOP"), ("--warp", "--warp"),
                    ("--frames", 1, "--frames", 1), ("--warmup", 0, "--warmup", 1),
                    ("--view", "free", "--view", "topDown"), ("--out", "forbidden.png"),
                    ("--samples", 2), ("--lens-samples", 2), ("--shutter", 0), ("--ticks", 1)):
        invoke("profile", source, *options, reject=True)
    invoke("profile", flat, "--view", "topDown", reject=True)
    for command, flag in (("render", "--frames"), ("movie", "--warmup")):
        invoke(command, source, flag, 1, "--out", "forbidden." + ("png" if command == "render" else "mp4"),
               reject=True)

    size = ["--width", 64, "--height", 40]
    invoke("profile", missing, *size, *adapter, reject=True)
    first = invoke("profile", source, *adapter)
    check_report(first, software, 1280, 720, 0, 24, 0, None, ["free"], [1], 1)

    # At 0.25 s the side boxes enter the perspective frustum. Top-down at 0.375 s
    # spans only +/-3.2 m horizontally. The fourth box stays outside either projection.
    sides = [{"id": i, "keys": [{"time": 0, "position": [100, 0, 0]},
                                {"time": .25, "position": [x, 0, 0], "cut": True}]}
             for i, x in ((2, -5), (3, 5))]
    cameras = [{"time": 0, "camera": camera}, {"time": .375, "camera": dict(camera, view="topDown")}]
    keyed = write("keys.meridian", dict(scene, duration=.5, keys=cameras,
                  entities=[center, *sides, {"id": 4, "position": [100, 0, 0]}]))
    schedule = ["--time", .125, "--fps", 8, "--frames", 4, "--warmup", 3]
    shot = invoke("profile", keyed, *adapter, *size, *schedule)
    check_report(shot, software, 64, 40, .125, 8, 3, None, ["free"] * 2 + ["topDown"] * 2, [1, 3, 1, 1], 4)
    fixed = invoke("profile", keyed, "--view", "free", *schedule, *size, *adapter)
    check_report(fixed, software, 64, 40, .125, 8, 3, "free", ["free"] * 4, [1, 3, 3, 3], 4)
    full = invoke("profile", source, *size, "--view", "isometric", "--frames", 240, "--fps", 240,
                  "--warmup", 240, *adapter)
    check_report(full, software, 64, 40, 0, 240, 240, "isometric", ["isometric"] * 240, [1] * 240, 1)
    print(f"{launches} profile CLI checks passed on {full['adapter']}. 240-frame GPU states {full['gpuStates']}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    parser.add_argument("--hardware", action="store_true", help="require a hardware adapter instead")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="Meridian profile ") as temp:
        check(args.cli.resolve(strict=True), Path(temp).resolve(), not args.hardware)
