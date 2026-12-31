"""Compile the opt-in Windows CUDA CLI kernels at build time.

NVRTC is only a compiler here. Embed native modules for common generations
and PTX for forward compatibility. Neither NVRTC nor its builtins are
loaded by the end-user binaries.
"""
import argparse
import ctypes as ct
from pathlib import Path
import hashlib
import os
import subprocess
import tempfile
import zipfile


VERSION = "12.9.86"
WHEEL = ("https://files.pythonhosted.org/packages/52/de/823919be3b9d0ccbf1f784035423c5f18f4267fb0123558d58b813c6ec86/"
         "nvidia_cuda_nvrtc_cu12-12.9.86-py3-none-win_amd64.whl")
DIGEST = "72972ebdcf504d69462d3bcd67e7b81edd25d0fb85a2c46d3ea3517666636349"
DLL = "nvrtc64_120_0.dll"
BUILTINS = "nvrtc-builtins64_129.dll"


def compiler(root):
    given = os.getenv("MICA_NVRTC_DIR")
    folder = Path(given).resolve() if given else root / "build/tools" / ("nvrtc-" + VERSION)
    if given or all((folder / name).is_file() for name in (DLL, BUILTINS, "License.txt")):
        return folder
    folder.parent.mkdir(parents=True, exist_ok=True)
    print("Fetching the NVIDIA NVRTC build tools", VERSION, flush=True)
    with tempfile.TemporaryDirectory(dir=folder.parent) as scratch:
        wheel = Path(scratch) / "compiler.whl"
        subprocess.run(["curl.exe", "--proto", "=https", "-fsSL", "--retry", "3",
                        "--max-time", "600", WHEEL, "-o", str(wheel)], check=True)
        with wheel.open("rb") as f:
            if hashlib.file_digest(f, "sha256").hexdigest() != DIGEST:
                raise ValueError("Wrong SHA-256 for NVRTC wheel")
        new = Path(scratch) / "nvrtc"
        new.mkdir()
        with zipfile.ZipFile(wheel) as z:
            for name in (DLL, BUILTINS, "License.txt"):
                member, = (m for m in z.namelist() if Path(m).name.lower() == name.lower())
                (new / name).write_bytes(z.read(member))
        folder.mkdir(exist_ok=True)
        for name in (BUILTINS, DLL, "License.txt"):
            (new / name).replace(folder / name)
    return folder


def compile_module(nvrtc, source, arch, headers):
    program = ct.c_void_p()

    def call(name, *args):
        rc = getattr(nvrtc, "nvrtc" + name)(*args)
        if rc:
            raise RuntimeError(f"nvrtc{name} failed with status {rc}")

    array = ct.c_char_p * len(headers)
    names = array(*(f.name.encode("ascii") for f in headers))
    contents = array(*(f.read_bytes() for f in headers))
    call("CreateProgram", ct.byref(program), source, b"mica_cuda.cu", len(headers), contents, names)
    try:
        args = [b"--std=c++17", b"--gpu-architecture=" + arch.encode("ascii"), b"--fmad=false"]
        status = nvrtc.nvrtcCompileProgram(program, len(args), (ct.c_char_p * len(args))(*args))
        length = ct.c_size_t()
        call("GetProgramLogSize", program, ct.byref(length))
        log = ct.create_string_buffer(length.value)
        call("GetProgramLog", program, log)
        if log.value:
            print(log.value.decode("utf-8", "replace"), flush=True)
        if status:
            raise RuntimeError(f"CUDA compilation failed for {arch} ({status})")
        kind = "CUBIN" if arch.startswith("sm_") else "PTX"
        call("Get" + kind + "Size", program, ct.byref(length))
        data = ct.create_string_buffer(length.value)
        call("Get" + kind, program, data)
        return data.raw
    finally:
        call("DestroyProgram", ct.byref(program))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--arch", type=int, action="append", choices=(75, 80, 86, 89, 90, 100, 120))
    parser.add_argument("sources", nargs="+", type=Path)
    args = parser.parse_args()
    if os.name != "nt" or ct.sizeof(ct.c_void_p) != 8:
        parser.error("NVRTC requires 64-bit Windows Python")
    folder = compiler(Path(__file__).resolve().parents[1])
    # NVRTC loads its matching builtins by filename. Preload the exact DLL.
    with os.add_dll_directory(str(folder)):
        builtins = ct.WinDLL(str(folder / BUILTINS))
        nvrtc = ct.WinDLL(str(folder / DLL))
        headers = [f for f in args.sources if f.suffix == ".cuh"]
        code = b"\n".join(b'#line 1 "' + f.name.encode("ascii") + b'"\n' + f.read_bytes()
                           for f in args.sources if f.suffix == ".cu")
        args.out.mkdir(parents=True, exist_ok=True)
        targets = [("compute_75", "mica.ptx")]
        targets.extend((f"sm_{sm}", f"sm_{sm}.cubin") for sm in args.arch or [120])
        for target, filename in targets:
            blob = compile_module(nvrtc, code, target, headers)
            print(target, len(blob), "B")
            (args.out / filename).write_bytes(blob)
        del nvrtc, builtins


if __name__ == "__main__":
    main()
