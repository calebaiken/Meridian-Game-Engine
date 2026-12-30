#!/usr/bin/env python3
"""Exercise a trusted installed Linux archive from a clean, unrelated cwd.

Ubuntu 24.04: python3-pil, xvfb, xauth, xdotool, imagemagick, mesa-vulkan-drivers,
libvulkan1, libsdl2-2.0-0, fonts-liberation2, fonts-dejavu-core and release runtime libraries.
Starts a dedicated Xvfb. Only set MERIDIAN_PRIVATE_DISPLAY=1 inside a private xvfb-run.
    /usr/bin/python3 tests/linux-acceptance.py Meridian-X-linux-x86_64.tar.gz --output captures
"""

import argparse
from contextlib import contextmanager
import hashlib
from io import BytesIO
import json
import os
from pathlib import Path
import re
import shutil
import signal
import stat
import struct
import subprocess
import sys
import tarfile
import tempfile
import time
import traceback
import wave

from PIL import Image, ImageChops, ImageStat


SIZE = (320, 160)
DIMENSIONS = ("--width", "320", "--height", "160")
PROGRAMS = ("Meridian", "meridian-cli", "MeridianPlayer")
LIBRARIES = ("lib/libdxvk_d3d11.so.0", "lib/libdxvk_dxgi.so.0")
RUNTIME = ("MeridianPlayer", *LIBRARIES, "licenses/cgltf-LICENSE.txt", "licenses/json-LICENSE.txt",
           "licenses/DirectXMath-LICENSE.txt", "licenses/DXVK-LICENSE.txt")


def require(condition, explanation):
    if not condition:
        raise RuntimeError(explanation)


def digest(path):
    with path.open("rb") as source:
        return hashlib.file_digest(source, "sha256").hexdigest()


def independent_file(path):
    info = path.lstat()
    require(stat.S_ISREG(info.st_mode) and info.st_nlink == 1 and info.st_size > 0,
            f"Expected an independent, nonempty regular file: {path.name}")
    return digest(path)


def inventory(root, packaged=False):
    """Reject directory aliases too. An independent copy must survive removal of the source."""
    for directory in (root, root / "lib", root / "licenses"):
        require(stat.S_ISDIR(directory.lstat().st_mode), f"Invalid directory {directory.name}")
    result = {name: independent_file(root / name) for name in RUNTIME}
    require(os.access(root / "MeridianPlayer", os.X_OK), "Player is not executable")
    if packaged:
        assets = root / "assets"
        require(stat.S_ISDIR(assets.lstat().st_mode), "Invalid packaged asset directory")
        for name in ("main.meridian", "playback.txt"):
            independent_file(root / name)
    return result


def mapped_libraries(pid, root):
    """Check Linux file identities directly. Spaces in pathnames cannot affect this check."""
    loaded = set()
    for row in Path(f"/proc/{pid}/maps").read_bytes().splitlines():
        _, perms, _, device, inode, *_ = row.split(maxsplit=5)
        if b"x" in perms and inode != b"0":
            major, minor = (int(value, 16) for value in device.split(b":"))
            loaded.add((os.makedev(major, minor), int(inode)))
    found = {}
    for relative in LIBRARIES:
        file = root / relative
        info = file.stat()
        found[file.name] = (info.st_dev, info.st_ino) in loaded
    return found


def font_candidates():
    # Report only readable candidates in the native editor's order. Loading is not inferred.
    ttf = Path("/usr/share/fonts")
    liberation = ttf / "truetype/liberation2"
    dejavu = ttf / "truetype/dejavu"
    alternate = ttf / "TTF"
    files = {
        "ui": [liberation / "LiberationSans-Regular.ttf", dejavu / "DejaVuSans.ttf",
               alternate / "DejaVuSans.ttf"],
        "bold": [liberation / "LiberationSans-Bold.ttf", dejavu / "DejaVuSans-Bold.ttf",
                 alternate / "DejaVuSans-Bold.ttf"],
        "serif": [dejavu / "DejaVuSerif.ttf", alternate / "DejaVuSerif.ttf",
                  liberation / "LiberationSerif-Regular.ttf"],
        "symbols": [dejavu / "DejaVuSans.ttf", alternate / "DejaVuSans.ttf"],
    }
    return {name: [p.name for p in paths if p.is_file() and os.access(p, os.R_OK)] or ["ImGui default"]
            for name, paths in files.items()}


def relocate(archive, scratch):
    """Extract once, move the entire install, and retain no copy in its old location."""
    stage = scratch / "stage"
    stage.mkdir()
    with tarfile.open(archive, "r:gz") as package:
        package.extractall(stage, filter="data")
    top = stage / archive.name.removesuffix(".tar.gz")
    require(list(stage.iterdir()) == [top] and top.is_dir() and not top.is_symlink(),
            "The archive must contain one matching release directory")
    install = top.rename(scratch / "Studio Δ")
    stage.rmdir()
    for name in PROGRAMS:
        exe = install / name
        require(exe.is_file() and not exe.is_symlink() and os.access(exe, os.X_OK),
                f"Missing or non-executable {name}")
    return install


def fixture(source):
    """Orthographic 10 m span. At 160 px high, 1 m always projects to 16 px."""
    source.mkdir()
    # The asymmetric image detects swapped channels and vertical/horizontal flips.
    card = Image.new("RGB", (4, 4))
    for i, color in enumerate(("red", "lime", "blue", "yellow")):
        x, y = (i % 2) * 2, (i // 2) * 2
        card.paste(color, (x, y, x + 2, y + 2))
    card.save(source / "quadrants.png")
    with wave.open(str(source / "quiet.wav"), "wb") as audio:
        audio.setparams((1, 2, 48000, 0, "NONE", ""))
        audio.writeframes(bytes(9600))
    scene = source / "Calibration Ω.meridian"
    scene.write_text(json.dumps({
        "version": 1, "name": "Calibration", "dimension": "2D", "style": "clean", "duration": 2,
        "camera": {"position": [0, 0, -10], "target": [0, 0, 0], "span": 10},
        "environment": {"background": [0, 0, 0], "shadows": False},
        "physics": {"hz": 4, "gravity": [0, 0, 0], "damping": 0},
        "audio": [{"path": "quiet.wav", "duration": 0.1}],
        "actions": [{"id": 7, "name": "Translate", "bindings": ["T"]}],
        "entities": [
            {"id": 1, "name": "Color card", "shape": "sprite", "path": "quadrants.png",
             "position": [-4, 0, 0], "size": [4, 4, 1], "color": [1, 1, 1]},
            {"id": 2, "name": "Position marker", "shape": "box", "color": [1, 1, 1],
             "position": [4, 0, 0], "size": [2, 2, 1], "body": "dynamic",
             "responses": [{"action": 7, "kind": "onPress", "vector": [0, -8, 0]}],
             "keys": [{"time": 0, "position": [4, 0, 0], "size": [2, 2, 1]},
                      {"time": 1, "position": [4, 2, 0], "size": [2, 2, 1]}]},
        ],
    }), encoding="utf-8")
    return scene


def load_png(path):
    with Image.open(path) as image:
        require(image.format == "PNG" and image.size == SIZE, f"{path.name}: expected {SIZE} PNG")
        if "A" in image.getbands():
            require(image.getchannel("A").getextrema() == (255, 255), f"{path.name}: transparency")
        return image.convert("RGB")


def check_card(image, marker_y, name):
    """Probe interiors away from texture interpolation, antialiasing and silhouettes."""
    # Also works on the live player surface when its aspect differs.
    scale = image.height / SIZE[1]
    for x, y, expected in [(80, 64, "100"), (112, 64, "010"), (80, 96, "001"), (112, 96, "110"),
                           (20, 24, "000"), (224, marker_y, "111"),
                           (224, 80 if marker_y != 80 else 48, "000")]:
        px, py = round(image.width / 2 + (x - 160) * scale), round(y * scale)
        rgb = ImageStat.Stat(image.crop((px - 2, py - 2, px + 3, py + 3))).mean
        require(all(v > 180 if c == "1" else v < 60 for v, c in zip(rgb, expected)),
                f"{name} at ({px}, {py}): expected RGB mask {expected}, got {rgb}")


def stepped_marker(image, evidence):
    """At 4 Hz the on-press velocity of -8 m/s gives one 2 m step, or 32 fixture pixels."""
    scale = image.height / SIZE[1]
    px = round(image.width / 2 + 64 * scale)
    for name, y in (("before", 80), ("after", 112)):
        py = round(y * scale)
        region = image.crop((px - 2, py - 2, px + 3, py + 3))
        evidence[name] = ImageStat.Stat(region).mean
    return max(evidence["before"]) < 60 and min(evidence["after"]) > 180


def check_volume(image):
    # A 3D perspective render must include a lit surface, a dark backdrop and tonal detail.
    gray = image.convert("L")
    center = gray.crop((116, 36, 204, 124))
    dark = ImageStat.Stat(gray.crop((0, 0, 24, 24))).mean[0]
    require(dark < 50 and sum(center.histogram()[65:]) > 1500 and
            ImageStat.Stat(center).stddev[0] > 9, "Expected centered shaded sphere on dark background")


def changed(a, b, threshold=35):
    diff = ImageChops.difference(a.convert("L"), b.convert("L"))
    return sum(diff.histogram()[threshold:])


def panel(image):
    cx, cy = image.width // 2, image.height // 2
    return image.crop((cx - 210, cy - 180, cx + 210, cy + 180))


def editor_ready(image, evidence=None):
    # Each pane must contain light text, and the central viewport must actually draw.
    gray = image.convert("L")
    boxes = [(0, 0, image.width, 82), (0, 82, 160, image.height),
             (image.width - 202, 82, image.width, image.height)]
    bright = [sum(gray.crop(box).histogram()[140:]) for box in boxes]
    contrast = ImageStat.Stat(panel(gray)).stddev[0]
    if evidence is not None:
        evidence.update(size=image.size, top_bright=bright[0], left_bright=bright[1],
                        right_bright=bright[2], center_luma_stddev=round(contrast, 3))
    return image.width >= 904 and image.height >= 572 and min(bright) > 90 and contrast > 3


def editor_snapshot(path, evidence=None):
    with path.open("rb") as file:
        header = file.read(54)
    require(header.startswith(b"BM") and len(header) == 54 and
            struct.unpack_from("<IIiiHHI", header, 10) == (54, 40, 1422, -853, 1, 32, 0)
            and path.stat().st_size == 54 + 1422 * 853 * 4, "Unexpected native BMP layout")
    with Image.open(path) as bitmap:
        image = bitmap.convert("RGB")
    require(editor_ready(image, evidence), f"Snapshot missing editor chrome or viewport: {evidence}")
    # Pure red, green and blue interiors must be present in the scene viewport,
    # independent of the ambient colors of the editor itself.
    rgb = image.crop((220, 100, 1110, 770)).split()
    primaries = []
    for n in range(3):
        other = ImageChops.lighter(rgb[(n + 1) % 3], rgb[(n + 2) % 3])
        primaries.append(sum(ImageChops.subtract(rgb[n], other).histogram()[150:]))
    if evidence is not None:
        evidence["primary_pixels_rgb"] = primaries
    require(min(primaries) > 500, f"Missing calibration primary in editor snapshot: {primaries}")
    return image


def deadline(*_):
    raise TimeoutError("Linux acceptance exceeded its 100 s total budget")


def private_display():
    # xdotool uses global XTEST events. Never reuse an ambient desktop by default.
    attested = os.environ.get("MERIDIAN_PRIVATE_DISPLAY") == "1"
    display = os.environ.get("DISPLAY", "")
    if attested and display:
        require(re.fullmatch(r":[0-9]+(?:[.][0-9]+)?", display), "Expected a local private Xvfb")
        return
    require(shutil.which("xvfb-run") and shutil.which("xauth"), "Install xvfb and xauth")
    env = dict(os.environ, MERIDIAN_PRIVATE_DISPLAY="1")
    env.pop("DISPLAY", None)
    env.pop("XAUTHORITY", None)
    os.execvpe("xvfb-run", ["xvfb-run", "-a", "-s", "-screen 0 1600x1000x24 -nolisten tcp",
                           sys.executable, *sys.argv], env)


class Acceptance:
    def __init__(self, scratch, out, report):
        self.scratch, self.out, self.report = scratch, out, report
        self.cwd = scratch / "empty working directory"
        self.cwd.mkdir()
        # CI runners sometimes carry settings for a different display, loader or driver.
        # Keep build secrets and per-user graphics configuration out of the launched apps.
        self.env = {key: os.environ[key] for key in ("DISPLAY", "XAUTHORITY", "LP_NUM_THREADS")
                    if key in os.environ}
        self.env["PATH"] = "/usr/bin:/bin"
        for key in ("HOME", "XDG_RUNTIME_DIR", "XDG_CACHE_HOME", "XDG_CONFIG_HOME", "XDG_DATA_HOME"):
            folder = scratch / key
            folder.mkdir(mode=0o700)
            self.env[key] = str(folder)
        icds = sorted(Path("/usr/share/vulkan/icd.d").glob("lvp_icd*.json"))
        require(icds, "Mesa lavapipe ICD missing")
        icd = next((p for p in icds if "x86_64" in p.name), icds[0])
        self.env.update(SDL_VIDEODRIVER="x11", SDL_AUDIODRIVER="dummy", LIBGL_ALWAYS_SOFTWARE="1",
                        VK_ICD_FILENAMES=str(icd), VK_DRIVER_FILES=str(icd), DXVK_LOG_LEVEL="warn",
                        DXVK_LOG_PATH="none", LC_ALL="C.UTF-8")
        self.report.update(icd=icd.name, font_candidates=font_candidates(),
                           display="private Xvfb", video_driver="x11", audio_driver="dummy",
                           display_pixels=self.run("xdotool", "getdisplaygeometry", timeout=2).decode().strip())

    def run(self, *args, timeout=20, reject=None):
        result = subprocess.run(args, cwd=self.cwd, env=self.env, stdin=subprocess.DEVNULL,
                                capture_output=True, timeout=timeout)
        diagnostic = result.stderr.decode("utf-8", "replace").strip()
        expected = (result.returncode == 1 and reject in diagnostic.lower()
                    if reject else result.returncode == 0)
        require(expected, f"{args[:2]} returned {result.returncode}: {diagnostic[-1800:]}")
        return result.stdout

    def cli(self, *args):
        result = json.loads(self.run(self.install / "meridian-cli", *args))
        require(result.get("ok") is True, f"Unsuccessful CLI {args[0]} report")
        return result

    def render(self, scene, name, *options):
        path = self.out / (name + ".png")
        result = self.cli("render", scene, *options, *DIMENSIONS, "--out", path)
        facts = {k: result.get(k) for k in ("backend", "adapter", "software", "frames", "width", "height")}
        self.report[name] = facts
        require(facts["backend"] == "Vulkan (DXVK Native)" and facts["software"] is True
                and any(x in str(facts["adapter"]).lower() for x in ("llvmpipe", "lavapipe"))
                and facts["frames"] == 1 and (facts["width"], facts["height"]) == SIZE,
                f"Unexpected render report {facts}")
        return load_png(path)

    def package(self, scene, mode):
        package = self.scratch / mode
        result = self.cli("package", scene, "--out", package, "--mode", mode)
        runtime = inventory(package, packaged=True)
        for name, value in runtime.items():
            require(value == self.report["runtime_sha256"][name], f"{mode}: mismatched {name}")
        require(result["mode"] == mode and result["assets"] == result["references"] == 2
                and result["bytes"] == sum(p.stat().st_size for p in package.rglob("*") if p.is_file()),
                f"{mode}: invalid manifest mode, counts or byte total")
        require((package / "playback.txt").read_bytes() == (mode + "\n").encode(), "Wrong playback mode")
        target = package.rename(self.scratch / ("Relocated Ω " + mode))
        exe = target / "MeridianPlayer"
        paths = list((target / "assets").iterdir())
        originals = [scene.parent / filename for filename in ("quadrants.png", "quiet.wav")]
        assets = sorted(map(independent_file, paths))
        require(result["assetBytes"] == sum(p.stat().st_size for p in paths)
                and assets == sorted(map(digest, originals)),
                f"{mode} package asset mismatch")
        self.report[mode] = {k: result[k] for k in ("assets", "references", "bytes", "assetBytes")}
        self.report[mode].update(independent_runtime_files=len(runtime), asset_sha256=assets)
        return exe

    def window_id(self, proc):
        # Only send keyboard events to an SDL window owned by this child PID.
        end = time.monotonic() + 20
        while time.monotonic() < end:
            require(proc.poll() is None, f"Window closed during startup, exit {proc.returncode}")
            found = subprocess.run(["xdotool", "search", "--onlyvisible", "--all", "--pid",
                                    str(proc.pid), "--name", "Meridian|Simulation|Sequence"],
                                   env=self.env, capture_output=True, timeout=2)
            if found.returncode == 0 and found.stdout.strip():
                return found.stdout.splitlines()[-1].decode("ascii")
            time.sleep(0.15)
        raise TimeoutError(f"No visible Meridian window for PID {proc.pid}")

    @contextmanager
    def window(self, label, *args):
        with (self.out / (label + ".log")).open("xb") as log:
            proc = subprocess.Popen(args, cwd=self.cwd, env=self.env, stdin=subprocess.DEVNULL,
                                    stdout=log, stderr=subprocess.STDOUT)
            try:
                self.window_handle = self.window_id(proc)
                self.run("xdotool", "windowfocus", self.window_handle, "mousemove",
                         "--window", self.window_handle, "10", "10", timeout=3)
                yield proc.pid
                require(proc.wait(timeout=6) == 0, f"{label}: window did not exit cleanly")
            finally:
                if proc.poll() is None:
                    proc.kill()
                    proc.wait(timeout=2)

    def check_mappings(self, label, pid, directory):
        # Called after a completed frame to include libraries loaded during device setup.
        mapped = mapped_libraries(pid, directory)
        self.report.setdefault("mapped_libraries", {})[label] = mapped
        require(all(mapped.values()), f"{label}: missing bundled library mappings {mapped}")

    def key(self, key):
        focused = self.run("xdotool", "getwindowfocus", "-f", timeout=2).decode().strip()
        require(focused == self.window_handle, f"Lost window focus before {key}")
        self.run("xdotool", "key", "--delay", "100", key, timeout=3)

    def title(self, phrase):
        end = time.monotonic() + 6
        while time.monotonic() < end:
            raw = self.run("xdotool", "getwindowname", self.window_handle, timeout=2)
            title = raw.decode("utf-8", "replace").strip()
            require("Audio unavailable" not in title, f"SDL dummy playback failed: {title}")
            if phrase in title:
                self.report.setdefault("player_titles", []).append(title)
                return
            time.sleep(0.1)
        raise TimeoutError(f"Expected {phrase!r}, last player title was {title!r}")

    def capture(self, label, predicate):
        # Poll presented pixels rather than treating a mapped SDL surface as a rendered frame.
        end = time.monotonic() + 9
        previous = None
        stats = self.report.setdefault("frames", {}).setdefault(label, {})
        while time.monotonic() < end:
            data = self.run("import", "-silent", "-window", self.window_handle, "PNG24:-", timeout=5)
            image = Image.open(BytesIO(data)).convert("RGB")
            delta = changed(image, previous) if previous is not None and previous.size == image.size else None
            stats.update(size=image.size, successive_pixel_changes=delta)
            if predicate(image, stats) and delta is not None and delta < image.width * image.height * 0.002:
                (self.out / (label + ".png")).write_bytes(data)
                return image
            previous = image
            time.sleep(0.12)
        previous.save(self.out / (label + "-failure.png"))
        raise TimeoutError(f"{label}: no stable frame meeting image criteria: {stats}")

    def editor(self, scene):
        path = self.scratch / "Scene Δ.bmp"
        self.run(self.install / "Meridian", "--snapshot", path, scene)
        stats = self.report.setdefault("frames", {}).setdefault("editor-scene", {})
        try:
            editor_snapshot(path, stats).save(self.out / "editor-scene.png")
        except Exception:
            if path.is_file():
                shutil.copyfile(path, self.out / "editor-scene-failure.bmp")
            raise
        with self.window("editor", self.install / "Meridian") as pid:
            start = self.capture("editor", editor_ready)
            self.check_mappings("editor", pid, self.install)
            center = panel(start)

            def command_visible(image, observation):
                inside = panel(image)
                count = changed(center, inside)
                text = sum(inside.convert("L").histogram()[135:])
                observation.update(changed_pixels=count, bright_pixels=text)
                return count > 1800 and text > 700

            def restored(image, observation):
                residual = changed(center, panel(image))
                observation.update(residual_pixels=residual, allowed_below=opened * 0.12)
                return editor_ready(image, observation) and residual < opened * 0.12

            self.key("ctrl+p")
            dialog = self.capture("editor-commands", command_visible)
            opened = changed(center, panel(dialog))
            self.key("Escape")
            after = self.capture("editor-restored", restored)
            self.report["editor"] = {"size": start.size, "opened_pixels": opened,
                                     "residual_pixels": changed(center, panel(after))}
            self.key("alt+F4")

    def playback(self, simulation, sequence, baseline, keyed):
        trace = self.scratch / "trace.json"
        trace.write_text('[{"tick":0,"action":"Translate","down":true}]', encoding="utf-8")
        cases = [
            ("player-start", simulation, ("--ticks", "0"), 80, baseline),
            ("player-input", simulation, ("--ticks", "1", "--input", trace), 112, None),
            ("player-sequence", sequence, ("--time", "1"), 48, keyed),
        ]
        for label, exe, args, y, expected in cases:
            path = self.out / (label + ".png")
            self.run(exe, *args, *DIMENSIONS, "--snapshot", path)
            actual = load_png(path)
            check_card(actual, y, label)
            if expected is not None:
                require(not ImageChops.difference(expected, actual).getbbox(),
                        f"{label}: unpacked player RGB pixels differ from CLI")
        existing = self.out / "player-sequence.png"
        original = digest(existing)
        self.run(sequence, "--time", "0", "--snapshot", existing, *DIMENSIONS, reject="new")
        require(digest(existing) == original, "Player changed existing PNG")
        blocked = self.out / "unexpected.png"
        self.run(simulation, "--time", "1", "--snapshot", blocked, *DIMENSIONS, reject="sequence")
        require(not blocked.exists(), "Invalid mode wrote an output file")
        with self.window("player", simulation, "--paused", "--width", "640", "--height", "320") as pid:
            self.title("Simulation paused")
            frame = self.capture("player-window", lambda im, _: sum(im.convert("L").histogram()[160:]) > 900)
            self.check_mappings("player", pid, simulation.parent)
            check_card(frame, 80, "Live player")
            self.key("F6")
            self.title("Simulation  |")
            self.key("F8")
            self.title("M unmute")
            self.key("F8")
            self.title("M mute")
            self.key("F6")
            self.title("Simulation paused")
            self.key("t")
            self.key("F7")
            moved = self.capture("player-stepped", stepped_marker)
            check_card(moved, 112, "Live player single step")
            self.title("Simulation paused")
            self.key("Escape")

    def exercise(self, archive):
        self.install = relocate(archive, self.scratch)
        self.report["runtime_sha256"] = inventory(self.install)
        self.report["programs"] = {name: digest(self.install / name) for name in PROGRAMS}
        print("Relocated release, rendering CLI fixtures", flush=True)
        source = self.scratch / "Authored"
        scene = fixture(source)
        baseline = self.render(scene, "cli-initial", "--time", "0")
        check_card(baseline, 80, "CLI initial")
        keyed = self.render(scene, "cli-keyed", "--time", "1")
        check_card(keyed, 48, "CLI at one second")
        volume = source / "Lighting.meridian"
        volume.write_text(json.dumps({
            "version": 1, "dimension": "3D", "style": "realistic",
            "camera": {"position": [0, 0, -6], "target": [0, 0, 0], "fov": 35},
            "environment": {"background": [0, 0, 0], "ambient": 0.2, "intensity": 2,
                            "sun": [-0.5, 0.9, -1], "shadows": False},
            "entities": [{"id": 1, "shape": "sphere", "color": [0.85, 0.85, 0.85],
                          "size": [2.5, 2.5, 2.5], "roughness": 0.7, "segments": 48}]
        }), encoding="utf-8")
        check_volume(self.render(volume, "cli-sphere"))
        print("Checking editor window, Commands and Escape", flush=True)
        self.editor(scene)
        print("Packaging both modes and removing access to original paths", flush=True)
        simulation = self.package(scene, "simulation")
        sequence = self.package(scene, "sequence")
        source.rename(self.scratch / "Former source")
        require(all(digest(self.install / key) == value
                    for key, value in self.report["programs"].items()), "Installed executable changed")
        self.install.rename(self.scratch / "Former install")
        self.playback(simulation, sequence, baseline, keyed)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    require(sys.platform == "linux" and sys.version_info >= (3, 12), "Use Ubuntu 24.04 Python 3.12+")
    archive = args.archive.resolve(strict=True)
    require(archive.name.endswith(".tar.gz"), "Supply the original installed .tar.gz")
    for command in ("xdotool", "import"):
        require(shutil.which(command), f"Missing {command}")
    private_display()
    start = time.monotonic()
    signal.signal(signal.SIGALRM, deadline)
    signal.alarm(100)
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    require(not any(out.iterdir()), "Use a fresh or empty evidence directory")
    report = {"archive": archive.name, "ok": False}
    try:
        report["sha256"] = digest(archive)
        with tempfile.TemporaryDirectory(prefix="meridian-linux-") as temp:
            Acceptance(Path(temp), out, report).exercise(archive)
        report["ok"] = True
    except Exception as error:
        report["error"] = str(error)
        traceback.print_exc()
    finally:
        signal.alarm(0)
        report["seconds"] = round(time.monotonic() - start, 3)
        info = json.dumps(report, ensure_ascii=False, indent=2)
        (out / "acceptance.json").write_text(info + "\n", encoding="utf-8")
        print(info, flush=True)
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
