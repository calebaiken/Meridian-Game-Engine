"""Check the installed CLI contract without any desktop, GPU or audio session."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def check(cli, workspace):
    env = os.environ.copy()
    for key in ("DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY", "XDG_RUNTIME_DIR"):
        env.pop(key, None)
    env.update(SDL_VIDEODRIVER="unavailable", SDL_AUDIODRIVER="unavailable")
    count = 0

    def invoke(*args, error=False):
        nonlocal count
        p = subprocess.run([cli, *args], cwd=workspace, env=env, timeout=10,
                           creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
                           stdin=subprocess.DEVNULL, capture_output=True)
        count += 1
        require(p.returncode == int(error), (args, p.returncode, p.stderr))
        require(not (p.stdout if error else p.stderr), f"Mixed CLI streams for {args[0]}")
        value = json.loads(p.stderr if error else p.stdout)
        if error:
            require(value["ok"] is False and value["error"], "Missing CLI error diagnostic")
        return value

    contract = invoke("schema")
    require(contract["dimensions"] == ["2D", "2.5D", "3D"], "Dimension schema")
    require(contract["views"] == ["free", "isometric", "topDown"], "View schema")
    require(contract["curveDetail"]["levels"][-1] == 128, "Adaptive mesh contract")
    # Punctuation, non-ASCII, spaces and dollar signs must survive argv forwarding.
    base = "Studio Ω + $stage.meridian"
    edited = "Surface β.meridian"
    final = "Stepped 水.meridian"
    result = invoke("new", "2.5D", "--view", "isometric", "--out", base)
    require(result["ok"] and result["output"] == base, "New scene path")
    original = (workspace / base).read_bytes()
    require(invoke("inspect", base)["scene"]["camera"]["view"] == "isometric", "Lost view")
    invoke("new", "3D", "--out", base, error=True)
    require((workspace / base).read_bytes() == original, "Existing scene was replaced")
    patch = {"physics": {"hz": 8, "gravity": [0, 0, 0], "damping": 0},
             "entities": [{"id": 17, "name": "Measured β", "shape": "sphere",
                           "detailPixels": 0.25, "body": "dynamic", "velocity": [2, 0, 0]}]}
    (workspace / "edit.json").write_text(json.dumps(patch, ensure_ascii=False), encoding="utf-8")
    require(invoke("patch", base, "edit.json", "--out", edited)["ok"], "Patch rejected")
    require(invoke("validate", edited)["ok"], "Invalid edited document")
    report = invoke("step", edited, "4", "--out", final)
    require(report["ticks"] == 4 and report["seconds"] == 0.5, "Wrong tick time")
    result = invoke("inspect", final)["scene"]
    entity, = result["entities"]
    require(entity["name"] == "Measured β" and entity["detailPixels"] == 0.25, "Lost properties")
    require(entity["position"] == [1, 0, 0], f"Unexpected integration {entity['position']}")
    require(invoke("step", edited, "4") == result, "File and stream results differ")
    (workspace / "bad.json").write_text('{"entities":[{"id":1,"detailPixels":1}]}')
    invoke("patch", edited, "bad.json", "--out", "invalid.meridian", error=True)
    invoke("new", "2D", "--view", "topDown", error=True)
    invoke("step", edited, "-1", error=True)
    require(set(p.name for p in workspace.iterdir()) == {base, edited, final, "edit.json", "bad.json"},
            "An unexpected side file was created")
    print(f"{count} display-free launches passed. UTF-8 paths, schema, edits, ticks and error output verified.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="Meridian CPU ") as temp:
        check(args.cli.resolve(strict=True), Path(temp))
