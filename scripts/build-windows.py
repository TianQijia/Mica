"""Build Mica with the same offline codecs on Win32 and x64. See docs/WINDOWS.md."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"
CACHE = BUILD / "downloads"
TOOLS = BUILD / "tools"
SRC = BUILD / "deps"
LLVM = "llvm-mingw-20261215-ucrt-x86_64"
NASM = "nasm-3.01"

# Keep the JPEG XL and zlib-ng source hashes in sync with the macOS scripts.
SOURCES = {
    "zlib": ("madler/zlib", "v1.3.2", "b99a0b86c0ba9360ec7e78c4f1e43b1cbdf1e6936c8fa0f6835c0cd694a495a1"),
    "png": ("pnggroup/libpng", "v1.6.53", "b20cee717e11416d2f96ccc7d184f63730ca8cb2f03bfd0c4ed77fbc909c0bff"),
    "jpeg": ("libjpeg-turbo/libjpeg-turbo", "3.1.4.1", "a7da42b640377c2a9a9665e2c4b0ea60cd5599afb48c2521e6df0c9dc9d15a25"),
    "webp": ("webmproject/libwebp", "v1.6.0", "93a852c2b3efafee3723efd4636de855b46f9fe1efddd607e1f42f60fc8f2136"),
    "zstd": ("facebook/zstd", "v1.5.7", "37d7284556b20954e56e1ca85b80226768902e2edabd3b649e9e72c0c9012ee3"),
    "zng": ("zlib-ng/zlib-ng", "2.2.4", "a73343c3093e5cdc50d9377997c3815b878fd110bf6511c2c7759f2afb90f5a3"),
    "libjxl": ("libjxl/libjxl", "v0.13.0", "24d18c9af2d1f5a17730b3f8d3f70a5c16e5ac303f5d9d5fe9dc00cf7ca82af2"),
    "highway": ("google/highway", "1.2.0", "7e0be78b8318e8bdbf6fa545d2ecb4c90f947df03f7aadc42c1967f019e63343"),
    "brotli": ("google/brotli", "v1.2.1", "98d35d11a78dc453aebb7d10c3748f3f73ff78c8267c0dc697b8631f67bf7e8f"),
    "skcms": ("google/skcms", "96d9171c94b937a1b5f0293de7309ac16311b722", "9bb4b5bba0b7c04f6c2bce9ff713d61e23c9a20c4945161ae16290498ad74627"),
}


def run(*args):
    subprocess.run(args, check=True, cwd=ROOT)


def download(filename, url, sha256):
    archive = CACHE / filename
    temp = archive.with_suffix(".part")
    check = archive if archive.exists() else temp
    if check == temp:
        print(f"Downloading {filename}", flush=True)
        run("curl.exe", "-fsSL", "--retry", "3", "--proto", "=https", "-o", temp, url)
    with check.open("rb") as stream:
        if hashlib.file_digest(stream, "sha256").hexdigest() != sha256:
            raise SystemExit(f"Wrong SHA-256 for {check}. Remove it and retry.")
    if check == temp:
        temp.replace(archive)
    return archive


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
            with zipfile.ZipFile(download(filename, url, sha)) as z:
                z.extractall(TOOLS)
    os.environ["PATH"] = os.pathsep.join([str(TOOLS / LLVM / "bin"), str(TOOLS / NASM),
                                          str(Path(sys.executable).parent), os.environ["PATH"]])
    if not shutil.which("cmake") or not shutil.which("ninja"):
        raise SystemExit("Install CMake and Ninja in this Python environment. See docs/WINDOWS.md.")
    for name, (repo, tag, sha) in SOURCES.items():
        dest = SRC / name
        if name in ("highway", "brotli", "skcms"):
            dest = SRC / "libjxl/third_party" / name
        marker = dest / ".mica-source"
        if marker.exists() and marker.read_text().strip() == sha:
            continue
        ref = tag if len(tag) == 40 else "refs/tags/" + tag
        archive = download(f"{name}-{sha[:12]}.tar.gz", f"https://codeload.github.com/{repo}/tar.gz/{ref}", sha)
        dest.mkdir(parents=True, exist_ok=True)
        with tarfile.open(archive) as source:
            for member in source:
                # Test-only Unix symlinks in libjxl and zstd need elevated
                # privileges to recreate on some Windows installations.
                if member.isfile():
                    member.name = member.name.split("/", 1)[1]
                    source.extract(member, dest, filter="data")
        marker.write_text(sha)


def disabled(prefix, names):
    return [f"-D{prefix}{name}=OFF" for name in names.split()]


def build(arch, jobs, test, benchmark=False, cuda=False):
    target = "x86_64" if arch == "x64" else "i686"
    out = BUILD / ("cuda-x64" if cuda else f"windows-{arch}")
    deps = out / "deps"
    flags = ["-G", "Ninja", "-DCMAKE_SYSTEM_NAME=Windows", "-DCMAKE_SYSTEM_PROCESSOR=" + target,
             f"-DCMAKE_C_COMPILER={target}-w64-mingw32-clang",
             f"-DCMAKE_CXX_COMPILER={target}-w64-mingw32-clang++",
             f"-DCMAKE_RC_COMPILER={target}-w64-mingw32-windres",
             "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_POLICY_VERSION_MINIMUM=3.5"]

    # Upstreams such as libjpeg-turbo require their own top-level project.
    # Keep the generated headers and static libraries separate per target.
    def dependency(name, targets, *options):
        src = SRC / name
        if name == "zstd":
            src /= "build/cmake"
        d = deps / name
        run("cmake", "-S", src, "-B", d, *flags, "-DBUILD_SHARED_LIBS=OFF",
            "-DBUILD_TESTING=OFF", "--no-warn-unused-cli", *options)
        run("cmake", "--build", d, "--parallel", jobs, "--target", *targets.split())

    dependency("zlib", "zlibstatic", "-DZLIB_BUILD_SHARED=OFF", "-DZLIB_BUILD_TESTING=OFF")
    dependency("png", "png_static", "-DPNG_SHARED=OFF", "-DPNG_TESTS=OFF", "-DPNG_TOOLS=OFF",
               f"-DZLIB_LIBRARY={deps / 'zlib/libzs.a'}", f"-DZLIB_INCLUDE_DIR={SRC / 'zlib'}")
    dependency("jpeg", "turbojpeg-static", "-DENABLE_SHARED=OFF", "-DWITH_TESTS=OFF",
               "-DWITH_TOOLS=OFF", "-DREQUIRE_SIMD=ON")
    dependency("webp", "webp sharpyuv", *disabled("WEBP_BUILD_",
               "ANIM_UTILS CWEBP DWEBP GIF2WEBP IMG2WEBP VWEBP WEBPINFO LIBWEBPMUX WEBPMUX EXTRAS"))
    dependency("zstd", "libzstd_static", "-DZSTD_BUILD_PROGRAMS=OFF", "-DZSTD_BUILD_SHARED=OFF")
    dependency("zng", "zlib", "-DZLIB_COMPAT=OFF", "-DZLIB_ENABLE_TESTS=OFF", "-DZLIBNG_ENABLE_TESTS=OFF",
               "-DWITH_GTEST=OFF", "-DWITH_NATIVE_INSTRUCTIONS=OFF")
    dependency("libjxl", "jxl jxl_threads", "-DJPEGXL_VERSION=0.13.0", "-DJPEGXL_ENABLE_SKCMS=ON",
               *disabled("JPEGXL_ENABLE_", "TOOLS BENCHMARK EXAMPLES DOXYGEN MANPAGES JNI SJPEG OPENEXR TCMALLOC"))

    run("cmake", "-S", ROOT, "-B", out, *flags, "--no-warn-unused-cli",
        "-DMICA_BUILD_TOOLS=ON", "-DMICA_BUILD_GUI=" + ("OFF" if cuda else "ON"),
        "-DMICA_BUILD_CUDA=" + ("ON" if cuda else "OFF"), f"-DPython3_EXECUTABLE={sys.executable}",
        *(["-DMICA_BUILD_BENCHMARK=ON"] if benchmark else []),
        "-DBUILD_TESTING=" + ("ON" if test else "OFF"))
    run("cmake", "--build", out, "--parallel", jobs)
    if test:
        run("ctest", "--test-dir", out, "--output-on-failure")


def cross_check(writer, reader):
    src = BUILD / ("windows-" + writer) / "bin"
    dst = BUILD / ("windows-" + reader) / "bin"
    devices = ["--gpu", "nvidia", "--gpu", "amd", "--gpu", "intel"]
    run(sys.executable, "-X", "utf8", ROOT / "src/windows/tests/test_roundtrip.py",
        src, "--reader", dst, *devices)
    run(sys.executable, "-X", "utf8", ROOT / "src/archive/tests/test_windows_archive.py",
        src / "shpack.exe", "--reader", dst / "shpack.exe", *devices)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--arch", choices=("x86", "x64", "both"), default="x64")
    parser.add_argument("-j", "--jobs", type=int, default=min(os.cpu_count() or 4, 8))
    parser.add_argument("--test", action="store_true")
    parser.add_argument("--benchmark", action="store_true", help="also build the in-memory QOI worker")
    parser.add_argument("--cuda", action="store_true", help="build NVIDIA x64 CLIs in build/cuda-x64")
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
    setup()
    arches = ("x64", "x86") if args.arch == "both" else [args.arch]
    for arch in arches:
        build(arch, str(args.jobs), args.test, args.benchmark, args.cuda)
    if args.test and args.arch == "both":
        cross_check("x64", "x86")
        cross_check("x86", "x64")
    if args.package and args.cuda:
        from package_cuda import package
        package(ROOT, TOOLS / LLVM, SOURCES, test=args.test)
    elif args.package:
        from package_windows import package
        package(ROOT, TOOLS / LLVM, SOURCES, arches)
