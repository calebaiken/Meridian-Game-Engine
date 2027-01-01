#!/usr/bin/env python3
"""Exercise a trusted installed Linux archive from a clean, unrelated cwd.

Ubuntu 24.04: python3-pil, xvfb, xauth, xdotool, ffmpeg, x11-utils, x11-xserver-utils, mesa-vulkan-drivers,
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
    for notice in ('imgui.txt', 'ProggyClean-LICENSE.txt'):
        independent_file(install / 'licenses' / notice)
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


def focus_fixture(scene):
    """Three strips subtending 10 by 62 pixels at 320 by 180. Only the green strip is in focus."""
    entities = []
    for i, (name, depth, x) in enumerate((("Near", .25, -86), ("Focal plane", .5, 0), ("Far", 1., 86))):
        scale = depth / 90
        entities.append({"id": i+1, "name": name, "shape": "plane", "position": [x*scale, 0, depth],
                         "size": [10*scale, 62*scale, .001], "emission": 1,
                         "color": [int(j == i) for j in range(3)]})
    scene.write_text(json.dumps({
        "version": 1, "name": "Focus check", "dimension": "3D", "style": "clean",
        "camera": {"position": [0, 0, 0], "target": [0, 0, .5], "fov": 90,
                   "apertureMm": 220, "focusMeters": .5},
        "environment": {"background": [0, 0, 0], "ambient": 0, "intensity": 0, "shadows": False},
        "entities": entities,
    }), encoding="utf-8")


def preview_strips(image, evidence):
    # Locate green first. This avoids dependence on the titlebar and font metrics.
    cx, cy = image.width // 2, image.height // 2
    r, g, b = image.convert("RGB").crop((cx-200, cy-175, cx+200, cy+175)).split()
    def dominant(channel, a, b, level):
        return ImageChops.subtract(channel, ImageChops.lighter(a, b)).point(
            lambda value: 255 if value >= level else 0)
    green = dominant(g, r, b, 175).getbbox()
    if not green:
        return False
    x, y, x2, y2 = green
    evidence.update(green_bounds=green)
    if not (8 <= x2-x <= 12 and 59 <= y2-y <= 65 and abs(x+x2-400) <= 8):
        return False
    mid = (y+y2)//2
    def width(mask, offset):
        center = (x+x2)//2 + offset
        extent = mask.crop((center-32, mid-8, center+32, mid+8)).getbbox()
        return extent[2]-extent[0] if extent else 0
    near = width(dominant(r, g, b, 60), -86)
    far = width(dominant(b, r, g, 60), 86)
    evidence.update(strip_widths=[near, x2-x, far])
    # Near and far circles of confusion have diameters 39.6 and 19.8 pixels.
    # Finite pupil support and bilinear display filtering affect the last few pixels.
    return 32 <= near <= 52 and 20 <= far <= 32 and near >= far+9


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


def scene_visible(image, evidence):
    # Inspect the scene viewport independently of text/icons in the side panels.
    ready = editor_ready(image, evidence)
    if image.width < 904 or image.height < 572:
        return False
    rgb = image.crop((220, 100, image.width - 312, image.height - 83)).split()
    primaries = []
    for n in range(3):
        other = ImageChops.lighter(rgb[(n + 1) % 3], rgb[(n + 2) % 3])
        primaries.append(sum(ImageChops.subtract(rgb[n], other).histogram()[150:]))
    evidence["primary_pixels_rgb"] = primaries
    return ready and min(primaries) > 500


def editor_snapshot(path, evidence=None):
    with path.open("rb") as file:
        header = file.read(54)
    require(header.startswith(b"BM") and len(header) == 54 and
            struct.unpack_from("<IIiiHHI", header, 10) == (54, 40, 1422, -853, 1, 32, 0)
            and path.stat().st_size == 54 + 1422 * 853 * 4, "Unexpected native BMP layout")
    with Image.open(path) as bitmap:
        image = bitmap.convert("RGB")
    if evidence is None:
        evidence = {}
    require(scene_visible(image, evidence), f"Snapshot missing editor chrome or scene: {evidence}")
    return image


class BudgetExpired(TimeoutError):
    pass


def deadline(*_):
    raise BudgetExpired("Linux acceptance exceeded its 100 s total budget")


def child_status(code):
    if code is None:
        return "alive"
    if code >= 0:
        return f"exit {code}"
    try:
        name = signal.Signals(-code).name
    except ValueError:
        name = "unknown"
    return f"exit {code}, signal {-code} ({name})"


def grab_commands(display, size):
    # Both tools return decoded pixels as lossless PNG. Never guess the memory layout
    # from depth or stride when Xvfb exposes multiple visuals for the same drawable.
    # An explicit xdisplay prevents Pillow from falling back to a user's desktop tool.
    grab = ("import os,sys; from PIL import ImageGrab; "
            "im = ImageGrab.grab(xdisplay=os.environ['DISPLAY']); "
            "im.save(sys.stdout.buffer, format='PNG', compress_level=1)")
    return {
        "Pillow/XCB": (sys.executable, "-I", "-B", "-c", grab),
        "ffmpeg/x11grab": ("ffmpeg", "-nostdin", "-loglevel", "error", "-f", "x11grab",
                           "-draw_mouse", "0", "-video_size", f"{size[0]}x{size[1]}",
                           "-framerate", "10", "-i", display, "-frames:v", "1",
                           "-threads", "1", "-c:v", "png", "-f", "image2pipe", "pipe:1"),
    }


class ClientChanged(Exception):
    """The X server has not yet presented a stable, viewable client."""


def client_bounds(info):
    fields = dict(re.findall(r"^\s*([^:\n]+?):\s*([^\n]+)", info, re.MULTILINE))
    if fields.get("Map State", "").strip() != "IsViewable":
        raise ClientChanged("Client not viewable")
    x, y, width, height = (int(fields[name]) for name in
                           ("Absolute upper-left X", "Absolute upper-left Y", "Width", "Height"))
    if width < 1 or height < 1:
        raise ClientChanged(f"Client has invalid dimensions {width}x{height}")
    return x, y, x + width, y + height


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
        geometry = self.run("xdotool", "getdisplaygeometry", timeout=2).decode().strip()
        self.screen = tuple(map(int, geometry.split()))
        require(len(self.screen) == 2 and min(self.screen) > 0, f"Invalid display geometry {geometry}")
        self.grabbers = grab_commands(self.env["DISPLAY"], self.screen)
        self.order = list(self.grabbers)
        self.report.update(icd=icd.name, font_candidates=font_candidates(),
                           display="private Xvfb", video_driver="x11", audio_driver="dummy",
                           display_pixels=geometry)
        # Keep XRandR diagnostics separate from the renderer and from SDL's own mode report.
        try:
            mode = self.x11("xrandr", "--current")
            (self.out / "xrandr.log").write_bytes(mode)
            self.report["xrandr_current"] = [line.strip() for line in
                                             mode.decode("utf-8", "replace").splitlines() if "*" in line]
        except (ClientChanged, FileNotFoundError, subprocess.TimeoutExpired) as error:
            self.report["xrandr_error"] = str(error)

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

    def x11(self, *args):
        result = subprocess.run(args, cwd=self.cwd, env=self.env, stdin=subprocess.DEVNULL,
                                capture_output=True, timeout=2)
        if result.returncode:
            detail = result.stderr.decode("utf-8", "replace").strip()[-180:]
            raise ClientChanged(f"{args[0]} returned {result.returncode}: {detail}")
        return result.stdout

    def desktop(self, evidence):
        for name in tuple(self.order):
            try:
                data = self.x11(*self.grabbers[name])
                with Image.open(BytesIO(data)) as image:
                    require(image.format == "PNG" and image.size == self.screen,
                            f"Expected Xvfb desktop {self.screen}, got {image.format} {image.size}")
                    pixels = image.convert("RGB")
            except BudgetExpired:
                raise
            except (ClientChanged, OSError, RuntimeError, ValueError, subprocess.TimeoutExpired) as error:
                evidence.setdefault("grab_errors", {})[name] = str(error)[-350:]
                continue
            if name != self.order[0]:
                self.order.reverse()
            evidence["grabber"] = name
            return pixels
        raise ClientChanged(f"No working X11 grabber: {evidence['grab_errors']}")

    def client(self):
        # Query only visible windows owned by this process, including after SDL remaps one.
        require(self.proc.poll() is None, f"Window lost: {child_status(self.proc.returncode)}")
        matches = self.x11("xdotool", "search", "--onlyvisible", "--all", "--pid",
                           str(self.proc.pid), "--name", "Meridian|Simulation|Sequence").splitlines()
        if not matches:
            raise ClientChanged("No visible Meridian window")
        wid = matches[-1].decode("ascii")
        info = self.x11("xwininfo", "-id", hex(int(wid))).decode("utf-8", "replace")
        return wid, client_bounds(info)

    def focus(self, wid):
        self.x11("xdotool", "windowfocus", wid, "mousemove", "--window", wid, "10", "10")
        self.window_handle = wid

    def wait_for_window(self):
        end = time.monotonic() + 20
        reason = "not visible"
        while time.monotonic() < end:
            try:
                self.focus(self.client()[0])
                return
            except (ClientChanged, subprocess.TimeoutExpired) as error:
                reason = str(error)
                time.sleep(0.15)
        raise TimeoutError(f"No usable Meridian window: {reason}")

    @contextmanager
    def window(self, label, *args):
        with (self.out / (label + ".log")).open("xb") as log:
            proc = subprocess.Popen(args, cwd=self.cwd, env=self.env, stdin=subprocess.DEVNULL,
                                    stdout=log, stderr=subprocess.STDOUT)
            try:
                self.proc = proc
                self.current_step = "window startup"
                self.wait_for_window()
                yield proc.pid
                self.current_step = "window close"
                require(proc.wait(timeout=6) == 0, f"{label}: window did not exit cleanly")
            except BudgetExpired:
                raise
            except Exception as original:
                state = self.report.setdefault("child_state", {})
                state[label] = child_status(proc.poll())
                self.report.setdefault("failed_step", {})[label] = self.current_step
                # Retain a direct desktop witness even for errors before the first client crop.
                try:
                    stats = self.report.setdefault("frames", {}).setdefault(label + "-desktop-failure", {})
                    root = self.desktop(stats)
                    root.save(self.out / (label + "-desktop-failure.png"))
                except BudgetExpired:
                    raise
                except (ClientChanged, subprocess.TimeoutExpired, RuntimeError, OSError) as error:
                    self.report.setdefault("desktop_capture_error", {})[label] = str(error)
                if proc.poll() is not None:
                    state[label] = child_status(proc.returncode)
                    self.report.setdefault("child_returncode", {})[label] = proc.returncode
                    raise RuntimeError(f"{label} {state[label]} during {self.current_step}") from original
                raise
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
        self.current_step = f"key {key}"
        focused = self.run("xdotool", "getwindowfocus", "-f", timeout=2).decode().strip()
        require(focused == self.window_handle, f"Lost window focus before {key}")
        self.run("xdotool", "key", "--delay", "100", key, timeout=3)

    def title(self, phrase):
        self.current_step = f"waiting for player title {phrase!r}"
        end = time.monotonic() + 6
        title = ""
        while time.monotonic() < end:
            try:
                wid, _ = self.client()
                if self.window_handle != wid:
                    self.focus(wid)
                raw = self.x11("xdotool", "getwindowname", self.window_handle)
            except (ClientChanged, subprocess.TimeoutExpired) as error:
                # X11 can invalidate the window before waitpid reports the child exit.
                self.report["last_title_retry"] = str(error)
                time.sleep(0.1)
                continue
            title = raw.decode("utf-8", "replace").strip()
            require("Audio unavailable" not in title, f"SDL dummy playback failed: {title}")
            if phrase in title:
                self.report.setdefault("player_titles", []).append(title)
                return
            time.sleep(0.1)
        raise TimeoutError(f"Expected {phrase!r}, last player title was {title!r}")

    def capture(self, label, predicate):
        # Read the visible Xvfb root without selecting or locking the Vulkan swapchain window.
        self.current_step = f"capturing {label}"
        end = time.monotonic() + 9
        previous = last = previous_client = None
        stats = self.report.setdefault("frames", {}).setdefault(label, {})
        stats.update(attempts=0, client_retries=0, rejected_frames=0)
        try:
            while time.monotonic() < end:
                stats["attempts"] += 1
                try:
                    wid, bounds = self.client()
                    if wid != self.window_handle:
                        self.focus(wid)
                    root = self.desktop(stats)
                    if self.client() != (wid, bounds):
                        raise ClientChanged("Client moved or changed while capturing")
                    x, y, right, bottom = bounds
                    if x < 0 or y < 0 or right > root.width or bottom > root.height:
                        raise ClientChanged(f"Client {bounds} outside desktop {root.size}")
                    last = root.crop(bounds)
                    del root
                except (ClientChanged, subprocess.TimeoutExpired) as error:
                    stats["client_retries"] += 1
                    stats["last_retry"] = str(error)
                    previous = None
                    time.sleep(0.12)
                    continue
                source = wid, bounds, stats["grabber"]
                delta = changed(last, previous) if previous is not None and previous_client == source else None
                stats.update(bounds=bounds, size=last.size, successive_pixel_changes=delta)
                if predicate(last, stats):
                    if delta is not None and delta < last.width * last.height * 0.002:
                        last.save(self.out / (label + ".png"))
                        return last
                    previous = last
                    previous_client = source
                else:
                    stats["rejected_frames"] += 1
                    # A valid but stale or blank root can still be returned by a capture tool.
                    if stats["rejected_frames"] % 2 == 0:
                        self.order.reverse()
                    previous = None
                time.sleep(0.12)
            raise TimeoutError(f"{label}: no stable frame meeting image criteria: {stats}")
        except Exception:
            if last is not None:
                last.save(self.out / (label + "-failure.png"))
            raise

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
        with self.window("editor", self.install / "Meridian", scene) as pid:
            start = self.capture("editor", scene_visible)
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
                return scene_visible(image, observation) and residual < opened * 0.12

            self.key("ctrl+p")
            dialog = self.capture("editor-commands", command_visible)
            opened = changed(center, panel(dialog))
            self.key("Escape")
            after = self.capture("editor-restored", restored)
            self.report["editor"] = {"size": start.size, "opened_pixels": opened,
                                     "residual_pixels": changed(center, panel(after))}
            self.performance(after)
            self.key("alt+F4")

    def performance(self, original):
        """Open the performance panel, toggle the grid twice and verify inspector restoration."""
        w, h = original.size
        box = (w - 310, 67, w - 10, h - 48)
        inspector = original.crop(box)

        def toggle():
            # XTEST is restricted to the private, fixed-size Xvfb display.
            wid, bounds = self.client()
            require(wid == self.window_handle and (bounds[2] - bounds[0], bounds[3] - bounds[1]) == (w, h),
                    "Editor moved during the performance check")
            self.focus(wid)
            self.x11("xdotool", "mousemove", "--window", wid, str(w - 60), str(h - 15),
                     "sleep", "0.15", "mousedown", "1", "sleep", "0.15", "mouseup", "1",
                     "sleep", "0.15", "mousemove", "--window", wid, "10", "10")

        def loaded(image, observation):
            pane = image.crop(box)
            delta = changed(inspector, pane)
            r, g, b = pane.split()
            # GPU labels are teal even when the backend has no timestamp yet.
            teal = sum(ImageChops.subtract(ImageChops.darker(g, b), r).histogram()[32:])
            observation.update(inspector_pixel_changes=delta, teal_pixels=teal)
            return scene_visible(image, observation) and delta > 1200 and teal > 18

        def closed(image, observation):
            delta = changed(inspector, image.crop(box))
            observation["inspector_pixel_changes"] = delta
            return scene_visible(image, observation) and delta < 200

        toggle()
        self.key("g")
        self.key("g")
        self.capture("editor-performance", loaded)
        toggle()
        self.capture("editor-inspector", closed)

    def focus_preview(self, scene):
        focus_fixture(scene)
        with self.window("focus", self.install / "Meridian", scene):
            self.capture("focus-workspace", editor_ready)
            self.key("ctrl+e")
            self.capture("focus-preview", preview_strips)
            self.key("Escape")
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
        # Still exercise portable playback after an editor failure. Either failure blocks release.
        try:
            self.editor(scene)
            self.focus_preview(source / "Focus.meridian")
        except BudgetExpired:
            raise
        except Exception as error:
            self.report["editor_error"] = str(error)
            traceback.print_exc()
        print("Packaging both modes and removing access to original paths", flush=True)
        simulation = self.package(scene, "simulation")
        sequence = self.package(scene, "sequence")
        source.rename(self.scratch / "Former source")
        require(all(digest(self.install / key) == value
                    for key, value in self.report["programs"].items()), "Installed executable changed")
        self.install.rename(self.scratch / "Former install")
        self.playback(simulation, sequence, baseline, keyed)
        if "editor_error" in self.report:
            raise RuntimeError("Editor acceptance failed: " + self.report["editor_error"])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    require(sys.platform == "linux" and sys.version_info >= (3, 12), "Use Ubuntu 24.04 Python 3.12+")
    archive = args.archive.resolve(strict=True)
    require(archive.name.endswith(".tar.gz"), "Supply the original installed .tar.gz")
    for command in ("xdotool", "xwininfo", "ffmpeg"):
        require(shutil.which(command), f"Missing {command}")
    private_display()
    start = time.monotonic()
    signal.signal(signal.SIGALRM, deadline)
    signal.alarm(100)
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    require(not any(out.iterdir()), "Use a fresh or empty evidence directory")
    report = {"archive": archive.name, "ok": False,
              "capture": "Private Xvfb root via Pillow/XCB or ffmpeg/x11grab, visible client crop"}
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
