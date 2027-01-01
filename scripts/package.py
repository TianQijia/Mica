#!/usr/bin/env python3
"""Build and validate local macOS release assets without running Installer."""
from pathlib import Path
import hashlib
import re
import plistlib
import shutil
import subprocess
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
VERSION = (ROOT / "VERSION").read_text().strip()
if not re.fullmatch(r"(?:0|[1-9][0-9]*)(?:\.(?:0|[1-9][0-9]*)){2}(?:-(?:alpha|beta|rc)\.[1-9][0-9]*)?", VERSION):
    raise ValueError("Expected X.Y.Z or X.Y.Z-{alpha,beta,rc}.N in VERSION")
DIST = ROOT / "dist" / VERSION
NOTICES = {"LICENSE.txt": ROOT / "LICENSE", "PROVENANCE.md": ROOT / "docs/PROVENANCE.md"}
UNIFIED = VERSION.startswith("2.")
COMMANDS = ("mica", "shc", "shpack")
APPS = {"Mica": ROOT / "build/macos/mica/Mica.app"} if UNIFIED else {
    "Studio": ROOT / "build/macos/studio/Mica Studio.app",
    "Archive": ROOT / "build/macos/archive/Mica Archive.app",
}
ARCH = "macOS-arm64"


def run(*args):
    subprocess.run(args, check=True)


def verify(binary):
    run("codesign", "--verify", "--deep", "--strict", binary)


def zip_tree(folder, output, target):
    paths = [folder] + sorted(folder.rglob("*"))
    with zipfile.ZipFile(output, "x", zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
        for path in paths:
            name = path.relative_to(folder.parent)
            if path.is_symlink() or not str(name).isascii() or path.name.startswith("."):
                raise ValueError(f"Unexpected package entry {name}")
            archive.write(path, name)
    run("ditto", "-x", "-k", output, target)
    recovered = target / folder.name
    run("diff", "-rq", folder, recovered)
    return recovered


def installer(scratch, output):
    """Use a component package so Installer copies only the expected app bundles."""
    root = scratch / "applications"
    root.mkdir()
    for app in APPS.values():
        shutil.copytree(app, root / app.name)
    components = scratch / "components.plist"
    run("pkgbuild", "--analyze", "--root", root, components)
    items = plistlib.loads(components.read_bytes())
    if len(items) != len(APPS):
        raise RuntimeError("Unexpected number of app bundles")
    for item in items:
        item["BundleIsRelocatable"] = False
    components.write_bytes(plistlib.dumps(items))
    run("pkgbuild", "--root", root, "--install-location", "/Applications",
        "--component-plist", components, "--identifier", "io.github.tianqijia.mica.apps",
        "--ownership", "recommended", "--version", VERSION, scratch / "Apps.pkg")
    distribution = scratch / "Distribution.xml"
    title = "Mica" if UNIFIED else "Mica Studio and Mica Archive"
    distribution.write_text(f'''<?xml version="1.0" encoding="utf-8"?>
<installer-gui-script minSpecVersion="2">
  <title>Mica</title>
  <options customize="never" require-scripts="false" hostArchitectures="arm64"/>
  <domains enable_anywhere="false" enable_currentUserHome="false" enable_localSystem="true"/>
  <volume-check><allowed-os-versions><os-version min="26.0"/></allowed-os-versions></volume-check>
  <choices-outline><line choice="apps"/></choices-outline>
  <choice id="apps" visible="false" title="{title}">
    <pkg-ref id="io.github.tianqijia.mica.apps"/>
  </choice>
  <pkg-ref id="io.github.tianqijia.mica.apps">Apps.pkg</pkg-ref>
</installer-gui-script>
''')
    run("productbuild", "--distribution", distribution, "--package-path", scratch, output)
    expanded = scratch / "expanded"
    run("pkgutil", "--expand-full", output, expanded)
    for app in APPS.values():
        copy, = expanded.rglob(app.name)
        verify(copy)
        run("diff", "-rq", app, copy)


def main():
    DIST.parent.mkdir(exist_ok=True)
    if DIST.exists():
        raise FileExistsError(f"Archive or move the previous release directory first: {DIST}")
    with tempfile.TemporaryDirectory(prefix="mica-", dir=DIST.parent) as d:
        scratch = Path(d)
        outputs = scratch / "uploads"
        outputs.mkdir()
        icons = set()
        for label, app in APPS.items():
            verify(app)
            resources = app / "Contents/Resources"
            for filename, original in NOTICES.items():
                if (resources / filename).read_bytes() != original.read_bytes():
                    raise ValueError(f"Stale {filename} in {app.name}. Run make build.")
            notices = (resources / "THIRD-PARTY.txt").read_bytes()
            required = [b"libjpeg-turbo ", b"libpng ", b"WebP ", b"Independent JPEG Group",
                        b"libjxl ", b"Highway ", b"Brotli ", b"skcms "]
            if UNIFIED or label == "Archive":
                required.extend([b"Zstandard ", b"zlib-ng "])
            if not all(marker in notices for marker in required):
                raise ValueError(f"Incomplete third-party notices in {app.name}. Run make build.")
            meta = plistlib.loads((app / "Contents/Info.plist").read_bytes())
            icon = resources / meta["CFBundleIconFile"]
            run("iconutil", "-c", "iconset", icon, "-o", scratch / f"{label}.iconset")
            icons.add(icon.read_bytes())
            version = meta["CFBundleShortVersionString"]
            if UNIFIED:
                if (meta.get("MicaVersion") != VERSION or version != VERSION.split("-")[0] or
                        meta.get("CFBundleVersion") != version or meta.get("CFBundleExecutable") != "Mica" or
                        meta.get("CFBundleIdentifier") != "io.github.tianqijia.mica.desktop" or
                        meta.get("LSMinimumSystemVersion") != "26.0"):
                    raise ValueError("Mica.app metadata does not match this release. Run make build.")
                helper = app / "Contents/Helpers/mica"
                verify(helper)
                run("cmp", helper, ROOT / "build/bin/mica")
                name = f"Mica-{VERSION}-{ARCH}.zip"
            else:
                name = f"Mica-{label}-{version}-{ARCH}.zip"
            recovered = zip_tree(app, outputs / name, scratch / "unpacked")
            verify(recovered)
        if not UNIFIED and len(icons) != len(APPS):
            raise ValueError("Studio and Archive must use distinct icons")
        cli = scratch / "Mica-CLI"
        cli.mkdir()
        if UNIFIED:
            shutil.copy2(ROOT / "VERSION", cli)
        shutil.copy2(ROOT / "docs/MICA-CLI.md", cli)
        for command in COMMANDS:
            shutil.copy2(ROOT / "build/bin" / command, cli)
        for filename, original in NOTICES.items():
            shutil.copyfile(original, cli / filename)
        notices = APPS["Mica" if UNIFIED else "Archive"] / "Contents/Resources/THIRD-PARTY.txt"
        shutil.copyfile(notices, cli / "THIRD-PARTY.txt")
        (cli / "README.txt").write_text(
            "Mica CLI for macOS 26+ on Apple silicon. Run ./mica --help.\n"
            "适用于配备 Apple 芯片的 macOS 26 或更高版本。运行 ./mica --help。\n"
            "English / 中文  https://github.com/TianQijia/Mica\n"
            "This software is based in part on the work of the Independent JPEG Group.\n")
        recovered = zip_tree(cli, outputs / f"Mica-CLI-{VERSION}-{ARCH}.zip", scratch / "unpacked")
        for command in COMMANDS:
            verify(recovered / command)
            if UNIFIED:
                expected = {"mica": f"Mica {VERSION}", "shc": f"Mica Studio {VERSION} (SHC)",
                            "shpack": f"Mica Archive {VERSION}"}
                actual = subprocess.check_output([recovered / command, "--version"], text=True).strip()
                if actual != expected[command]:
                    raise ValueError(f"Unexpected version for {command}: {actual!r}")
            else:
                run(recovered / command, "--help" if command == "mica" else "--version")
        installer(scratch, outputs / f"Mica-{VERSION}-{ARCH}.pkg")
        checksums = "".join(f"{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.name}\n"
                            for p in sorted(outputs.iterdir()))
        (outputs / "SHA256SUMS.txt").write_text(checksums)
        outputs.rename(DIST)
        print(checksums, end="")


if __name__ == "__main__":
    main()
