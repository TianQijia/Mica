"""Package the opt-in Windows NVIDIA command lines independently of stable builds."""
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
from zipfile import ZIP_DEFLATED, ZipFile

from package_windows import notices, verify


CLI = ("mica.exe", "shc.exe", "shpack.exe")
TARGETS = (75, 80, 86, 89, 90, 100, 120)


def check_modules(folder, build, test):
    env = dict(os.environ, PATH=str(Path(os.environ["SystemRoot"]) / "System32"), MICA_GPU="nvidia")
    env.pop("MICA_NVRTC_DIR", None)
    for name in CLI:
        path = folder / name
        binary = path.read_bytes()
        for module in ["mica.ptx", *(f"sm_{sm}.cubin" for sm in TARGETS)]:
            code = (build / "cuda" / module).read_bytes()
            if not code or code not in binary:
                raise ValueError(f"{name}: missing CUDA module {module}")
        help_text = subprocess.check_output([path, "--help"], cwd=folder, env=env)
        if name == "mica.exe":
            if test:
                subprocess.run([path, "devices", "--cuda"], check=True, cwd=folder, env=env)
            continue
        if b"--cuda-check" not in help_text:
            raise ValueError(f"Expected a CUDA build of {name}")
        if test:
            subprocess.run([path, "--cuda-check"], check=True, cwd=folder, env=env)


def package(root, llvm, versions, *, test):
    build = root / "build/cuda-x64"
    dist = root / "dist/cuda"
    dist.mkdir(parents=True, exist_ok=True)
    name = "Mica-GPU2-Preview-Windows-x64-CLI"
    target = dist / (name + ".zip")
    with tempfile.TemporaryDirectory(dir=dist) as scratch:
        folder = Path(scratch) / name
        docs = folder / "docs"
        docs.mkdir(parents=True)
        for binary in CLI:
            shutil.copy2(build / "bin" / binary, folder)
        shutil.copy2(root / "docs/PROVENANCE.md", folder)
        for doc in ("MICA-CLI.md", "GSA1.md", "MPR1.md", "GSC1-METADATA.md", "GSC1-SOURCE.md"):
            text = (root / "docs" / doc).read_text(encoding="utf-8")
            for ref in ("ARCHITECTURE.md", "BUILD.md"):
                text = text.replace(f"]({ref})", f"](https://github.com/TianQijia/Mica/blob/main/docs/{ref})")
            (docs / doc).write_text(text, encoding="utf-8", newline="\n")
        shutil.copy2(root / "LICENSE", folder / "LICENSE.txt")
        manual = (root / "docs/CUDA-CLI.md").read_text(encoding="utf-8")
        (folder / "README.md").write_text(
            manual.replace("](GSC1-METADATA.md)", "](docs/GSC1-METADATA.md)").replace("](GSC1-SOURCE.md)", "](docs/GSC1-SOURCE.md)"),
            encoding="utf-8", newline="\n")
        (folder / "THIRD-PARTY.txt").write_text(
            notices(root / "build/deps", llvm, versions), encoding="utf-8", newline="\n")
        draft = Path(scratch) / target.name
        with ZipFile(draft, "x", ZIP_DEFLATED, compresslevel=9) as z:
            for path in sorted(folder.rglob("*")):
                if path.is_file():
                    z.write(path, path.relative_to(scratch))
        recovered = Path(scratch) / "verify"
        with ZipFile(draft) as z:
            z.extractall(recovered)
        verify(recovered / name, "x64", build, cli_only=True)
        check_modules(recovered / name, build, test)
        with draft.open("rb") as stream:
            digest = hashlib.file_digest(stream, "sha256").hexdigest()
        digest_file = Path(scratch) / "SHA256SUMS.txt"
        digest_file.write_text(f"{digest}  {target.name}\n", encoding="ascii", newline="\n")
        draft.replace(target)
        digest_file.replace(dist / digest_file.name)
        print("Verified", target, digest)
