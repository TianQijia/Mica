"""Stage the Windows ZIPs with their matching decoder SDK and license texts."""
import ctypes
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile
from zipfile import ZIP_DEFLATED, ZipFile


def notices(src, llvm, versions):
    sections = ["This software is based in part on the work of the Independent JPEG Group."]
    for name, docs in (
        ("jpeg", ["LICENSE.md", "README.ijg"]), ("png", ["LICENSE"]),
        ("webp", ["COPYING", "PATENTS"]), ("libjxl", ["LICENSE", "PATENTS"]),
        ("highway", ["LICENSE", "LICENSE-BSD3"]), ("brotli", ["LICENSE"]),
        ("skcms", ["LICENSE"]), ("zstd", ["LICENSE"]), ("zng", ["LICENSE.md"]),
        ("zlib", ["LICENSE"]),
    ):
        repo, ref, _ = versions[name]
        base = src / ("libjxl/third_party" if name in ("highway", "brotli", "skcms") else "") / name
        sections.append(f"{repo} {ref}")
        sections.extend((base / file).read_text(encoding="utf-8") for file in docs)
    sections.extend([llvm.name, (llvm / "LICENSE.TXT").read_text(encoding="utf-8")])
    for license_file in sorted((llvm / "x86_64-w64-mingw32/share/mingw32").glob("COPYING*")):
        sections.extend([license_file.name, license_file.read_text(encoding="utf-8")])
    return "\n\n".join(sections)


def verify_icon(exe, ico):
    # RC embeds each image from the ICO as an individual RT_ICON resource.
    # Check both Explorer and taskbar sizes in the recovered ZIP.
    count, = struct.unpack_from("<H", ico, 4)
    sizes = set()
    for i in range(count):
        size, length, offset = struct.unpack_from("<B7xII", ico, 6 + 16*i)
        if length and ico[offset:offset+length] in exe:
            sizes.add(size or 256)
    if len(sizes) != count or not {16, 32, 48, 256} <= sizes:
        raise ValueError("Missing or incorrect application icon")


VIEWER = "Mica Viewer.exe"
CLI = ("mica.exe", "shc.exe", "shpack.exe")
APPS = (VIEWER, *CLI, "Mica Studio.exe", "Mica Archive.exe")
SDK = ("shc.dll", "shc.lib", "shc.h", "example.c")
SYSTEM_DLLS = {
    "advapi32", "bcrypt", "comctl32", "d2d1", "d3d11", "dwmapi", "dwrite", "dxgi",
    "gdi32", "gdiplus", "kernel32", "ole32", "oleacc", "oleaut32", "shell32", "shlwapi",
    "user32", "uxtheme", "windowscodecs",
}


def release_version(root):
    version = (root / "VERSION").read_text(encoding="ascii").strip()
    if not re.fullmatch(r"(?:0|[1-9]\d*)(?:\.(?:0|[1-9]\d*)){2}(?:-(?:alpha|beta|rc)\.[1-9]\d*)?", version):
        raise ValueError("Unexpected VERSION")
    return version


def verify_version(binary, version):
    # Read Win32 resources without loading the image, including Win32 DLLs
    # from a 64-bit build host.
    api = ctypes.windll.version
    size = api.GetFileVersionInfoSizeW(str(binary), None)
    data = ctypes.create_string_buffer(size)
    if not size or not api.GetFileVersionInfoW(str(binary), 0, size, data):
        raise ValueError(f"Missing Windows version resource in {binary}")
    for key in ("FileVersion", "ProductVersion"):
        field = "\\StringFileInfo\\040904B0\\" + key
        value, length = ctypes.c_wchar_p(), ctypes.c_uint()
        if not api.VerQueryValueW(data, field, ctypes.byref(value), ctypes.byref(length)) or value.value != version:
            raise ValueError(f"{binary}: expected {key} {version}, got {value.value}")


def verify_imports(binary, llvm):
    info = subprocess.check_output([llvm / "bin/llvm-readobj.exe", "--coff-imports", binary])
    imports = re.findall(r"^\s*Name: (\S+\.dll)\s*$", info.decode("utf-8", "replace"), re.I | re.M)
    unexpected = [name for name in imports if not name.lower().startswith("api-ms-win-")
                  and name[:-4].lower() not in SYSTEM_DLLS]
    if not imports or unexpected:
        raise ValueError(f"{binary}: expected only Windows system imports, got {imports}")


def runtime_env(backend="cpu"):
    env = dict(os.environ, MICA_GPU=backend, PATH=str(Path(os.environ["SystemRoot"]) / "System32"))
    env.pop("MICA_NVRTC_DIR", None)
    return env


def verify(folder, arch, build, llvm, version, cuda):
    if release_version(folder) != version:
        raise ValueError("Packaged VERSION differs from the source tree")
    for name in (*APPS, "decoder/shc.dll"):
        binary = folder / name
        data = binary.read_bytes()
        if data != (build / "bin" / binary.name).read_bytes():
            raise ValueError(f"Packaged binary differs from the current build: {name}")
        offset = struct.unpack_from("<I", data, 60)[0]
        signature, machine = struct.unpack_from("<4sH", data, offset)
        if signature != b"PE\0\0" or machine != {"x64": 0x8664, "x86": 0x14C}[arch]:
            raise ValueError(f"Wrong architecture for {binary}")
        verify_version(binary, version)
        verify_imports(binary, llvm)
        if binary.suffix == ".exe":
            app = "studio" if binary.stem in ("shc", "Mica Studio") else "archive"
            verify_icon(data, (build / f"mica-{app}.ico").read_bytes())

    def command(name, *args):
        return subprocess.check_output([folder / name, *args], cwd=folder, env=runtime_env(), timeout=60)

    for name, expected in zip(CLI, (f"Mica {version}", f"Mica Studio {version} (SHC)", f"Mica Archive {version}")):
        if command(name, "--version").decode().strip() != expected:
            raise ValueError(f"Incorrect {name} version, expected {expected}")
    formats = command("shc.exe", "--formats")
    if formats != command("shpack.exe", "--formats") or b"jxl" not in formats:
        raise ValueError("The two readers disagree on image formats.")
    command("mica.exe", "--help")
    # Hosted runners need no NVIDIA driver. The CPU selection still reports
    # whether the shipped unified CLI was compiled with the CUDA backend.
    info = json.loads(command("mica.exe", "devices", "--backend", "cpu"))
    if info["selected"] != "cpu" or not any(d["backend"] == "cuda" and d["compiled"] == cuda
                                             for d in info["devices"]):
        raise ValueError("Unexpected backends in the packaged Mica CLI")


def portable(root, llvm, credits, arch, dist, *, cuda_check=None):
    version = release_version(root)
    cuda = cuda_check is not None
    build = root / "build" / ("cuda-x64" if cuda else f"windows-{arch}")
    name = f"Mica-{version}-Windows-{arch}" + ("-CUDA" if cuda else "")
    dist.mkdir(parents=True, exist_ok=True)
    archive = dist / (name + ".zip")
    with tempfile.TemporaryDirectory(dir=dist) as temp:
        stage = Path(temp) / name
        sdk = stage / "decoder"
        sdk.mkdir(parents=True)
        for file in APPS:
            shutil.copy2(build / "bin" / file, stage)
        for file in (build / "bin/shc.dll", build / "lib/shc.lib", root / "src/decoder/shc.h",
                     root / "src/decoder/example.c"):
            shutil.copy2(file, sdk)
        shutil.copy2(root / "VERSION", stage)
        shutil.copy2(root / "LICENSE", stage / "LICENSE.txt")
        shutil.copy2(root / "docs/PROVENANCE.md", stage)
        shutil.copy2(root / "docs/MICA-CLI.md", stage)
        shutil.copy2(root / "docs/WINDOWS.md", stage / "README.md")
        (stage / "THIRD-PARTY.txt").write_text(credits, encoding="utf-8", newline="\n")
        docs = stage / "docs"
        docs.mkdir()
        for doc in ("MICA-CLI.md", "GSA1.md", "MPR1.md", "GSC1-METADATA.md", "GSC1-SOURCE.md"):
            text = (root / "docs" / doc).read_text(encoding="utf-8")
            repo = "https://github.com/TianQijia/Mica/blob/main/"
            for ref in ("ARCHITECTURE.md", "BUILD.md", "METAL.md", "CUDA.md"):
                text = text.replace(f"]({ref}", f"]({repo}docs/{ref}")
            text = text.replace("](../src/", f"]({repo}src/")
            (docs / doc).write_text(text, encoding="utf-8", newline="\n")
        draft = Path(temp) / archive.name
        with ZipFile(draft, "x", ZIP_DEFLATED, compresslevel=9) as z:
            for file in sorted(stage.rglob("*")):
                if file.is_file():
                    z.write(file, file.relative_to(temp))
        recovered = Path(temp) / "verify"
        with ZipFile(draft) as z:
            z.extractall(recovered)
        verify(recovered / name, arch, build, llvm, version, cuda)
        if cuda:
            cuda_check(recovered / name, build)
        # Only freshly staged files enter the ZIP. Keep unrelated files in
        # an existing local unpacked folder intact when refreshing it.
        shutil.copytree(stage, dist / name, dirs_exist_ok=True)
        draft.replace(archive)
        print("Verified", archive)
    return archive


def write_checksums(dist, archives):
    with (dist / "SHA256SUMS.txt").open("w", encoding="ascii", newline="\n") as checksums:
        for file in sorted(archives):
            with file.open("rb") as stream:
                digest = hashlib.file_digest(stream, "sha256").hexdigest()
            checksums.write(f"{digest}  {file.name}\n")


def package(root, llvm, versions, arches):
    version = release_version(root)
    dist = root / "dist/windows"
    credits = notices(root / "build/deps", llvm, versions)
    for arch in arches:
        portable(root, llvm, credits, arch, dist)
    write_checksums(dist, (file for arch in ("x64", "x86")
                           if (file := dist / f"Mica-{version}-Windows-{arch}.zip").is_file()))
