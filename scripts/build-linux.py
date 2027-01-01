#!/usr/bin/env python3
"""Build native Linux x86-64 command lines.

Ubuntu 24.04 prerequisites: build-essential cmake ninja-build nasm curl
ca-certificates pkg-config libssl-dev python3. Add libicu-dev for CUDA
archives and python3-pil for tests. A Toolkit is not required at build time.
"""
import argparse
import os
from pathlib import Path
import platform
import shutil
import sys

from build_deps import ROOT, build_dependencies, prepare_sources, run


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("-j", "--jobs", type=int, default=min(os.cpu_count() or 4, 8))
    p.add_argument("--cuda", action="store_true", help="embed PTX and native kernels for GSC1 and GSA1")
    p.add_argument("--test", action="store_true", help="run tests that do not require an NVIDIA GPU")
    p.add_argument("--gpu-tests", action="store_true", help="also run physical CUDA tests (implies --cuda --test)")
    p.add_argument("--benchmark", action="store_true", help="build the in-process QOI worker")
    p.add_argument("--cuda-archs", default="75;80;86;89;90;100;120", help="semicolon-separated SM targets")
    p.add_argument("--build-dir", type=Path, help="override the per-backend build directory")
    p.add_argument("--source-dir", type=Path, help="reuse a prepared Mica dependency source tree")
    p.add_argument("--install-prefix", type=Path, help="stage binaries and documentation here after testing")
    a = p.parse_args()
    if sys.platform != "linux" or platform.machine() != "x86_64" or sys.version_info < (3, 12):
        p.error("Use Linux x86-64 with Python 3.12 or newer")
    if a.jobs < 1:
        p.error("--jobs must be positive")
    cuda, testing = a.cuda or a.gpu_tests, a.test or a.gpu_tests
    for tool in ("cmake", "ninja", "nasm", "curl"):
        if not shutil.which(tool):
            p.error(f"Missing build tool: {tool}")
    if testing:
        try:
            import PIL.Image
        except ImportError:
            p.error("Install Pillow for the CLI tests")
    out = (a.build_dir or ROOT / "build" / ("linux-cuda-x64" if cuda else "linux-x64")).resolve()
    sources = (a.source_dir or out / "sources").resolve()
    flags = ["-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_POLICY_VERSION_MINIMUM=3.5"]
    jobs = str(a.jobs)
    prepare_sources(sources, out / "downloads")
    build_dependencies(sources, out / "deps", flags, jobs)

    def switch(value):
        return "ON" if value else "OFF"

    run("cmake", "-S", ROOT, "-B", out, *flags, "--no-warn-unused-cli",
        f"-DMICA_DEP_SOURCE_DIR={sources}", f"-DPython3_EXECUTABLE={sys.executable}",
        "-DMICA_BUILD_TOOLS=ON", "-DMICA_BUILD_GUI=OFF", f"-DMICA_BUILD_CUDA={switch(cuda)}",
        f"-DMICA_CUDA_ARCHS={a.cuda_archs}", f"-DMICA_BUILD_BENCHMARK={switch(a.benchmark)}",
        f"-DBUILD_TESTING={switch(testing)}", f"-DMICA_TEST_CUDA={switch(a.gpu_tests)}")
    run("cmake", "--build", out, "--parallel", jobs)
    if testing:
        run("ctest", "--test-dir", out, "--output-on-failure", "--no-tests=error")
    if a.install_prefix:
        run("cmake", "--install", out, "--prefix", a.install_prefix.resolve())


if __name__ == "__main__":
    main()
