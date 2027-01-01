"""Build Mica with the same offline codecs on Win32 and x64. See docs/WINDOWS.md."""
import argparse
import os
from pathlib import Path
import shutil
import sys
import zipfile

from build_deps import ROOT, SOURCES, build_dependencies, download, prepare_sources, run

BUILD = ROOT / "build"
CACHE = BUILD / "downloads"
TOOLS = BUILD / "tools"
SRC = BUILD / "deps"
LLVM = "llvm-mingw-20261215-ucrt-x86_64"
NASM = "nasm-3.01"
PACKAGE_FLAGS = ()


def setup():
    for path in (CACHE, TOOLS, SRC):
        path.mkdir(parents=True, exist_ok=True)
    for filename, url, sha, binary in [
        (LLVM + ".zip", f"https://github.com/mstorsjo/llvm-mingw/releases/download/20261215/{LLVM}.zip",
         "3a8a99a53ba23f48e8f9c41214e3170a97aeb1b0b7d9dd2eb4e2c514669a2797", LLVM + "/bin/clang.exe"),
        (NASM + ".zip", f"https://www.nasm.us/pub/nasm/releasebuilds/3.01/win64/{NASM}-win64.zip",
         "e0ba5157007abc7b1a65118a96657a961ddf55f7e3f632ee035366dfce039ca4", NASM + "/nasm.exe"),
    ]:
        if not (TOOLS / binary).is_file():
            with zipfile.ZipFile(download(CACHE, filename, url, sha)) as z:
                z.extractall(TOOLS)
    os.environ["PATH"] = os.pathsep.join([str(TOOLS / LLVM / "bin"), str(TOOLS / NASM),
                                          str(Path(sys.executable).parent), os.environ["PATH"]])
    if not shutil.which("cmake") or not shutil.which("ninja"):
        raise SystemExit("Install CMake and Ninja in this Python environment. See docs/WINDOWS.md.")
    prepare_sources(SRC, CACHE)


def build(arch, jobs, test, benchmark=False, cuda=False, viewer=False):
    target = "x86_64" if arch == "x64" else "i686"
    out = BUILD / ("cuda-x64" if cuda else f"windows-{arch}")
    deps = out / "deps"
    flags = ["-G", "Ninja", "-DCMAKE_SYSTEM_NAME=Windows", "-DCMAKE_SYSTEM_PROCESSOR=" + target,
             f"-DCMAKE_C_COMPILER={target}-w64-mingw32-clang",
             f"-DCMAKE_CXX_COMPILER={target}-w64-mingw32-clang++",
             f"-DCMAKE_RC_COMPILER={target}-w64-mingw32-windres",
             "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_POLICY_VERSION_MINIMUM=3.5"]

    build_dependencies(SRC, deps, flags, jobs)
    run("cmake", "-S", ROOT, "-B", out, *flags, "--no-warn-unused-cli",
        "-DMICA_BUILD_TOOLS=ON", "-DMICA_BUILD_GUI=" + ("OFF" if cuda else "ON"),
        "-DMICA_BUILD_VIEWER=" + ("ON" if viewer or not cuda else "OFF"),
        "-DMICA_BUILD_CUDA=" + ("ON" if cuda else "OFF"), f"-DPython3_EXECUTABLE={sys.executable}",
        *(["-DMICA_BUILD_BENCHMARK=ON"] if benchmark else []),
        "-DBUILD_TESTING=" + ("ON" if test else "OFF"), *PACKAGE_FLAGS)
    run("cmake", "--build", out, "--parallel", jobs)
    if test:
        run("ctest", "--test-dir", out, "--output-on-failure")


def cross_check(writer, reader):
    src = BUILD / ("windows-" + writer) / "bin"
    dst = BUILD / ("windows-" + reader) / "bin"
    devices = ["--gpu", "nvidia", "--gpu", "amd", "--gpu", "intel"]
    run(sys.executable, "-X", "utf8", ROOT / "tests/windows/test_roundtrip.py",
        src, "--reader", dst, *devices)
    run(sys.executable, "-X", "utf8", ROOT / "tests/integration/test_windows_archive.py",
        src / "shpack.exe", "--reader", dst / "shpack.exe", *devices)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--arch", choices=("x86", "x64", "both"), default="x64")
    parser.add_argument("-j", "--jobs", type=int, default=min(os.cpu_count() or 4, 8))
    parser.add_argument("--test", action="store_true")
    parser.add_argument("--benchmark", action="store_true", help="also build the in-memory QOI worker")
    parser.add_argument("--cuda", action="store_true", help="build NVIDIA x64 CLIs in build/cuda-x64")
    parser.add_argument("--viewer", action="store_true", help="also build Mica Viewer in a CUDA configuration")
    parser.add_argument("--package", action="store_true")
    args = parser.parse_args()
    if os.name != "nt" or sys.version_info < (3, 12) or args.jobs < 1:
        parser.error("Requires Windows, Python 3.12+ and a positive job count.")
    if args.cuda and (args.arch != "x64" or sys.maxsize <= 2**32):
        parser.error("The experimental CUDA build requires x64 Python and --arch x64.")
    if args.test:
        # Check the saved results without downloading or timing the corpus.
        for report in ("menu_scores.py", "summary.py"):
            run(sys.executable, "-B", ROOT / "scripts/benchmarks" / report, "--check")
    if args.package:
        # Override CLI-only configurations and single-architecture CUDA caches.
        PACKAGE_FLAGS = ("-DMICA_BUILD_GUI=ON", "-DMICA_BUILD_VIEWER=ON")
        if args.cuda:
            from package_cuda import TARGETS
            PACKAGE_FLAGS += ("-DMICA_CUDA_ARCHS=" + ";".join(map(str, TARGETS)),)
    setup()
    arches = ("x64", "x86") if args.arch == "both" else [args.arch]
    for arch in arches:
        build(arch, str(args.jobs), args.test, args.benchmark, args.cuda, args.viewer)
    if args.test and args.arch == "both":
        cross_check("x64", "x86")
        cross_check("x86", "x64")
    if args.package and args.cuda:
        from package_cuda import package
        package(ROOT, TOOLS / LLVM, SOURCES, test=args.test)
    elif args.package:
        from package_windows import package
        package(ROOT, TOOLS / LLVM, SOURCES, arches)
