"""Check the Linux executables in isolation, without a visible CUDA device."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
from tempfile import TemporaryDirectory

from PIL import Image


def check(shc, shpack, cuda, root):
    def run(binary, *args, fail=False):
        command = [binary, *args]
        env = {**os.environ, "LC_ALL": "C", "CUDA_VISIBLE_DEVICES": "-1", "MICA_GPU": "nvidia"}
        result = subprocess.run(command, cwd=root, env=env, capture_output=True, timeout=40)
        assert result.returncode == int(fail), (args, result.returncode, result.stderr)
        return (result.stderr if fail else result.stdout).decode("utf-8")

    for binary in (shc, shpack):
        assert binary.read_bytes()[:5] == b"\x7fELF\x02"
        needed = subprocess.check_output(["readelf", "-d", binary], text=True)
        assert not any(x in needed for x in ("[libcuda", "[libnvrtc")), needed
        help_text = run(binary, "--help")
        assert ("--cuda-check" in help_text) == cuda
        if cuda:
            error = run(binary, "--cuda-check", fail=True)
            assert "CUDA" in error and ("driver" in error or "device" in error), error

    formats = set(run(shc, "--formats").split())
    assert {"png", "jpeg", "jxl", "webp", "bmp"} <= formats
    assert not formats.intersection({"heic", "gif", "avif", "tif"}), formats
    src = root / "源图"
    src.mkdir()
    picture = src / "透明.png"
    rgba = bytes((x * 13 + x // 9) & 255 if x % 4 != 3 else 0 for x in range(37 * 51 * 4))
    Image.frombytes("RGBA", (37, 51), rgba).save(picture)
    legacy = root / "photo.shc"
    run(shc, "pack", "speed", picture, legacy)
    run(shc, "verify", legacy)
    run(shc, "unpack", legacy, "restored.png")
    with Image.open(root / "restored.png") as decoded:
        assert decoded.size == (37, 51) and decoded.convert("RGBA").tobytes() == rgba
    (src / "empty").mkdir()
    (src / "空文件").touch()
    note = src / "note"
    note.write_bytes(b"Mica\n" * 47)
    note.chmod(0o640)
    run(shpack, "pack", "--cpu", "--fast", "test.shpack", src)
    run(shpack, "verify", "test.shpack")
    run(shpack, "unpack", "test.shpack", "restored")
    restored = root / "restored"
    assert (restored / "empty").is_dir()
    assert (restored / "note").stat().st_mode & 0o777 == 0o640
    for name in (picture.name, "空文件", "note"):
        assert (src / name).read_bytes() == (restored / name).read_bytes()
    run(shpack, "unpack", "test.shpack", "restored", fail=True)
    run(shc, "unpack", legacy, note, fail=True)
    assert note.read_bytes() == b"Mica\n" * 47
    assert not list(root.rglob(".shpack.*"))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("shc", type=Path)
    parser.add_argument("shpack", type=Path)
    parser.add_argument("--cuda", action="store_true")
    opt = parser.parse_args()
    with TemporaryDirectory(prefix="mica-linux-") as folder:
        tmp = Path(folder)
        check(Path(shutil.copy2(opt.shc, tmp)), Path(shutil.copy2(opt.shpack, tmp)), opt.cuda, tmp)
    print("PASS Linux ELF, device isolation, SHC and SHPACK1")
