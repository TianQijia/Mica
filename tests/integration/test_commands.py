"""Check shared CLI status codes, UTF-8 output and option delimiters."""
import json
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

from PIL import Image

from test_parity import PACK, SHC


def check(root):
    def run(tool, *args, status=0):
        result = subprocess.run([tool, *args], cwd=root, capture_output=True, encoding="utf-8",
                                env={**os.environ, "SHPACK_PROGRESS": "0"})
        assert result.returncode == status, (args, result.returncode, result.stderr)
        return result.stdout, result.stderr

    # Studio and Archive have distinct, established usage-error conventions.
    for tool, name in ((SHC, "shc"), (PACK, "shpack")):
        help_text, error = run(tool, "--help")
        assert not error and f"{name} pack" in help_text
        usage, error = run(tool)
        assert usage and not error
        expected = ("", usage) if tool == SHC else (usage, "")
        assert run(tool, "unknown-command", status=2) == expected

    raw = "透明图片.png"
    Image.new("RGBA", (11, 7), (17, 51, 93, 0)).save(root / raw)
    out, error = run(SHC, "info", raw)
    assert not error and "11 × 7" in out and "RGBA" in out
    out, error = run(SHC, "verify", raw, status=1)
    assert not out and "SHC" in error

    # An alias can refer to record zero. Keep its parent in JSON and text,
    # and preserve UTF-8 names starting with '--' in all three listings.
    names = ["--first.bin", "--副本.bin"]
    bundle = "--archive.shpack"
    for name in names:
        (root / name).write_bytes(b"same payload")
    out, error = run(PACK, "pack", "--jobs", "2x", "--", bundle, *names, status=1)
    assert not out and error and not (root / bundle).exists()
    run(PACK, "pack", "--fast", "--", bundle, *names)
    entries = json.loads(run(PACK, "info", bundle)[0])["entries"]
    assert [e["path"] for e in entries] == names
    assert entries[1]["kind"] == "alias" and entries[1]["parents"] == [0]
    lines = run(PACK, "list", bundle)[0].splitlines()
    assert lines[1].endswith(names[1] + "  ← #0")
    rows = run(PACK, "list", "--tsv", bundle)[0].splitlines()[1:]
    assert [r.split("\t")[-1] for r in rows] == names
    run(PACK, "verify", "--", bundle)
    run(PACK, "unpack", "--", bundle, "out", names[1])
    assert list((root / "out").iterdir()) == [root / "out" / names[1]]
    assert (root / "out" / names[1]).read_bytes() == (root / names[0]).read_bytes()


if __name__ == "__main__":
    with TemporaryDirectory(prefix="mica-commands-") as folder:
        check(Path(folder))
