"""Public clip transition contract. Add --render for the separate software image comparisons."""
import argparse
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile


LEGACY = dict(clip=-1, speed=1, offset=0, loop=True)
DISABLED = dict(nextClip=-1, transitionStart=0, transitionDuration=.25, nextOffset=0)
FADE = dict(clip=0, speed=1, offset=-.375, loop=False, nextClip=1,
            transitionStart=.5, transitionDuration=.5, nextOffset=.125)


def require(ok, reason):
    if not ok:
        raise AssertionError(reason)


def model_bytes():
    """Clip 0 runs forward over 1 s. Clip 1 traverses the same three tracks backward over 2 s."""
    data, views, accessors, clips = bytearray(), [], [], []

    def add(kind, values, **bounds):
        index = len(views)
        block = struct.pack(f"<{len(values)}f", *values)
        views.append(dict(buffer=0, byteOffset=len(data), byteLength=len(block)))
        data.extend(block)
        width = {"SCALAR": 1, "VEC3": 3, "VEC4": 4}[kind]
        accessors.append(dict(bufferView=index, componentType=5126, count=len(values) // width,
                              type=kind, **bounds))
        return index

    position = add("VEC3", [-1, -1, 0, 0, 1, 0, 1, -1, 0], min=[-1, -1, 0], max=[1, 1, 0])
    morph = add("VEC3", [0, 0, 0, 0, .5, 0, 0, 0, 0], min=[0, 0, 0], max=[0, .5, 0])
    pointer = {"pointer": "/materials/0/pbrMetallicRoughness/baseColorFactor"}
    channels = [dict(sampler=0, target=dict(node=0, path="translation")),
                dict(sampler=1, target=dict(node=0, path="weights")),
                dict(sampler=2, target=dict(path="pointer", extensions=dict(KHR_animation_pointer=pointer)))]
    colors = [[1, .125, .25, 1], [.125, .25, 1, .5]]
    for start, end, duration in ((0, 1, 1), (1, 0, 2)):
        clock = add("SCALAR", [0, duration], min=[0], max=[duration])
        x = -.75 if start == 0 else .75
        tracks = [add("VEC3", [x, 0, 0, -x, 0, 0]), add("SCALAR", [start, end]),
                  add("VEC4", colors[start] + colors[end])]
        clips.append(dict(samplers=[dict(input=clock, output=i) for i in tracks], channels=channels))
    material = dict(doubleSided=True, alphaMode="BLEND", extensions=dict(KHR_materials_unlit={}),
                    pbrMetallicRoughness=dict(baseColorFactor=[1, 1, 1, 1]))
    primitive = dict(attributes=dict(POSITION=position), material=0, targets=[dict(POSITION=morph)])
    gltf = dict(asset=dict(version="2.0"), scene=0, scenes=[dict(nodes=[0])], nodes=[dict(mesh=0)],
                extensionsUsed=["KHR_materials_unlit", "KHR_animation_pointer"], materials=[material],
                meshes=[dict(primitives=[primitive], weights=[0])], animations=clips,
                buffers=[dict(byteLength=len(data))], bufferViews=views, accessors=accessors)
    doc = json.dumps(gltf, separators=(",", ":")).encode()
    doc += b" " * (-len(doc) % 4)
    return (struct.pack("<4sIII4s", b"glTF", 2, 28 + len(doc) + len(data), len(doc), b"JSON") +
            doc + struct.pack("<I4s", len(data), b"BIN\0") + data)


def check(cli, root, render):
    env = dict(os.environ, DXVK_LOG_LEVEL="error", DXVK_LOG_PATH="none", SDL_AUDIODRIVER="dummy")
    if not render:
        for name in ("DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY", "XDG_RUNTIME_DIR"):
            env.pop(name, None)
        env.update(SDL_VIDEODRIVER="unavailable", SDL_AUDIODRIVER="unavailable")
    calls = 0

    def inventory():
        return {p.relative_to(root): (p.stat().st_mtime_ns, p.stat().st_size,
                                      p.read_bytes() if p.is_file() and p.stat().st_size < 65536 else None)
                for p in root.rglob("*")}

    def invoke(*words, out=None, reject=False):
        nonlocal calls
        before = inventory()
        args = [cli, *map(str, words)]
        if out:
            args.extend(("--out", root / out))
        p = subprocess.run(args, cwd=root, env=env, stdin=subprocess.DEVNULL, capture_output=True,
                           creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0), timeout=35)
        calls += 1
        diagnostic = (args[1:], p.returncode, p.stderr[-600:])
        require(p.returncode == int(reject) and not (p.stdout if reject else p.stderr), diagnostic)
        result = json.loads(p.stderr if reject else p.stdout)
        after = inventory()
        if reject:
            require(result["ok"] is False and isinstance(result["error"], str) and result["error"].strip(),
                    diagnostic)
        elif out:
            require(result["ok"] is True and Path(result["output"]) == root / out, diagnostic)
            require(Path(out) in after and Path(out) not in before, diagnostic)
            after = {path: stats for path, stats in after.items() if path.parts[0] != out}
        elif words[0] in ("patch", "step"):
            require(result["version"] == 1, diagnostic)
        else:
            require(result["ok"] is True, diagnostic)
        require(before == after, f"Unexpected file change after {words}")
        return result

    def write(name, value):
        (root / name).write_text(json.dumps(value, allow_nan=False), encoding="utf-8")
        return name

    glb = "Pair \u0394.glb"
    (root / glb).write_bytes(model_bytes())
    model = invoke("inspect-model", glb)
    require(model["clipCount"] == 2 and model["skippedChannels"] == 0 and
            [(c["duration"], c["channels"], c["colorChannels"]) for c in model["clips"]] ==
            [(1, 3, 1), (2, 3, 1)], model)

    def scene(animation, name="motion.meridian", shape="model"):
        entity = dict(id=17, shape=shape, path=glb, animation=animation, size=[4, 4, 1], color=[1, 1, 1])
        return write(name, dict(version=1, duration=3, style="clean", entities=[entity],
                                camera=dict(position=[0, 0, -4], target=[0, 0, 0], fov=90),
                                environment=dict(background=[0, 0, 0], shadows=False)))

    # Both missing indices must surface even if the offending clip has zero weight.
    for slot, at in (("clip", 2), ("nextClip", 0)):
        missing = scene(dict(FADE, **{slot: 2}), slot + ".meridian")
        if render:
            error = invoke("render", missing, "--warp", "--width", 192, "--height", 128, "--time", at,
                           out=slot + ".png", reject=True)
        else:
            error = invoke("package", missing, "--mode", "sequence", out=slot, reject=True)
        require("clip" in error["error"].lower(), (slot, error))

    if render:
        def image(animation, at, name):
            path = name + ".png"
            report = invoke("render", scene(animation), "--warp", "--width", 192, "--height", 128,
                            "--time", at, out=path)
            pixels = (root / path).read_bytes()
            require(report["software"] is True and report["time"] == at and report["bytes"] == len(pixels)
                    and report["lastFrame"]["triangles"] > 0 and pixels.startswith(b"\x89PNG\r\n\x1a\n"),
                    (name, report))
            return pixels

        # In this GLB each track is affine in clip 0 time p. Clip 1 uses p = 1 - localTime/2.
        # At t=.625 the phases are 1/4 and 7/8. Smoothstep(1/4)=5/32, so p=89/256.
        cut = dict(FADE, nextClip=0, transitionDuration=0, speed=0, offset=.125, nextOffset=.75)
        cases = [("before", FADE, .25, 0), ("start", FADE, .5, 1/8),
                 ("quarter", FADE, .625, 89/256), ("middle", FADE, .75, 19/32),
                 ("three-quarter", FADE, .875, 91/128), ("after", FADE, 1.75, 5/16),
                 ("clamp", FADE, 2.5, 0), ("repeat", dict(FADE, loop=True), 2.5, 15/16),
                 ("reverse", dict(FADE, speed=-1, loop=True), 1.25, 5/16),
                 ("paused-clocks", dict(FADE, speed=0, offset=.125, nextOffset=.25), .75, .5),
                 ("same-clip", dict(cut, transitionDuration=.5), .75, 7/16),
                 ("before-cut", cut, .5 - 2**-26, 1/8), ("at-cut", cut, .5, 3/4)]
        references = {}
        for name, animation, at, phase in cases:
            if phase not in references:
                single = dict(clip=0, speed=0, offset=phase, loop=False)
                references[phase] = image(single, 0, "reference-" + name)
            require(image(animation, at, name) == references[phase], f"{name} disagrees with phase {phase}")
        require(len(set(references.values())) == len(references), "Indistinguishable reference frames")
        print(f"{calls} software CLI calls passed, {len(cases)} exact crossfade comparisons.")
        return

    def verify(actual, expected):
        for key, value in expected.items():
            types = (bool,) if key == "loop" else (int,) if key in ("clip", "nextClip") else (float, int)
            require(type(actual[key]) in types and actual[key] == value, (key, value, actual))

    def read_animation(doc):
        entity, = doc["entities"]
        require(entity["id"] == 17 and entity["shape"] == "model", entity)
        return entity["animation"]

    def inspect(path):
        return read_animation(invoke("inspect", path)["scene"])

    schema = invoke("schema")
    spec = schema["clipTransition"]
    require(spec["easing"] == "smoothstep" and spec["sourceClock"] == "scene" and
            spec["targetClock"] == "relative" and type(spec["disabledClip"]) is int and
            spec["disabledClip"] == -1, spec)
    verify(spec, dict(defaultDuration=.25, maximumTime=86400))
    verify(schema["entityDefaults"]["animation"], dict(LEGACY, **DISABLED))
    old = {key: FADE[key] for key in LEGACY}
    legacy = scene(old, "legacy.meridian")
    verify(inspect(legacy), dict(old, **DISABLED))
    invoke("step", legacy, 0, out="old.meridian")
    compact = json.loads((root / "old.meridian").read_bytes())
    require(read_animation(compact) == old, "Extra fields in compact legacy animation")

    path = "/entities/0/animation/"
    guard = [dict(op="test", path="/entities/0/id", value=17),
             dict(op="test", path=path + "clip", value=0),
             dict(op="test", path=path + "nextClip", value=-1)]
    # The largest uint64 must never compare equal to the signed "disabled" sentinel.
    wide = 2**64 - 1
    for field, value in ((path + "nextClip", wide),
                         (path.rstrip("/"), dict(old, **dict(DISABLED, nextClip=wide)))):
        stale = write("wide.json", [dict(op="test", path=field, value=value),
                                     dict(op="replace", path=path + "clip", value=1)])
        invoke("patch", legacy, stale, out="guarded.meridian", reject=True)
    edit = write("crossfade.json", guard + [dict(op="replace", path=path + key, value=FADE[key])
                                           for key in DISABLED])
    edited = invoke("patch", legacy, edit)
    verify(read_animation(edited), FADE)
    saved = "Crossfade \u0394.meridian"
    invoke("patch", legacy, edit, out=saved)
    verify(read_animation(json.loads((root / saved).read_bytes())), FADE)
    require(invoke("inspect", saved)["scene"] == edited, "Authored transition changed during save")
    invoke("patch", legacy, edit, out=saved, reject=True)
    invoke("patch", saved, edit, out="stale.meridian", reject=True)
    invoke("step", saved, 3, out="advanced.meridian")
    verify(inspect("advanced.meridian"), FADE)
    reset = write("reset.json", [dict(op="remove", path=path + key) for key in DISABLED])
    invoke("patch", saved, reset, out="reset.meridian")
    require(json.loads((root / "reset.meridian").read_bytes()) == compact, "Legacy format did not return")
    verify(inspect("reset.meridian"), dict(old, **DISABLED))

    # Scene validation checks authored ranges independently of the linked GLB's inventory.
    for i, settings in enumerate((dict(clip=0, nextClip=0), dict(FADE, transitionDuration=0),
                                  dict(FADE, nextClip=4095, transitionStart=86400, transitionDuration=86400,
                                       nextOffset=-86400, speed=-100),
                                  dict(FADE, nextOffset=86400, speed=0))):
        expected = {**LEGACY, **DISABLED, **settings}
        invoke("validate", scene(settings))
        target = f"bounds-{i}.meridian"
        invoke("step", scene(settings), 0, out=target)
        verify(inspect(target), expected)

    # Wrong types and tiny excursions that binary32 conversion alone would mask.
    invalid = [dict(clip=wide), dict(clip=0, nextClip=wide),
               dict(nextClip=1), dict(FADE, clip=-1), dict(FADE, nextClip=-1),
               dict(FADE, transitionEnd=1)]
    for key in ("transitionStart", "transitionDuration", "nextOffset"):
        invalid.append(dict(clip=0, **{key: 1}))
        low = -86400.0001 if key == "nextOffset" else -1e-50
        for value in (None, True, "1", low, 86400.0001):
            invalid.append(dict(FADE, **{key: value}))
    invalid.extend(dict(FADE, nextClip=value) for value in (None, True, "1", 1.0, 1.5, -2, 4096, 2**32 + 1))
    for i, settings in enumerate(invalid):
        invoke("validate", scene(settings, f"invalid-{i}.meridian"), reject=True)
    invoke("validate", scene(FADE, shape="box"), reject=True)
    for key, value in (("clip", -1), ("nextClip", -1), ("transitionDuration", 86400.0001)):
        patch = write("bad.json", [dict(op="replace", path=path + key, value=value)])
        invoke("patch", saved, patch, out="bad.meridian", reject=True)

    exported = invoke("package", saved, "--mode", "sequence", out="portable")
    require(exported["mode"] == "sequence" and exported["assets"] == exported["references"] == 1, exported)
    project = root / "portable" / "main.meridian"
    verify(inspect(project), FADE)
    linked = (project.parent / json.loads(project.read_bytes())["entities"][0]["path"]).resolve()
    require(linked.parent == project.parent / "assets" and linked.read_bytes() == (root / glb).read_bytes(),
            "Package lost the linked model")
    print(f"{calls} headless CLI calls passed for crossfade authoring, validation and packaging.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    parser.add_argument("--render", action="store_true", help="Run the software image suite (Xvfb on Linux)")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="Meridian fade ") as temp:
        check(args.cli.resolve(strict=True), Path(temp).resolve(), args.render)
