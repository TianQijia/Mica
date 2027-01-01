"""Package the x64 Windows applications and decoder SDK with embedded CUDA kernels."""
import json
import subprocess

from package_windows import CLI, VIEWER, notices, portable, runtime_env, write_checksums


TARGETS = (75, 80, 86, 89, 90, 100, 120)


def check_modules(folder, build, test):
    env = runtime_env("nvidia")
    for name in (*CLI, VIEWER):
        path = folder / name
        binary = path.read_bytes()
        for module in ["mica.ptx", *(f"sm_{sm}.cubin" for sm in TARGETS)]:
            code = (build / "cuda" / module).read_bytes()
            if not code or code not in binary:
                raise ValueError(f"{name}: missing CUDA module {module}")
        if name == VIEWER:
            continue
        help_text = subprocess.check_output([path, "--help"], cwd=folder, env=env, timeout=60)
        if name == "mica.exe":
            if test:
                devices = json.loads(subprocess.check_output(
                    [path, "devices", "--backend", "cuda"], cwd=folder, env=env, timeout=60))
                if devices["selected"] != "cuda":
                    raise ValueError("CUDA hardware check did not select CUDA")
            continue
        if b"--cuda-check" not in help_text:
            raise ValueError(f"Expected a CUDA build of {name}")
        if test:
            subprocess.run([path, "--cuda-check"], check=True, cwd=folder, env=env, timeout=180)


def package(root, llvm, versions, *, test):
    dist = root / "dist/cuda"
    credits = notices(root / "build/deps", llvm, versions)
    archive = portable(root, llvm, credits, "x64", dist,
                       cuda_check=lambda folder, build: check_modules(folder, build, test))
    write_checksums(dist, [archive])
