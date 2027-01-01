#!/usr/bin/env python3
"""Lossless PNG pixel benchmark on an explicitly selected local sample.
Per-file mode measures CLI startup + codec + disk I/O (SPD1 vs SPD2).
Optional batch mode measures native GSC1 output jobs (not SPD1 batch).
"""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
from statistics import median
import subprocess
import tempfile

from PIL import Image
# Reuse exact measurement and output accounting from the archive benchmark.
import runpy
helpers=runpy.run_path(str(Path(__file__).with_name("benchmark-cross-platform.py")))
measured=helpers["measured"]
host_information=helpers["host_information"]
hash_file=helpers["hash_file"]


def pixels(path, mode=None):
    with Image.open(path) as im:
        if getattr(im,"is_animated",False):
            raise ValueError("Animated input is not an eligible still image")
        # Match the explicit RGB(A) output baseline. Palette PNG transparency
        # must become straight RGBA, including hidden RGB under alpha zero.
        if mode is None:
            mode="RGBA"  # same normalized four-channel manifest as benchmark_qoi.py
        return im.size, mode, sha256(im.convert(mode).tobytes()).hexdigest()


def summary(records):
    return {"seconds":sum(r["seconds"] for r in records),
            "host_peak_rss_bytes":max((r["host_peak_rss_bytes"] or 0 for r in records),default=0) or None,
            "memory_method":records[0]["memory_method"] if records else None}


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("source",type=Path)
    p.add_argument("--shc",required=True,type=Path)
    p.add_argument("--backend",choices=("spd1","cpu","metal","cuda"),required=True)
    p.add_argument("--profile",choices=("default","fast"),default="default")
    p.add_argument("--image-jobs",type=int,choices=range(1,9),default=1,
                   help="per-image SPD2 codec workers (ignored only for fixed legacy SPD1)")
    p.add_argument("--batch-jobs",type=int,choices=range(1,9),
                   help="GSC1 only: pack/unpack whole directory in one CLI process")
    p.add_argument("--runs",type=int,default=3)
    p.add_argument("--commit",required=True)
    p.add_argument("--build-flags",required=True)
    p.add_argument("--out",type=Path,required=True)
    a=p.parse_args()
    if a.runs<1 or a.out.exists():p.error("positive runs and new output required")
    if a.backend=="spd1" and (a.profile!="default" or a.batch_jobs or a.image_jobs!=1):
        p.error("SPD1 is fixed per-file legacy speed mode")
    if a.batch_jobs and a.image_jobs!=1:
        p.error("choose per-image workers or batch workers, not both")
    root=a.source.resolve(strict=True); cli=a.shc.resolve(strict=True)
    files=sorted(p for p in root.rglob("*.png") if p.is_file() and not p.is_symlink())
    if not files:raise ValueError("No eligible PNGs")
    expected={p.relative_to(root).as_posix():{"bytes":p.stat().st_size,"sha256":hash_file(p),"pixels":pixels(p)} for p in files}
    manifest=sha256(json.dumps(expected,ensure_ascii=False,sort_keys=True,separators=(",",":")).encode()).hexdigest()
    env={**os.environ,"MICA_GPU":"cpu" if a.backend=="spd1" else a.backend}
    query=subprocess.run([cli,"devices"],env=env,capture_output=True)
    if query.returncode==0:
        devices=json.loads(query.stdout)
        assert devices["selected"]==("cpu" if a.backend=="spd1" else a.backend),devices
    elif a.backend=="spd1":
        devices={"legacy":True,"selection":"fixed speed CPU codec"}
    else:raise RuntimeError("Unified device query required for SPD2")
    rows=[]
    for i in range(a.runs):
        with tempfile.TemporaryDirectory(prefix="mica-pixel-bench-") as d:
            work=Path(d); frames=work/"packed"; restored=work/"restored"
            mode="speed" if a.backend=="spd1" else "gsc1"
            ext=".shc" if a.backend=="spd1" else ".gsc"
            flags=[] if a.backend=="spd1" else ["--backend",a.backend,"--pixels"]
            if a.profile=="fast":flags.append("--fast")
            pack_log=[];verify_log=[];unpack_log=[]
            if a.batch_jobs:
                pack_log.append(measured([str(cli),"pack",mode,*flags,"--batch","--jobs",str(a.batch_jobs),str(root),str(frames)],env))
                for f in sorted(frames.rglob("*.gsc")):
                    verify_log.append(measured([str(cli),"verify","--jobs",str(a.batch_jobs),str(f)],env))
                unpack_log.append(measured([str(cli),"unpack","--batch","--jobs",str(a.batch_jobs),str(frames),str(restored)],env))
            else:
                for f in files:
                    name=f.relative_to(root)
                    packet=(frames/name).with_suffix(ext)
                    target=restored/name
                    packet.parent.mkdir(parents=True,exist_ok=True)
                    target.parent.mkdir(parents=True,exist_ok=True)
                    worker_flags=[] if a.backend=="spd1" else ["--jobs",str(a.image_jobs)]
                    pack_log.append(measured([str(cli),"pack",mode,*flags,*worker_flags,str(f),str(packet)],env))
                    verify_log.append(measured([str(cli),"verify",*worker_flags,str(packet)],env))
                    unpack_log.append(measured([str(cli),"unpack",*worker_flags,str(packet),str(target)],env))
            actual={p.relative_to(restored).as_posix() for p in restored.rglob("*.png")}
            assert actual==set(expected),(actual,set(expected))
            for name,entry in expected.items():
                assert pixels(restored/name,entry["pixels"][1])==entry["pixels"],name
            packets=list(frames.rglob("*"+ext))
            assert len(packets)==len(files)
            if a.backend=="spd1":
                assert all(b"SPD1" in p.read_bytes()[:64] for p in packets),"unexpected legacy codec"
            else:
                assert all(p.read_bytes()[:4]==b"GSC1" for p in packets)
            row={"run":i+1,"packed_bytes":sum(p.stat().st_size for p in packets),
                 "pack":summary(pack_log),"verify":summary(verify_log),"unpack":summary(unpack_log)}
            print(json.dumps(row),flush=True);rows.append(row)
    result={"schema":"mica-cross-pixel-bench-v1","manifest_sha256":manifest,
            "commit":a.commit,"build_flags":a.build_flags,"binary_sha256":hash_file(cli),
            "hardware":host_information(),"devices":devices,"backend":a.backend,"profile":a.profile,
            "batch_jobs":a.batch_jobs,"image_jobs":None if a.backend=="spd1" or a.batch_jobs else a.image_jobs,"files":len(files),"input_bytes":sum(v["bytes"] for v in expected.values()),
            "runs":rows,"median_packed_bytes":median(r["packed_bytes"] for r in rows),
            "median_seconds":{op:median(r[op]["seconds"] for r in rows) for op in ("pack","verify","unpack")},
            "peak_host_rss_bytes":{op:max(r[op]["host_peak_rss_bytes"] or 0 for r in rows) or None for op in ("pack","verify","unpack")}}
    a.out.write_text(json.dumps(result,ensure_ascii=False,indent=2)+"\n","utf-8")


if __name__=="__main__":
    main()
