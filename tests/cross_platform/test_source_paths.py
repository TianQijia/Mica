"""GSA/GSC POSIX source path spelling and no-final-symlink contract."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "cuda"))
from test_common_sources import FIXTURES


def check(shc, shpack, root, route):
    env = {**os.environ, "MICA_GPU": "cpu", "CUDA_VISIBLE_DEVICES": "-1"}
    def run(cli, *args, reject=False, expected=None):
        p = subprocess.run([cli, *(str(x) for x in args)], env=env,
                           capture_output=True, timeout=120)
        assert p.returncode == int(reject), (args, p.returncode, p.stdout, p.stderr)
        if expected:
            assert expected in p.stderr.decode(errors="replace"), p.stderr
        return p.stdout

    first, second = root/"one", root/"two"
    first.mkdir(); second.mkdir()
    (first/"first.txt").write_bytes(b"one")
    (second/"second.txt").write_bytes(b"two")
    # With multiple input dirs the archive retains both root labels, whether
    # the caller included a trailing separator or not.
    a = root/"plain.gsa"
    b = root/"trailing.gsa"
    run(shpack,"pack",*route,a,first,second)
    run(shpack,"pack",*route,b,str(first)+"/",str(second)+"/")
    expected = {"one", "one/first.txt", "two", "two/second.txt"}
    for archive in (a,b):
        rows = json.loads(run(shpack,"info",archive))["entries"]
        assert {r["path"] for r in rows} == expected, rows
    restored = root/"restored"
    run(shpack,"unpack",b,restored)
    assert (restored/"one/first.txt").read_bytes() == b"one"
    assert (restored/"two/second.txt").read_bytes() == b"two"

    link = root/"link"
    link.symlink_to(first,target_is_directory=True)
    for i,spelling in enumerate((str(link),str(link)+"/",str(link)+"/.")):
        out=root/f"gsa-link-{i}.gsa"
        run(shpack,"pack",*route,out,spelling,reject=True,expected="symbolic link")
        assert not out.exists()

    images=root/"images"; images.mkdir()
    # Common-image exact source path needs no GPU even in milestone B.
    (images/"source.jpg").write_bytes(FIXTURES["same.JPEG"])
    frames=root/"frames"
    run(shc,"pack","gsc1","--batch",str(images)+"/",frames)
    assert len(list(frames.iterdir())) == 1
    image_link=root/"image-link"
    image_link.symlink_to(images,target_is_directory=True)
    for i,spelling in enumerate((str(image_link),str(image_link)+"/",str(image_link)+"/.")):
        out=root/f"gsc-link-{i}"
        run(shc,"pack","gsc1","--batch",spelling,out,reject=True,expected="real directory")
        assert not out.exists()
    assert not list(root.rglob(".shpack.*"))
    print("PASS GSA/GSC trailing separators preserve labels and reject root symlinks")


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("shc",type=Path);p.add_argument("shpack",type=Path)
    p.add_argument("--legacy-cuda-route",action="store_true")
    a=p.parse_args()
    with tempfile.TemporaryDirectory(prefix="mica-source-paths-") as d:
        check(a.shc.resolve(),a.shpack.resolve(),Path(d),("--cuda",) if a.legacy_cuda_route else ("--backend","cpu"))
