"""Fetch the native Linux build inputs. CMake itself makes no network requests."""
import argparse
import hashlib
import io
from pathlib import Path, PurePosixPath
import tarfile
import time
import urllib.error
import urllib.request


DXVK = (
    "https://github.com/doitsujin/dxvk/releases/download/v2.6.2/"
    "dxvk-native-2.6.2-steamrt-sniper.tar.gz",
    "6bdb955ff3c272f8a7da06a6ae89a636d03c65564e23eba47689009ee1064a50")
DXVK_LICENSE = (
    "https://raw.githubusercontent.com/doitsujin/dxvk/"
    "9d6f54a1ade20d1d27dd421024717a636f3d8c68/LICENSE",
    "a5cb1a6ded7d2d7e92d550ba28edd21be2d1d4044662b399887351023e30ce64")
MATH = (
    "https://codeload.github.com/microsoft/DirectXMath/tar.gz/0d821781da4ed0f20cad4e30e618afab45a08f0f",
    "3476a4a04610f0e2bef86795db401bc152a4220797f8848e63d1684ac25fd9da")
IMGUI = (
    "https://codeload.github.com/ocornut/imgui/tar.gz/6d910d5487d11ca567b61c7824b0c78c569d62f0",
    "b715a3226320aaebaea79dc6af6405ae37cdcb479817fddaef12a17d8bd15a3a")


def fetch(source):
    url, expected = source
    for attempt in range(3):
        try:
            with urllib.request.urlopen(url, timeout=30) as response:
                data = response.read(16 * 1024 * 1024)
            if hashlib.sha256(data).hexdigest() != expected:
                raise ValueError(f"Unexpected SHA-256 for {url}")
            print(f"Verified {url}", flush=True)
            return data
        except (TimeoutError, urllib.error.URLError):
            if attempt == 2:
                raise
            time.sleep(1 << attempt)


def unpack(source, select):
    with tarfile.open(fileobj=io.BytesIO(fetch(source)), mode="r:gz") as archive:
        for member in archive:
            if not member.isfile():
                continue
            path = PurePosixPath(member.name)
            if path.is_absolute() or ".." in path.parts or "\\" in member.name:
                raise ValueError("Unsafe SDK archive member")
            dest = select(path)
            if dest is not None:
                dest.parent.mkdir(parents=True, exist_ok=True)
                dest.write_bytes(archive.extractfile(member).read())


def prepare(root):
    def dxvk(path):
        if path.parts[:3] == ("usr", "include", "dxvk"):
            return root.joinpath("dxvk", *path.parts[3:])
        # Use the ELF SONAME as a regular file. No unversioned symlinks or 32-bit binaries.
        for module in ("d3d11", "dxgi"):
            soname = f"libdxvk_{module}.so.0"
            if path.as_posix() == f"usr/lib/{soname}.20602":
                return root / "lib" / soname

    def math(path):
        if path.parts[1:-1] == ("Inc",) and path.name.startswith(("DirectXMath", "DirectXPackedVector")):
            return root / "math" / path.name
        if path.parts[1:] == ("LICENSE",):
            return root / "licenses/DirectXMath-LICENSE.txt"

    def imgui(path):
        if path.parts[1:] in (("backends", "imgui_impl_sdl2.cpp"), ("backends", "imgui_impl_sdl2.h")):
            return root / "imgui" / path.name

    unpack(DXVK, dxvk)
    unpack(MATH, math)
    unpack(IMGUI, imgui)
    header_license = (root / "dxvk/COPYING.MinGW-w64.txt").read_bytes()
    (root / "licenses/DXVK-LICENSE.txt").write_bytes(
        fetch(DXVK_LICENSE) + b"\n\nMinGW-w64 headers\n\n" + header_license)
    for name in ("lib/libdxvk_d3d11.so.0", "lib/libdxvk_dxgi.so.0", "dxvk/d3d11.h",
                 "math/DirectXMath.h", "math/DirectXPackedVector.inl", "imgui/imgui_impl_sdl2.h",
                 "imgui/imgui_impl_sdl2.cpp", "licenses/DirectXMath-LICENSE.txt"):
        if not (root / name).is_file():
            raise RuntimeError(f"Missing SDK file {name}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="dedicated SDK output under your build directory")
    prepare(parser.parse_args().directory)
