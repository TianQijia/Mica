"""Exercise the release ZIP on Windows, including its native GUIs and C SDK.

Use --backend cpu even for the CUDA ZIP on hosted runners. On an NVIDIA
machine, --backend cuda additionally requires real device execution.
"""
import argparse
from contextlib import chdir
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
from unittest.mock import patch
from zipfile import ZipFile

from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
CROSS = ROOT / "tests/cross_platform"
sys.path[:0] = [str(ROOT / "scripts"), str(CROSS), str(ROOT / "tests/windows/viewer")]
from package_windows import APPS, CLI, SDK, VIEWER, release_version, runtime_env, verify
from package_cuda import check_modules
from test_adaptive_png import ramp
from test_backends import exact_tree
from viewer_fixtures import create


def sha(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def extract(archive, work, llvm, backend):
    version = release_version(ROOT)
    match = re.fullmatch(rf"Mica-{re.escape(version)}-Windows-(x86|x64)(-CUDA)?\.zip", archive.name)
    if not match or (match[2] and match[1] != "x64"):
        raise ValueError(f"Unexpected Windows release name {archive.name}")
    arch, cuda = match[1], bool(match[2])
    if backend == "cuda" and not cuda:
        raise ValueError("--backend cuda requires the Windows x64 CUDA ZIP")
    digest = sha(archive)
    manifest = (archive.parent / "SHA256SUMS.txt").read_text("ascii").splitlines()
    if [s for s in manifest if s.endswith("  " + archive.name)] != [f"{digest}  {archive.name}"]:
        raise ValueError("Wrong ZIP checksum or missing entry")
    required = {*APPS, *("decoder/" + f for f in SDK), "VERSION", "README.md", "MICA-CLI.md",
                "LICENSE.txt", "PROVENANCE.md", "THIRD-PARTY.txt", "docs/MICA-CLI.md",
                "docs/GSA1.md", "docs/MPR1.md", "docs/GSC1-METADATA.md", "docs/GSC1-SOURCE.md"}
    with ZipFile(archive) as z:
        expected = {archive.stem + "/" + path for path in required}
        if (len(z.infolist()) != len(expected) or set(z.namelist()) != expected
                or any(not item.file_size for item in z.infolist())):
            raise ValueError("Unexpected, duplicate, empty or missing Windows ZIP members")
        z.extractall(work)
    folder = work / archive.stem
    build = ROOT / "build" / ("cuda-x64" if cuda else f"windows-{arch}")
    verify(folder, arch, build, llvm, version, cuda)
    if cuda:
        check_modules(folder, build, backend == "cuda")
    print("PASS", archive.name, digest, "architecture, static runtime, icons and versions", flush=True)
    return folder, arch


def check_sdk(folder, llvm, arch, work, png):
    sdk = folder / "decoder"
    target = "i686" if arch == "x86" else "x86_64"
    compiler = llvm / "bin" / (target + "-w64-mingw32-clang.exe")
    client = sdk / "example.exe"
    subprocess.run([compiler, "-municode", "example.c", "shc.lib", "-o", client],
                   cwd=sdk, check=True, timeout=60)
    legacy = work / "旧图.shc"
    package = work / "旧档.shpack"
    env = runtime_env()
    subprocess.run([folder / "shc.exe", "pack", "speed", png, legacy], cwd=folder,
                   check=True, env=env, timeout=60)
    subprocess.run([folder / "shpack.exe", "pack", "--cpu", "--fast", package, png.parent],
                   cwd=folder, check=True, env=env, timeout=60)
    pixels = subprocess.check_output([client, legacy, "--rgba"], cwd=sdk, env=env, timeout=60)
    with Image.open(png) as image:
        assert pixels == image.convert("RGBA").tobytes(), "SDK decoded unexpected RGBA pixels"
    print("PASS", arch, "compiled the extracted SDK and decoded SHC with the shipped DLL", flush=True)
    return legacy, package


def gui_and_presets(folder, work, args):
    from test_window import (PRIMARY, VERIFY, Viewer, Run, isolated_desktop, win, w)
    fast_command, standard_command = 137, 138  # App::Fast and App::Standard

    args.bin = folder / VIEWER
    run = Run(args)
    source = create(work)
    for repeat in (4, 7):
        (source / f"ramp{repeat}.png").write_bytes(ramp(repeat))
    old_image, old_archive = check_sdk(folder, args.llvm, args.arch, work, source / "images/a.png")
    jobs = min(6, max(1, (os.cpu_count() or 1) // 2))  # Same as App::queue
    packages = {}
    env = runtime_env(args.backend)
    with patch.dict(os.environ, env, clear=True), chdir(folder):
        os.environ.pop("MICA_NVRTC_DIR", None)
        run.log("start", viewer=sha(args.bin), cli=sha(run.mica), devices=run.native.selected_devices())
        for label, flags in (("standard", []), ("fast", ["--fast"])):
            path = work / f"cli-{label}.gsa"
            dest = work / f"cli-{label}"
            opts = ("--jobs", str(jobs), "--backend", args.backend)
            run.cli("pack", *opts, *flags, path, source)
            run.cli("verify", *opts, path)
            run.cli("unpack", *opts, path, dest)
            assert exact_tree(dest) == exact_tree(source)
            packages[label] = path
            print("PASS", args.backend, label, path.stat().st_size, sha(path), "CLI original bytes", flush=True)
        assert sha(packages["standard"]) != sha(packages["fast"]), "Both presets returned the same archive"
        dpi = win.api(win.user, "SetThreadDpiAwarenessContext", w.HANDLE, w.HANDLE)
        win.require(dpi(-4))
        try:
            with isolated_desktop():
                for exe, item, control in (("Mica Studio.exe", old_image, 104),
                                           ("Mica Archive.exe", old_archive, 213)):
                    with win.App(folder / exe, item) as ui:
                        ui.until(lambda: ui.ready(control), exe + " legacy input")
                    print("PASS", exe, "opened", item.suffix, flush=True)
                for label, archive in packages.items():
                    packed = work / f"viewer-{label}.gsa"
                    dest = work / f"viewer-{label}"
                    with Viewer(run, "--archive", "--output", packed, "--", source) as ui:
                        ui.command(fast_command)
                        if label == "standard":
                            ui.command(standard_command)
                        ui.shot(label + "-selected")
                        ui.command(PRIMARY)
                        ui.timed_result("完成")
                        ui.shot(label + "-saved")
                    assert packed.read_bytes() == archive.read_bytes(), "Viewer and CLI archive mismatch"
                    with Viewer(run, "--output", dest, "--", archive) as ui:
                        ui.command(VERIFY)
                        ui.timed_result("校验通过")
                        ui.command(PRIMARY)
                        ui.timed_result("完成")
                        ui.shot(label + "-restored")
                    assert exact_tree(dest) == exact_tree(source)
                    print("PASS", args.backend, label, "Viewer / CLI byte equality and extraction", flush=True)
        except SystemExit as exc:
            if exc.code != 77 or args.require_gui:
                raise RuntimeError("Cannot run the isolated GUI test") from exc
            run.log("skip", reason="isolated desktop unavailable")
            return
        run.log("pass")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("--backend", choices=("cpu", "cuda"), default="cpu")
    parser.add_argument("--llvm", type=Path, help="pinned LLVM-MinGW toolchain directory")
    parser.add_argument("--output", type=Path, help="new directory for viewer screenshots and events")
    parser.add_argument("--require-gui", action="store_true", help="fail if the isolated desktop is unavailable")
    args = parser.parse_args()
    if os.name != "nt" or not __debug__:
        parser.error("Run on Windows with Python assertions enabled")
    if args.llvm is None:
        found = list((ROOT / "build/tools").glob("llvm-mingw-*-ucrt-x86_64"))
        if len(found) != 1:
            parser.error("Provide --llvm for the toolchain used to build the package")
        args.llvm = found[0]
    args.llvm = args.llvm.resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="Mica ZIP ") as temp:
        work = Path(temp)
        folder, args.arch = extract(args.archive.resolve(strict=True), work, args.llvm, args.backend)
        args.output = args.output.resolve() if args.output else work / "screens"
        args.output.mkdir(parents=True, exist_ok=False)
        # Run compatibility, corruption, batch and rollback tests against the
        # packaged programs before the optional isolated desktop is opened.
        subprocess.run([sys.executable, "-B", "-X", "utf8", CROSS / "mica_cli.py",
                        *(folder / name for name in CLI), "--backend", args.backend],
                       env=runtime_env(args.backend), cwd=folder, timeout=300, check=True)
        gui_and_presets(folder, work, args)


if __name__ == "__main__":
    main()
