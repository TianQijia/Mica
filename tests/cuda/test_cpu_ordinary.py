"""GSA CPU-only Zstd/store archives; no device work required for these fixtures."""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import random
import subprocess
import tempfile
from struct import pack, unpack_from
from backend import PACK, DEVICE

SELECTION = (PACK,)


def run(cli,*args,reject=False):
    env={**os.environ,"MICA_GPU":DEVICE,"MICA_MIXED_STATS":"1"}
    p=subprocess.run([cli,*args],env=env,capture_output=True,timeout=180)
    assert p.returncode==int(reject),(args,p.returncode,p.stderr.decode())
    if not reject and args[0] in ("pack","verify","unpack"):
        assert b"CPU-only" in p.stdout and b"0 / 0 B" in p.stdout,p.stdout
        for line in p.stderr.decode().splitlines():
            if line.startswith("MICA_MIXED_STATS"):
                metrics=dict(s.split("=") for s in line.split()[2:])
                assert int(metrics["gpu"])==0,metrics
                print(line)
    return p.stdout


def check(cli,work):
    src=work/"documents";src.mkdir()
    # The large source crosses ordinary 32 MiB block boundaries. The
    # preceding/next source slices hash in logical file order.
    files={
        "large.txt":b"mixed document data\n"*(2_000_000),
        "notes.txt":b"Mica document\n"*2048,
        "compressed-opaque.bin":b"\xff\xd8\xff"+b"not recompressed"*4096,
        "picture.avif":pack(">I4s4sI4s",20,b"ftyp",b"avif",0,b"mif1")+b"opaque-avif",
        "picture.heic":pack(">I4s4sI4s",20,b"ftyp",b"heic",0,b"mif1")+b"opaque-heic",
        "movie.mov":pack(">I4s4sI4s",20,b"ftyp",b"qt  ",0,b"isom")+b"opaque-movie",
        "compressed.docx":b"PK\x03\x04"+b"compressed-source"*1024,
        "sound.flac":b"fLaC"+b"opaque-sound",
        "wrong-extension.jpg":b"actually plain text\n"*4096,
        "empty.bin":b"",
    }
    for key,body in files.items():(src/key).write_bytes(body)
    archive=work/"cpu.gsa";dest=work/"restored"
    run(cli,"pack",*SELECTION,"--jobs","4",archive,src)
    info=json.loads(run(cli,"info",archive))
    rows={e["path"]:e for e in info["entries"]}
    for name,data in files.items():
        assert rows[name]["sha256"]==sha256(data).hexdigest()
    for name in ("compressed-opaque.bin","picture.avif","picture.heic","movie.mov","compressed.docx","sound.flac"):
        assert rows[name]["kind"]=="CPU-STORE" and rows[name]["stored"]==len(files[name]),rows[name]
    assert rows["large.txt"]["kind"]=="CPU-ZSTD" and rows["large.txt"]["stored"]<len(files["large.txt"])//4
    assert rows["wrong-extension.jpg"]["kind"]=="CPU-ZSTD",rows["wrong-extension.jpg"]
    run(cli,"verify",archive)
    run(cli,"unpack","--jobs","4",archive,dest)
    for name,data in files.items():assert (dest/name).read_bytes()==data
    selected=work/"selected";run(cli,"unpack",archive,selected,"large.txt")
    assert (selected/"large.txt").read_bytes()==files["large.txt"]
    second=work/"serial.gsa";run(cli,"pack",*SELECTION,"--jobs","1",second,src)
    assert second.read_bytes()==archive.read_bytes(),"CPU archive must be deterministic across worker counts"
    # Random single source must not select Zstd with no meaningful savings.
    source=work/"random.bin";source.write_bytes(random.Random(17).randbytes(1<<20))
    randomPack=work/"random.gsa";run(cli,"pack",*SELECTION,randomPack,source)
    row=json.loads(run(cli,"info",randomPack))["entries"][0]
    assert row["kind"]=="CPU-STORE" and row["stored"]==row["size"],row
    # Rehash a damaged Zstd frame and index: its inner content still fails.
    contents=archive.read_bytes();index=len(contents)-48-unpack_from("<Q",contents,len(contents)-48)[0]
    wire=8
    for j in range(unpack_from("<I",contents,index)[0]):
        at=index+4+j*44
        kind,raw,stored=unpack_from("<III",contents,at)
        assert raw<=32<<20
        if kind==5:
            bad=bytearray(contents);bad[wire]^=1
            bad[at+12:at+44]=sha256(bad[wire:wire+stored]).digest()
            bad[-40:-8]=sha256(bad[index:-48]).digest()
            broken=work/"bad.gsa";broken.write_bytes(bad)
            run(cli,"verify",broken,reject=True)
            missing=work/"bad-dest";run(cli,"unpack",broken,missing,reject=True)
            assert not missing.exists()
            break
        wire+=stored
    else:raise AssertionError("No CPU Zstd block found")
    print("GSA CPU-only: split files, exact SHA, compressed signatures stored, no GPU buffers, rollback passed")


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__);p.add_argument("shpack",type=Path)
    p.add_argument("--cpu",action="store_true",help="exercise the CPU backend without a device")
    args=p.parse_args()
    if args.cpu:
        DEVICE, SELECTION = "cpu", ("--backend", "cpu")
    with tempfile.TemporaryDirectory(prefix="mica-cpu-ordinary-") as tmp:check(args.shpack.resolve(),Path(tmp))
