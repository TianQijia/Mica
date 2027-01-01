"""Mac CLI timings for the 13-file manifest only. Launch a fresh process per operation."""
import argparse
from collections import Counter
from hashlib import sha256
import json
import os
from pathlib import Path
from struct import unpack_from
import subprocess
import sys
from tempfile import TemporaryDirectory, TemporaryFile
from time import perf_counter_ns
from PIL import Image

home = Path(__file__).resolve().parent
p = argparse.ArgumentParser(description=__doc__)
p.add_argument("--bin", type=Path, default=home.parent/"build/integrated")
p.add_argument("--input", type=Path, default=home.parent/"fixtures/qoi-13")
p.add_argument("--out", type=Path, default=home/"timing.jsonl")
p.add_argument("--rounds", type=int, default=3)
p.add_argument("--kinds", nargs="+", default=["gsa", "batch-pixel", "gsc", "batch-exact"])
a = p.parse_args()
assert set(a.kinds) <= {"gsa","batch-pixel","gsc","batch-exact"}
manifest = json.loads((home/"manifest.json").read_text())
assert len(manifest) == 13 and len({r["path"] for r in manifest}) == 13
expect = {r["path"]: r["sha256"] for r in manifest}
rows = {r["path"]: r for r in manifest}
variants = [("outer3-inner2",4,"default"),("outer2-inner3",4,"default")]
env = {k:v for k,v in os.environ.items() if not k.startswith(("MICA_", "SHC_", "SHPACK_"))}
env["MICA_GPU"] = "cpu"
env["MICA_MIXED_STATS"]="1"

def sha(file):
    return sha256(file.read_bytes()).hexdigest()

def pixel(file, reference):
    with Image.open(file) as im:
        assert im.size == (reference["width"],reference["height"])
        value=sha256(im.convert("RGBA").tobytes()).hexdigest()
        assert value == reference["pixel_sha256"], (file, value)
        return value

def tree(directory):
    return {f.relative_to(directory).as_posix():sha(f) for f in directory.rglob("*") if f.is_file()}

assert tree(a.input)==expect
for src,r in rows.items(): pixel(a.input/src, r)
for backend in ("outer3-inner2","outer2-inner3"):
    for tool in ("shc","shpack"):
        binary=a.bin/backend/tool
        data=json.loads(subprocess.check_output([binary,"devices"],env=env))
        assert data["selected"]=="cpu"
        if True:assert not any(d["compiled"] for d in data["devices"] if d["backend"]!="cpu")

def timed(cmd):
    with TemporaryFile() as log:
        start=perf_counter_ns()
        with subprocess.Popen(cmd,env=env,stdout=log,stderr=subprocess.STDOUT) as proc:
            _,status,res=os.wait4(proc.pid,0)
            ns=perf_counter_ns()-start
            proc.returncode=os.waitstatus_to_exitcode(status)
        log.seek(0)
        output=log.read().decode(errors="replace").strip()
        if proc.returncode:raise RuntimeError((cmd,proc.returncode,output))
    return {"ns":ns, "rss":res.ru_maxrss*(1 if sys.platform=="darwin" else 1024), "out":output}

def record(kind,backend,jobs,preset,trial,root,tags):
    worker=a.bin/backend/("shpack" if kind=="gsa" else "shc")
    opts=["--backend","cpu","--jobs",str(jobs)]
    flags=[] if preset=="default" else ["--fast"]
    with TemporaryDirectory(dir=home) as temp:
        work=Path(temp)
        pack=[];unpack=[];verify=[];details=[];kinds=Counter()
        expected={tag:expect[tag] for tag in tags}
        if kind=="gsa":
            file=work/"archive.gsa"
            out=work/"out"
            pack.append(timed([worker,"pack",*opts,*flags,file,root]))
            unpack.append(timed([worker,"unpack",*opts,file,out]))
            verify.append(timed([worker,"verify",*opts,file]))
            assert tree(out)==expected
            assert sorted(f.relative_to(out) for f in out.rglob("*") if f.is_dir())==sorted(f.relative_to(root) for f in root.rglob("*") if f.is_dir())
            info=json.loads(subprocess.check_output([worker,"info",file],env=env))
            assert info["format"]=="GSA1"
            assert {e["path"]:e["sha256"] for e in info["entries"] if e["kind"]!="dir"}==expected
            kinds.update(e["kind"] for e in info["entries"] if e["kind"]!="dir")
            details.append({"path":"archive","stored":file.stat().st_size,"sha256":sha(file)})
        else:
            batch=kind.startswith("batch-")
            pixels=kind=="batch-pixel"
            if batch:
                encoded,restored=work/"frames",work/"restored"
                pack.append(timed([worker,"pack","gsc1",*opts,*flags,*(["--pixels"] if pixels else []),"--batch",root,encoded]))
                unpack.append(timed([worker,"unpack",*opts,"--batch",encoded,restored]))
                assert {f.relative_to(restored).as_posix() for f in restored.rglob("*") if f.is_file()}==set(tags)
                assert len(list(encoded.rglob("*.gsc")))==len(tags)
            for index,tag in enumerate(tags):
                if batch:
                    file=encoded/Path(tag).with_suffix(".gsc")
                    out=restored/tag
                else:
                    file,out=work/f"{index}.gsc",work/f"{index}.png"
                    pack.append(timed([worker,"pack","gsc1",*opts,*flags,root/tag,file]))
                    unpack.append(timed([worker,"unpack",*opts,file,out]))
                verify.append(timed([worker,"verify",*opts,file]))
                payload=file.read_bytes()
                assert payload[:4]==b"GSC1"
                if pixels:
                    actual=pixel(out,rows[tag])
                    method="mode"+str(unpack_from("<I",payload,4)[0])
                else:
                    actual=sha(out)
                    assert actual==expected[tag] and payload[:8]==b"GSC1SRC1" and payload[36:68].hex()==actual
                    method={0:"store",1:"GPB1",2:"bytes"}[unpack_from("<I",payload,8)[0]]
                kinds[method]+=1
                details.append({"path":tag,"stored":len(payload),"sha256":sha256(payload).hexdigest(),"restored":actual,"method":method})
        result=dict(kind=kind,backend=backend,jobs=jobs,preset=preset,trial=trial,stored=sum(f["stored"] for f in details),methods=dict(kinds),
                    checked=len(tags),members=details)
        for key,series in [("pack",pack),("unpack",unpack),("verify",verify)]:
            result[key+"_s"]=sum(x["ns"] for x in series)/1e9
            result[key+"_rss"]=max(x["rss"] for x in series)
            result[key]=series
        return result

def key(kind,b,j,m,r):return (kind,b,j,m,r)
already=set()
if a.out.exists():
    for line in a.out.read_text().splitlines():
        x=json.loads(line)
        already.add(key(x["kind"],x["backend"],x["jobs"],x["preset"],x["trial"]))
with a.out.open("a") as raw:
    for kind in a.kinds:
        for trial in range(a.rounds+1):
            shift=trial%len(variants)
            order=variants[shift:]+variants[:shift]
            for backend,jobs,preset in order:
                if key(kind,backend,jobs,preset,trial) in already:continue
                if not trial:
                    tag=next(k for k,v in rows.items() if v["group"]=="icon_64")
                    with TemporaryDirectory(dir=home) as tmp:
                        src=Path(tmp)/tag
                        src.parent.mkdir(parents=True,exist_ok=True)
                        src.write_bytes((a.input/tag).read_bytes())
                        result=record(kind,backend,jobs,preset,trial,Path(tmp),[tag])
                else:
                    result=record(kind,backend,jobs,preset,trial,a.input,list(expect))
                raw.write(json.dumps(result,ensure_ascii=False)+"\n")
                raw.flush()
                if trial:
                    print(kind,trial,backend,jobs,preset,result["stored"],*(round(result[k+"_s"],4) for k in ("pack","unpack","verify")),result["methods"],flush=True)
