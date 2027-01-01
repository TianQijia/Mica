"""In-process trials using production scripts/benchmarks/image.mm, 13 fixed PNGs only.
A test-only copy of that worker exposes the CPU job count (prepare_worker.py).
Packed raster I/O, SHA checks, histogram calculation and setup are outside the timers.
"""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
from statistics import median
from struct import pack
from subprocess import PIPE, Popen
from tempfile import TemporaryFile
import sys
from PIL import Image
home=Path(__file__).resolve().parent
p=argparse.ArgumentParser(description=__doc__)
p.add_argument("--bin", type=Path, default=home.parent/"build/integrated")
p.add_argument("--input", type=Path, default=home.parent/"fixtures/qoi-13")
p.add_argument("--runs",type=int,default=3)
p.add_argument("--out",type=Path,default=home/"in-process.jsonl")
args=p.parse_args()
manifest=json.loads((home/"manifest.json").read_text())
assert len(manifest)==13
modes=[("cpu",0,"speed"),("cpu-trials",1,"gsc1"),("cpu-trials",4,"gsc1"),("metal",4,"gsc1"),
       ("cpu-trials",4,"gsc1-fast"),("metal",4,"gsc1-fast"),("cpu-trials",1,"gsc1-fast")]
def trial(profile,jobs,mode):
    worker=args.bin/profile/"mica-bench"
    name="metal" if profile=="metal" else "cpu"
    env=dict(os.environ,MICA_GPU=name,MICA_BENCH_JOBS=str(jobs))
    sequence=[]
    with TemporaryFile() as log:
        with Popen([worker,str(args.runs),"1",mode],stdin=PIPE,stdout=PIPE,stderr=log,env=env) as proc:
            for r in manifest:
                path=args.input/r["path"]
                assert sha256(path.read_bytes()).hexdigest()==r["sha256"]
                with Image.open(path,formats=["PNG"]) as im:
                    image=im.convert("RGBA")
                    assert sha256(image.tobytes()).hexdigest()==r["pixel_sha256"]
                    if image.getextrema()[3]==(255,255):image=image.convert("RGB")
                    w,h=image.size
                    c=len(image.mode)
                    proc.stdin.write(pack("<III",w,h,c))
                    proc.stdin.write(image.tobytes())
                    proc.stdin.flush()
                for it in range(1,args.runs+1):
                    line=proc.stdout.readline()
                    if not line:
                        log.seek(0)
                        raise RuntimeError((r["path"],log.read()))
                    data=line.split()
                    assert len(data)==263 and int(data[0])==it and data[1].decode()==mode and int(data[6])==0
                    assert int(data[3])==sum(map(int,data[7:]))
                    sequence.append(dict(trial=it,path=r["path"],w=w,h=h,channels=c,route=data[2].decode(),
                                         stored=int(data[3]),encode_ns=int(data[4]),decode_ns=int(data[5])))
                assert proc.stdout.readline().strip()==b"END"
            proc.stdin.close()
            _,status,stats=os.wait4(proc.pid,0)
            proc.returncode=os.waitstatus_to_exitcode(status)
            if proc.returncode:
                log.seek(0)
                raise RuntimeError((mode,log.read()))
        assert len(sequence)==13*args.runs
        per_round=[sum(x["stored"] for x in sequence if x["trial"]==it) for it in range(1,args.runs+1)]
        assert len(set(per_round))==1
        result=dict(backend=name,jobs=jobs if profile=="cpu-trials" else None,mode=mode,stored=per_round[0],
                    peak_rss=stats.ru_maxrss*(1 if sys.platform=="darwin" else 1024),
                    worker_sha256=sha256(worker.read_bytes()).hexdigest(),runs=args.runs,rows=sequence)
        for phase in ("encode","decode"):
            result[phase+"_s"]=sum(median(x[phase+"_ns"] for x in sequence if x["path"]==r["path"]) for r in manifest)/1e9
        return result
finished=set()
if args.out.exists():
    for line in args.out.read_text().splitlines():
        x=json.loads(line)
        finished.add((x["backend"],x["jobs"],x["mode"]))
with args.out.open("a") as f:
    for kind,jobs,mode in modes:
        if ("metal" if kind=="metal" else "cpu", jobs if kind=="cpu-trials" else None, mode) in finished:continue
        result=trial(kind,jobs,mode)
        print(kind,jobs,mode,result["stored"],result["encode_s"],result["decode_s"],result["peak_rss"],flush=True)
        f.write(json.dumps(result)+"\n")
        f.flush()
