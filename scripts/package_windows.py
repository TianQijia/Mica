"""Stage the Windows ZIPs with their matching decoder SDK and license texts."""
import hashlib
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


def verify(folder, arch, build, *, cli_only=False):
    binaries = list(folder.glob("*.exe"))
    if not cli_only:
        binaries.append(folder / "decoder/shc.dll")
    for binary in binaries:
        data = binary.read_bytes()
        offset = struct.unpack_from("<I", data, 60)[0]
        signature, machine = struct.unpack_from("<4sH", data, offset)
        if signature != b"PE\0\0" or machine != {"x64": 0x8664, "x86": 0x14C}[arch]:
            raise ValueError(f"Wrong architecture for {binary}")
        if binary.suffix == ".exe":
            app = "studio" if binary.stem in ("shc", "Mica Studio") else "archive"
            verify_icon(data, (build / f"mica-{app}.ico").read_bytes())
    # Exercise the unpacked executables, outside the build tree and with a
    # minimal search path. A development runtime must not be needed.
    env = dict(os.environ, MICA_GPU="cpu", PATH=str(Path(os.environ["SystemRoot"]) / "System32"))
    formats = []
    for cli in ("shc.exe", "shpack.exe"):
        formats.append(subprocess.check_output([folder / cli, "--formats"], cwd=folder, env=env))
    if formats[0] != formats[1] or b"jxl" not in formats[0]:
        raise ValueError("The two readers disagree on image formats.")
    subprocess.run([folder / "mica.exe", "--help"], cwd=folder, env=env, check=True)


def package(root, llvm, versions, arches):
    version = (root / "VERSION").read_text().strip()
    if not re.fullmatch(r"\d+\.\d+\.\d+(?:-(?:alpha|beta|rc)\.\d+)?", version):
        raise ValueError("Unexpected VERSION")
    dist = root / "dist/windows"
    dist.mkdir(parents=True, exist_ok=True)
    credits = notices(root / "build/deps", llvm, versions)
    for arch in arches:
        name = f"Mica-{version}-Windows-{arch}"
        build = root / "build" / ("windows-" + arch)
        target = dist / name
        archive = dist / (name + ".zip")
        with tempfile.TemporaryDirectory(dir=dist) as temp:
            stage = Path(temp) / name
            sdk = stage / "decoder"
            sdk.mkdir(parents=True)
            for file in ("Mica Archive.exe", "Mica Studio.exe", "mica.exe", "shpack.exe", "shc.exe"):
                shutil.copy2(build / "bin" / file, stage)
            for file in (build / "bin/shc.dll", build / "lib/shc.lib", root / "src/decoder/shc.h",
                         root / "src/decoder/example.c"):
                shutil.copy2(file, sdk)
            shutil.copy2(root / "LICENSE", stage / "LICENSE.txt")
            shutil.copy2(root / "docs/PROVENANCE.md", stage)
            shutil.copy2(root / "docs/MICA-CLI.md", stage)
            shutil.copy2(root / "docs/WINDOWS.md", stage / "README.md")
            (stage / "THIRD-PARTY.txt").write_text(credits, encoding="utf-8", newline="\n")
            draft = Path(temp) / archive.name
            with ZipFile(draft, "x", ZIP_DEFLATED, compresslevel=9) as z:
                for file in sorted(stage.rglob("*")):
                    if file.is_file():
                        z.write(file, file.relative_to(temp))
            recovered = Path(temp) / "verify"
            with ZipFile(draft) as z:
                z.extractall(recovered)
            verify(recovered / name, arch, build)
            # Refresh only files belonging to this build. Do not put any
            # user-created files in an existing unpacked folder into the ZIP.
            shutil.copytree(stage, target, dirs_exist_ok=True)
            draft.replace(archive)
            print("Verified", archive)
    with (dist / "SHA256SUMS.txt").open("w", encoding="ascii", newline="\n") as checksums:
        for file in sorted(dist.glob(f"Mica-{version}-Windows-x*.zip")):
            with file.open("rb") as stream:
                digest = hashlib.file_digest(stream, "sha256").hexdigest()
            checksums.write(f"{digest}  {file.name}\n")
