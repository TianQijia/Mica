#!/usr/bin/env python3
"""Package validated Linux ELF command lines without CUDA toolkit runtime files."""
import argparse
import gzip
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
DOCS = ("LINUX.md", "MICA-CLI.md", "CROSS_PLATFORM_VALIDATION.md", "GSC1-SOURCE.md",
        "GSC1-METADATA.md", "GSA1.md", "PROVENANCE.md")
LICENSES = {
    "zlib": ("LICENSE",), "png": ("LICENSE",), "jpeg": ("LICENSE.md", "README.ijg"),
    "webp": ("COPYING", "PATENTS"), "zstd": ("LICENSE", "COPYING"),
    "zng": ("LICENSE.md",), "libjxl": ("LICENSE", "PATENTS"),
    "libjxl/third_party/highway": ("LICENSE", "LICENSE-BSD3"),
    "libjxl/third_party/brotli": ("LICENSE",), "libjxl/third_party/skcms": ("LICENSE",),
}


def run(*command, **kwargs):
    return subprocess.check_output(command, timeout=120, **kwargs).decode("utf-8", "replace")


def cuda_modules(build, directory):
    cache = build / "CMakeCache.txt"
    cubins = sorted(directory.glob("sm_*.cubin"))
    if cache.is_file():
        configured = re.search(r"^MICA_CUDA_ARCHS:\w+=(.*)$", cache.read_text(), re.M)
        if configured:
            expected = {f"sm_{sm}.cubin" for sm in configured[1].split(";")}
            if {p.name for p in cubins} != expected:
                raise ValueError(f"CUDA modules differ from MICA_CUDA_ARCHS in {cache}")
    ptx = directory / "mica.ptx"
    if not cubins or not ptx.is_file() or b".target sm_75" not in ptx.read_bytes():
        raise ValueError("Expected compute_75 PTX and at least one native cubin")
    for path in cubins:
        with path.open("rb") as stream:
            header = stream.read(64)
        # ELF64 little-endian, e_machine == EM_CUDA.
        if (not re.fullmatch(r"sm_[0-9]+\.cubin", path.name)
                or header[:6] != b"\x7fELF\x02\x01" or header[18:20] != b"\xbe\x00"):
            raise ValueError(f"Invalid CUDA module {path}")
    return [ptx, *cubins]


def inspect(path, cuda, modules):
    # Reject wrong-architecture and unintentional direct driver/toolkit links.
    image = path.read_bytes()
    if image[:6] != b"\x7fELF\x02\x01" or int.from_bytes(image[18:20], "little") != 62:
        raise ValueError(f"{path}: expected Linux x86-64 ELF")
    env = {**os.environ, "LC_ALL": "C"}
    dependencies = run("readelf", "-d", path, env=env)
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
    phdr = run("readelf", "-l", path, env=env)
    if "INTERP" not in phdr:
        return "Static ELF (no PT_INTERP)"
    listing = run("ldd", path, env=env)
    if "not found" in listing:
        raise ValueError(listing)
    # Randomized runtime addresses aren't part of the ABI.
    listing = re.sub(r" \(0x[0-9a-f]+\)", "", listing)
    return (listing + "\nDynamic dependencies:\n" + dependencies + "\nSymbol version requirements:\n"
            + run("readelf", "--version-info", path, env=env))


def inspect_cli(path, cuda, env):
    packaged = (path.parent / "VERSION").read_bytes()
    if packaged != (ROOT / "VERSION").read_bytes():
        raise ValueError("Package VERSION does not match the source tree")
    version = packaged.decode("utf-8").strip()
    expected = {"mica": f"Mica {version}", "shc": f"Mica Studio {version} (SHC)",
                "shpack": f"Mica Archive {version}"}
    reported = run(path, "--version", env=env).strip()
    if reported != expected[path.name]:
        raise ValueError(f"{path.name} reports {reported!r}, expected {expected[path.name]!r}")
    run(path, "--help", env=env)
    # Dynamic linkage alone cannot distinguish dlopen-based CUDA from CPU-only.
    # Query the actual native capability inventory with CPU explicitly selected;
    # this works on build machines without an NVIDIA device or driver.
    report = json.loads(run(path, "devices", "--backend", "cpu", env=env))
    devices = {device["backend"]: device for device in report["devices"]}
    if (report["requested"] != "cpu" or report["selected"] != "cpu" or not devices["cpu"]["compiled"]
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


def portable_member(member):
    # Keep the build account, timestamps and local umask out of the archive.
    member.uid = member.gid = member.mtime = 0
    member.uname = member.gname = ""
    member.mode = 0o755 if member.isdir() or Path(member.name).name in BINS else 0o644
    return member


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
    modules = cuda_modules(build, module_dir) if a.cuda else []
    mode = "CUDA" if a.cuda else "CPU"
    version = (ROOT/"VERSION").read_text().strip()
    name = f"Mica-{version}-Linux-x64-{mode}-CLI"
    target = a.output.resolve()
    target.mkdir(parents=True, exist_ok=True)
    archive = target/(name+".tar.gz")
    checksum = target / f"{archive.name}.sha256"
    for output in (archive, checksum):
        if output.exists() or output.is_symlink():
            raise SystemExit(f"Refusing overwrite: {output}")
    env = {**os.environ, "MICA_GPU": "cpu", "CUDA_VISIBLE_DEVICES": "-1"}
    with tempfile.TemporaryDirectory(prefix="mica-linux-package-",dir=target) as d:
        root = Path(d)
        stage = root/name
        stage.mkdir()
        shutil.copy2(ROOT / "VERSION", stage / "VERSION")
        reports = []
        for binary in BINS:
            shutil.copy2(build/"bin"/binary, stage/binary)
            reports.append(f"{binary}:\n" + inspect(stage/binary, a.cuda, modules))
            inspect_cli(stage/binary, a.cuda, env)
        shutil.copy2(ROOT/"LICENSE",stage/"LICENSE.txt")
        shutil.copy2(ROOT/"THIRD-PARTY.md",stage/"THIRD-PARTY.md")
        (stage/"THIRD-PARTY.txt").write_text(notices(a.source_deps or build/"sources"),"utf-8")
        for doc in DOCS:
            shutil.copy2(ROOT/"docs"/doc,stage/doc)
        (stage/"RUNTIME-LIBRARIES.txt").write_text("\n".join(reports), "utf-8")
        draft = root/archive.name
        with gzip.GzipFile(draft, "wb", compresslevel=6, mtime=0) as stream:
            with tarfile.open(fileobj=stream, mode="w") as tar:
                tar.add(stage, arcname=name, filter=portable_member)
        verified = root/"verified"
        with tarfile.open(draft,"r:gz") as tar:
            tar.extractall(verified,filter="data")
        for binary in BINS:
            restored = verified/name/binary
            if restored.read_bytes() != (stage/binary).read_bytes():
                raise ValueError(f"Executable changed on extraction: {binary}")
            inspect(restored, a.cuda, modules)
            inspect_cli(restored, a.cuda, env)
        with draft.open("rb") as stream:
            digest = hashlib.file_digest(stream,"sha256").hexdigest()
        sidecar = root/checksum.name
        sidecar.write_text(f"{digest}  {archive.name}\n", "ascii")
        os.link(draft, archive)
        try:
            os.link(sidecar, checksum)
        except OSError:
            archive.unlink()
            raise
    print("Verified",archive,digest)


if __name__ == "__main__":
    main()
