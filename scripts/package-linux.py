#!/usr/bin/env python3
"""Package validated Linux ELF command lines without CUDA toolkit runtime files."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import tarfile
import tempfile

ROOT = Path(__file__).resolve().parents[1]
BINS = ("mica", "shc", "shpack")
DOCS = ("MICA-CLI.md", "CROSS_PLATFORM_VALIDATION.md", "GSC1-SOURCE.md", "GSC1-METADATA.md", "GSA1.md", "PROVENANCE.md")
LICENSES = {
    "zlib": ("LICENSE",), "png": ("LICENSE",), "jpeg": ("LICENSE.md", "README.ijg"),
    "webp": ("COPYING", "PATENTS"), "zstd": ("LICENSE", "COPYING"),
    "zng": ("LICENSE.md",), "libjxl": ("LICENSE", "PATENTS"),
    "libjxl/third_party/highway": ("LICENSE", "LICENSE-BSD3"),
    "libjxl/third_party/brotli": ("LICENSE",), "libjxl/third_party/skcms": ("LICENSE",),
}


def run(*command, **kwargs):
    return subprocess.check_output(command, stderr=subprocess.STDOUT, **kwargs).decode("utf-8", "replace")


def inspect(path, cuda, modules):
    # Reject wrong-architecture and unintentional direct driver/toolkit links.
    image = path.read_bytes()
    if image[:5] != b"\x7fELF\x02" or int.from_bytes(image[18:20], "little") != 62:
        raise ValueError(f"{path}: expected Linux x86-64 ELF")
    dependencies = run("readelf", "-d", path)
    if re.search(r"NEEDED.*(?:libcuda[.]|libcudart|libnvrtc|libOpenCL|libMetal)", dependencies, re.I):
        raise ValueError(f"{path}: directly links GPU toolkit/driver runtime")
    if cuda:
        if not modules:
            raise ValueError("CUDA packaging requires actual generated PTX/cubin modules")
        for module in modules:
            data = module.read_bytes()
            if not data or data not in image:
                raise ValueError(f"{path}: module not embedded: {module.name}")
    # Allow normal system libraries, and fail on a build-host dependency that
    # isn't present for package verification.
    phdr = run("readelf", "-l", path)
    if "INTERP" not in phdr:
        return "Static ELF (no PT_INTERP)"
    listing = run("ldd", path)
    if "not found" in listing:
        raise ValueError(listing)
    return listing + "\nDynamic dependencies:\n" + dependencies + "\nSymbol version requirements:\n" + run("readelf", "--version-info", path)


def inspect_backend(path, cuda, env):
    # Dynamic linkage alone cannot distinguish dlopen-based CUDA from CPU-only.
    # Query the actual native capability inventory with CPU explicitly selected;
    # this works on build machines without an NVIDIA device or driver.
    report = json.loads(run(path, "devices", "--backend", "cpu", env=env))
    devices = {device["backend"]: device for device in report["devices"]}
    if (report["selected"] != "cpu" or not devices["cpu"]["compiled"]
            or not devices["cpu"]["available"]):
        raise ValueError(f"{path}: native CPU backend unavailable")
    if devices["cuda"]["compiled"] != cuda:
        raise ValueError(f"{path}: CUDA compiled capability does not match package mode; check --cuda")
    if devices["metal"]["compiled"]:
        raise ValueError(f"{path}: unexpected Metal backend in a Linux package")


def notices(source):
    rows = ["This software is based in part on the work of the Independent JPEG Group.\n"]
    for library, names in LICENSES.items():
        folder = source / library
        if not folder.is_dir():
            raise ValueError(f"Missing pinned dependency sources: {folder}")
        files = [folder / name for name in names if (folder / name).is_file()]
        if not files:
            raise ValueError(f"No third-party notices found for {library}")
        rows.append(f"\n### {library}\n")
        for file in files:
            rows.append(file.read_text("utf-8", errors="replace"))
    rows.append("\nAdditional upstream references: THIRD-PARTY.md.\n")
    return "\n".join(rows)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--build", type=Path, required=True)
    p.add_argument("--cuda", action="store_true")
    p.add_argument("--modules", type=Path, help="directory containing mica.ptx and sm_*.cubin")
    p.add_argument("--source-deps", type=Path, help="pinned source tree; defaults to <build>/sources")
    p.add_argument("--output", type=Path, default=ROOT/"dist/linux")
    a = p.parse_args()
    if platform.system() != "Linux" or platform.machine() != "x86_64":
        p.error("Linux x86-64 required")
    build = a.build.resolve()
    module_dir = a.modules or build/"cuda"
    modules = [module_dir/"mica.ptx", *sorted(module_dir.glob("sm_*.cubin"))] if a.cuda else []
    if a.cuda and (len(modules)<2 or not all(x.is_file() for x in modules)):
        p.error("expected embedded PTX and at least one cubin")
    mode = "CUDA" if a.cuda else "CPU"
    version = (ROOT/"VERSION").read_text().strip()
    name = f"Mica-{version}-Linux-x64-{mode}-CLI"
    target = a.output.resolve()
    target.mkdir(parents=True, exist_ok=True)
    archive = target/(name+".tar.gz")
    if archive.exists():
        raise SystemExit(f"Refusing overwrite: {archive}")
    env = {**os.environ, "MICA_GPU":"cpu"}
    with tempfile.TemporaryDirectory(prefix="mica-linux-package-",dir=target) as d:
        root = Path(d)
        stage = root/name
        stage.mkdir()
        for binary in BINS:
            shutil.copy2(build/"bin"/binary,stage/binary)
            inspect(stage/binary,a.cuda,modules)
            run(stage/binary,"--help" if binary=="mica" else "--version",env=env)
            inspect_backend(stage/binary,a.cuda,env)
        shutil.copy2(ROOT/"LICENSE",stage/"LICENSE.txt")
        shutil.copy2(ROOT/"THIRD-PARTY.md",stage/"THIRD-PARTY.md")
        (stage/"THIRD-PARTY.txt").write_text(notices(a.source_deps or build/"sources"),"utf-8")
        for doc in DOCS:
            shutil.copy2(ROOT/"docs"/doc,stage/doc)
        (stage/"RUNTIME-LIBRARIES.txt").write_text("\n".join(
            f"{binary}:\n"+inspect(stage/binary,a.cuda,modules) for binary in BINS),"utf-8")
        draft = root/archive.name
        with tarfile.open(draft,"w:gz",compresslevel=6) as tar:
            tar.add(stage,arcname=name)
        verified = root/"verified"
        with tarfile.open(draft,"r:gz") as tar:
            tar.extractall(verified,filter="data")
        for binary in BINS:
            restored = verified/name/binary
            assert restored.read_bytes() == (stage/binary).read_bytes()
            inspect(restored,a.cuda,modules)
            run(restored,"--help" if binary=="mica" else "--version",env=env)
            inspect_backend(restored,a.cuda,env)
        with draft.open("rb") as stream:
            digest = hashlib.file_digest(stream,"sha256").hexdigest()
        os.link(draft,archive)  # atomic no-overwrite publication
        (archive.with_suffix(archive.suffix+".sha256")).write_text(
            f"{digest}  {archive.name}\n","ascii")
    print("Verified",archive,digest)


if __name__ == "__main__":
    main()
