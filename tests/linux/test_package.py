"""Exercise an extracted Linux release archive and its adjacent SHA-256 file."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tarfile
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[2]
CROSS = ROOT / "tests/cross_platform"
VERSION = (ROOT / "VERSION").read_text(encoding="utf-8").strip()
PROGRAMS = {"mica": f"Mica {VERSION}", "shc": f"Mica Studio {VERSION} (SHC)",
            "shpack": f"Mica Archive {VERSION}"}
FILES = {*PROGRAMS, "VERSION", "LICENSE.txt", "THIRD-PARTY.md", "THIRD-PARTY.txt",
         "RUNTIME-LIBRARIES.txt", "LINUX.md", "MICA-CLI.md", "CROSS_PLATFORM_VALIDATION.md",
         "GSC1-SOURCE.md", "GSC1-METADATA.md", "GSA1.md", "PROVENANCE.md"}


def unpack(archive, cuda, work):
    name = f"Mica-{VERSION}-Linux-x64-{'CUDA' if cuda else 'CPU'}-CLI"
    if archive.name != name + ".tar.gz":
        raise ValueError(f"Expected {name}.tar.gz")
    with archive.open("rb") as stream:
        digest = hashlib.file_digest(stream, "sha256").hexdigest()
    if archive.with_name(archive.name + ".sha256").read_bytes() != f"{digest}  {archive.name}\n".encode():
        raise ValueError("Wrong SHA-256 or archive name in sidecar")
    # Check raw member names and duplicates before extraction can obscure them.
    remaining = {name, *(f"{name}/{file}" for file in FILES)}
    with tarfile.open(archive, "r:gz", ignore_zeros=True) as tar:
        for entry in tar:
            if entry.name not in remaining:
                raise ValueError(f"Unexpected or duplicate archive member {entry.name!r}")
            remaining.remove(entry.name)
            if entry.type != (tarfile.DIRTYPE if entry.name == name else tarfile.REGTYPE):
                raise ValueError(f"Unexpected archive member type at {entry.name!r}")
        if remaining:
            raise ValueError(f"Missing package members {sorted(remaining)}")
        tar.extractall(work, filter="data")
    folder = work / name
    if (folder / "VERSION").read_bytes() != (ROOT / "VERSION").read_bytes():
        raise ValueError("Package VERSION does not match the source tree")
    for file in folder.iterdir():
        if file.name in PROGRAMS:
            if not os.access(file, os.X_OK):
                raise ValueError(f"Missing execute permission on {file}")
        elif os.access(file, os.X_OK):
            raise ValueError(f"Unexpected package payload {file}")
    print("PASS", archive.name, digest, flush=True)
    return folder


def exercise(folder, cuda, backend):
    env = {**os.environ, "MICA_GPU": backend}
    if backend == "cpu":
        env["CUDA_VISIBLE_DEVICES"] = "-1"
    for command, version in PROGRAMS.items():
        binary = folder / command
        reported = subprocess.check_output([binary, "--version"], env=env, text=True, timeout=30).strip()
        if reported != version:
            raise ValueError(f"{command} returned {reported!r}, expected {version!r}")
        result = subprocess.check_output([binary, "devices", "--backend", backend], env=env, timeout=60)
        report = json.loads(result)
        devices = {d["backend"]: d for d in report["devices"]}
        if (report["requested"] != backend or report["selected"] != backend
                or not devices[backend]["available"] or not devices["cpu"]["compiled"]
                or devices["cuda"]["compiled"] != cuda or devices["metal"]["compiled"]
                or devices["cuda"]["available"] != (backend == "cuda")):
            raise ValueError(f"Incorrect {command} device inventory {report}")
        print("PASS", command, reported, devices[backend]["name"], flush=True)

    if backend == "cuda":
        for command in ("shc", "shpack"):
            subprocess.run([folder / command, "--cuda-check"], env=env, timeout=180, check=True)
    else:
        probe = subprocess.run([folder / "mica", "devices", "--backend", "cuda"],
                               env=env, capture_output=True, timeout=60)
        if probe.returncode != 1 or json.loads(probe.stdout)["selected"] is not None:
            raise ValueError("Explicit CUDA selection succeeded without a visible device")

    # Includes SHC/SHPACK1 reads, GSC1 originals and pixels, GSA1 selection,
    # corrupt inputs, rollback, and progress. Use the actual packaged programs.
    subprocess.run([sys.executable, "-B", "-X", "utf8", CROSS / "mica_cli.py",
                    *(folder / p for p in PROGRAMS), "--backend", backend],
                   env=env, timeout=300, check=True)
    presets(folder / "mica", env, backend)


def presets(mica, env, backend):
    sys.path.insert(0, str(CROSS))
    from viewer_fixtures import create

    def tree(root):
        return {p.relative_to(root): p.read_bytes() if p.is_file() else None
                for p in root.rglob("*")}

    with TemporaryDirectory(prefix="mica-presets-") as tmp:
        work = Path(tmp)
        source = create(work)
        for label, options in (("standard", []), ("fast", ["--fast"])):
            for ext, original in (("gsc", source / "images/a.png"), ("gsa", source)):
                packed = work / f"{label}.{ext}"
                restored = work / (f"{label}.png" if ext == "gsc" else label)
                for op, paths in (("pack", [*options, packed, original]), ("verify", [packed]),
                                  ("unpack", [packed, restored])):
                    subprocess.run([mica, op, "--backend", backend, "--jobs", "4", *paths],
                                   check=True, timeout=120, env=env)
                if ext == "gsc":
                    if restored.read_bytes() != original.read_bytes():
                        raise ValueError("GSC original changed")
                elif tree(restored) != tree(original):
                    raise ValueError("GSA contents changed")
                print("PASS", backend, label, ext, "byte-exact", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("--cuda", action="store_true", help="expect the CUDA edition")
    parser.add_argument("--gpu", action="store_true", help="also require real NVIDIA execution")
    args = parser.parse_args()
    if args.gpu and not args.cuda:
        parser.error("--gpu requires --cuda")
    with TemporaryDirectory(prefix="mica-package-") as tmp:
        folder = unpack(args.archive.resolve(), args.cuda, Path(tmp))
        exercise(folder, args.cuda, "cpu")
        if args.gpu:
            exercise(folder, args.cuda, "cuda")


if __name__ == "__main__":
    main()
