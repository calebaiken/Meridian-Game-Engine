"""Build or verify the small, source-bound DXBC cache used by native Linux."""
import argparse
from hashlib import sha256
from pathlib import Path
import subprocess
import tempfile
from zipfile import ZipFile, ZipInfo, ZIP_DEFLATED

ROOT = Path(__file__).resolve().parents[1]
SHADERS = ROOT / "engine/shaders"
CACHE = SHADERS / "portable.dxbc"
PROGRAMS = {"scene.hlsl": "shaders.hpp", "studio.hlsl": "studio_shaders.hpp"}


def fingerprint():
    sources = [ROOT / "tools/shader_build.cpp"]
    sources += sorted(p for p in SHADERS.rglob("*") if p.suffix in (".hlsl", ".hlsli"))
    digest = sha256()
    for path in sources:
        digest.update(path.relative_to(ROOT).as_posix().encode() + b"\0")
        digest.update(sha256(path.read_bytes().replace(b"\r\n", b"\n")).digest())
    return (digest.hexdigest() + "\n").encode()


def generate(compiler, compare):
    compiler = compiler.resolve(strict=True)
    before = fingerprint()
    with tempfile.TemporaryDirectory() as work:
        root = Path(work)
        entries = {"sources.sha256": before}
        for source, name in PROGRAMS.items():
            result = root / name
            subprocess.run([str(compiler), str(SHADERS / source), str(result), "release"],
                           cwd=SHADERS, check=True)
            entries[name] = result.read_bytes()
        if before != fingerprint():
            raise RuntimeError("Shader inputs changed during compilation")
        if compare:
            with ZipFile(CACHE) as z:
                for name, data in entries.items():
                    if z.read(name) != data:
                        raise RuntimeError(f"Bytecode differs from the checked-in cache for {name}")
            print("Recompiled scene and editor headers match the portable cache.")
            return
        staging = CACHE.with_suffix(".part")
        try:
            with ZipFile(staging, "x") as z:
                for name, data in entries.items():
                    z.writestr(ZipInfo(name), data, compress_type=ZIP_DEFLATED, compresslevel=9)
        except FileExistsError:
            raise RuntimeError(f"Existing shader staging file at {staging}") from None
        staging.replace(CACHE)
        print(f"Updated {CACHE.name} ({CACHE.stat().st_size} bytes)")


def extract(output):
    with ZipFile(CACHE) as z:
        if z.read("sources.sha256") != fingerprint():
            raise RuntimeError("Portable shaders are stale. Regenerate with tools/shader_cache.py update.")
        output.mkdir(parents=True, exist_ok=True)
        for name in PROGRAMS.values():
            header = z.read(name)
            if not header.startswith(b"#pragma once\nnamespace meridian::shaders {"):
                raise ValueError(f"Invalid shader header {name}")
            (output / name).write_bytes(header)
        print("Verified portable shader sources and extracted both DXBC headers.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("update", "compare", "extract"))
    parser.add_argument("path", type=Path, help="Windows shader compiler executable or extract directory")
    args = parser.parse_args()
    if args.action == "extract":
        extract(args.path)
    else:
        generate(args.path, args.action == "compare")
