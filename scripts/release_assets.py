#!/usr/bin/env python3
"""Collect release assets from one Actions run without publishing anything."""
import argparse
import hashlib
from pathlib import Path
import re
import shutil
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def version_at(root):
    version = (root / "VERSION").read_text("ascii").strip()
    if not re.fullmatch(r"(?:0|[1-9]\d*)(?:\.(?:0|[1-9]\d*)){2}(?:-(?:alpha|beta|rc)\.[1-9]\d*)?", version):
        raise ValueError("Invalid VERSION")
    return version


def notes_for(root, version):
    entries = (root / "CHANGELOG.md").read_text("utf-8").split("\n## ")[1:]
    matches = [s.partition("\n")[2].strip() for s in entries if s.partition("\n")[0] == "v" + version]
    if len(matches) != 1 or not re.search("[A-Za-z]", matches[0]) or not re.search("[一-鿿]", matches[0]):
        raise ValueError(f"Expected one bilingual CHANGELOG entry for v{version}")
    return matches[0] + "\n"


def expected(version):
    name = f"Mica-{version}"
    return {
        "mica-macos": {f"{name}-macOS-arm64.zip", f"{name}-macOS-arm64.pkg",
                       f"Mica-CLI-{version}-macOS-arm64.zip"},
        "mica-windows": {f"{name}-Windows-x86.zip", f"{name}-Windows-x64.zip"},
        "mica-windows-cuda": {f"{name}-Windows-x64-CUDA.zip"},
        "mica-linux-cpu": {f"{name}-Linux-x64-CPU-CLI.tar.gz"},
        "mica-linux-cuda": {f"{name}-Linux-x64-CUDA-CLI.tar.gz"},
    }


def verified(folder, names):
    # Only the requested names may be used to construct filesystem paths.
    manifests = {name + ".sha256" for name in names} if all(
        n.endswith(".tar.gz") for n in names) else {"SHA256SUMS.txt"}
    if folder.is_symlink() or not folder.is_dir():
        raise ValueError(f"Missing artifact directory: {folder}")
    if {p.name for p in folder.iterdir()} != names | manifests:
        raise ValueError(f"Incomplete or unexpected files in {folder}")
    if any(p.is_symlink() or not p.is_file() for p in folder.iterdir()):
        raise ValueError(f"Expected regular files only in {folder}")
    result = {}
    for entry in sorted(manifests):
        for line in (folder / entry).read_text("ascii").splitlines():
            match = re.fullmatch(r"([0-9a-f]{64})  ([A-Za-z0-9._-]+)", line)
            if not match or match[2] not in names or match[2] in result:
                raise ValueError(f"Invalid, unexpected or duplicate digest in {folder / entry}")
            result[match[2]] = match[1]
    if result.keys() != names:
        raise ValueError(f"Missing SHA-256 for {names - result.keys()}")
    return result


def assemble(root, artifacts, destination, tag=None):
    version = version_at(root)
    if tag is not None and tag != "v" + version:
        raise ValueError(f"{tag} does not match VERSION")
    if destination.exists():
        raise FileExistsError(destination)
    notes = notes_for(root, version)
    hashes = {}
    with tempfile.TemporaryDirectory(dir=destination.parent) as scratch:
        stage = Path(scratch) / "release"
        stage.mkdir()
        for group, names in expected(version).items():
            folder = artifacts / group
            if group == "mica-macos":
                folder = folder / version
            for name, digest in verified(folder, names).items():
                target = stage / name
                if name in hashes:
                    raise ValueError(f"Repeated download: {name}")
                shutil.copyfile(folder / name, target)
                with target.open("rb") as f:
                    if not target.stat().st_size or hashlib.file_digest(f, "sha256").hexdigest() != digest:
                        raise ValueError(f"Wrong SHA-256 or empty download: {name}")
                hashes[name] = digest
        (stage / "NOTES.md").write_text(notes, "utf-8", newline="\n")
        checksums = "".join(f"{hashes[k]}  {k}\n" for k in sorted(hashes))
        (stage / "SHA256SUMS.txt").write_text(checksums, "ascii", newline="\n")
        stage.rename(destination)
    return hashes


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("artifacts", type=Path)
    parser.add_argument("destination", type=Path)
    parser.add_argument("--tag")
    args = parser.parse_args()
    assets = assemble(ROOT, args.artifacts, args.destination, args.tag)
    print(f"Verified {len(assets)} release assets for Mica {version_at(ROOT)}")
