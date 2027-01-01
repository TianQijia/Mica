"""POSIX GSA1 canonical-caseless collision regression, no GPU work needed."""
import argparse
from hashlib import sha256
import os
from pathlib import Path
from struct import pack
import subprocess
import tempfile
import unicodedata

FIRST = "α\u0345\u0301.txt"
SECOND = "α\u0301\u0345.txt"
MAGIC = b"GSA1\r\n\x1a\n"
TRAILER = b"GSAEND1\n"


def entry(name):
    path = name.encode("utf-8")
    return pack("<I", len(path)) + path + pack("<IIQ", 1, 0o644, 0) + sha256(b"").digest()


def index(names):
    body = pack("<II", 0, len(names)) + b"".join(entry(name) for name in names)
    return MAGIC + body + pack("<Q", len(body)) + sha256(body).digest() + TRAILER


def check(cli, root, route):
    env = {**os.environ, "MICA_GPU": "cpu", "CUDA_VISIBLE_DEVICES": "-1"}

    def run(*args, reject=False, expected=None):
        p = subprocess.run([cli, *(str(a) for a in args)], env=env,
                           capture_output=True, timeout=120)
        if reject:
            assert p.returncode == 1, (args, p.returncode, p.stdout.decode(errors="replace"))
            if expected:
                assert expected in p.stderr.decode(errors="replace"), (args, p.stderr)
        else:
            assert p.returncode == 0, (args, p.returncode, p.stderr.decode(errors="replace"))
        return p.stdout

    assert FIRST != SECOND
    assert unicodedata.normalize("NFD", FIRST) == unicodedata.normalize("NFD", SECOND)
    # A control confirms both the normal archive parser and publication work.
    control = root / "control.gsa"
    control.write_bytes(index([FIRST]))
    run("info", control)
    run("verify", control)
    output = root / "control-out"
    run("unpack", control, output)
    assert (output / FIRST).read_bytes() == b""

    # Construct a structurally valid index with two empty files and a
    # recomputed index digest, so the only fault is the canonical collision.
    malformed = root / "collision.gsa"
    malformed.write_bytes(index([FIRST, SECOND]))
    run("info", malformed, reject=True, expected="Duplicate GSA1 path")
    run("verify", malformed, reject=True, expected="Duplicate GSA1 path")
    out = root / "must-not-publish"
    run("unpack", malformed, out, reject=True, expected="Duplicate GSA1 path")
    assert not out.exists()

    # Linux can physically create both spellings. The writer must reject
    # them before publication rather than invent an inaccessible archive.
    src = root / "source"
    src.mkdir()
    (src / FIRST).write_bytes(b"first")
    (src / SECOND).write_bytes(b"second")
    actual = {p.name for p in src.iterdir()}
    if actual == {FIRST, SECOND}:
        target = root / "must-not-write.gsa"
        run("pack", *route, target, src, reject=True, expected="Duplicate GSA1 path")
        assert not target.exists()
        print("PASS POSIX canonical-caseless GSA1 writer collision rejection and rollback")
    elif len(actual) == 1:
        # Default APFS may normalize names before storage; no physical pair
        # exists to test. The checksummed malicious index above still applies.
        print("SKIP writer fixture: filesystem aliases canonically equivalent spellings")
    else:
        raise AssertionError(actual)
    assert not list(root.rglob(".shpack.*"))
    print("PASS POSIX canonical-caseless GSA1 malformed index rejection and rollback")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("shpack", type=Path)
    p.add_argument("--legacy-cuda-route", action="store_true",
                   help="test milestone B before unified --backend CPU is available")
    a = p.parse_args()
    with tempfile.TemporaryDirectory(prefix="mica-linux-path-") as d:
        check(a.shpack.resolve(), Path(d), ("--cuda",) if a.legacy_cuda_route else ("--backend", "cpu"))
