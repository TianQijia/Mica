#!/usr/bin/env python3
"""Disk-to-disk verified SPD1/legacy vs SPD2/GSA1 archive benchmarking.
Use the same input directory and record its manifest; run once per real backend.
Pack includes built-in readback verification where the product performs it.
Standalone verify is timed separately; do not sum it into normal pack latency.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shutil
from statistics import median
import subprocess
import tempfile
from time import perf_counter

from benchmark_qoi import environment, windows_peak


def hash_file(p):
    with p.open("rb") as f:
        return hashlib.file_digest(f,"sha256").hexdigest()


def tree(root):
    result={}
    for p in sorted(root.rglob("*")):
        if p.name==".DS_Store":
            continue
        if p.is_symlink():
            raise ValueError("Unsupported symlink in benchmark source")
        n=p.relative_to(root).as_posix()
        result[n]=(p.stat().st_size,hash_file(p)) if p.is_file() else None
    return result


def measured(command,env):
    # Running a dedicated native time executable on POSIX prevents wait4
    # from carrying the Python benchmark parent's pre-exec RSS into every
    # small child measurement. Wall time includes the tiny wrapper startup.
    linux_time=shutil.which("time") if platform.system()=="Linux" else None
    if platform.system()=="Linux" and not linux_time:
        raise RuntimeError("Install GNU time or add it to PATH for isolated child peak RSS")
    with tempfile.TemporaryFile() as out,tempfile.TemporaryFile() as err, tempfile.NamedTemporaryFile() as metrics:
        if linux_time:
            launched=[linux_time,"-f","%M","-o",metrics.name,"--",*command]
            method="GNU time child max RSS"
        elif platform.system()=="Darwin":
            launched=["/usr/bin/time","-l",*command]
            method="BSD time child max RSS"
        else:
            launched=command
            method="Windows child peak working set"
        start=perf_counter()
        with subprocess.Popen(launched,stdout=out,stderr=err,env=env) as process:
            process.wait()
            elapsed=perf_counter()-start
            peak=None
            if os.name=="nt":
                try:peak=windows_peak(process)
                except OSError:pass
        out.seek(0);err.seek(0)
        stdout=out.read().decode("utf-8","replace")
        stderr=err.read().decode("utf-8","replace")
        if process.returncode:
            raise RuntimeError(f"{command[1]} failed {process.returncode}: {stderr}")
        if linux_time:
            metrics.seek(0)
            peak=int(metrics.read().decode("ascii").strip().splitlines()[-1])*1024
        elif platform.system()=="Darwin":
            values=re.findall(r"(\d+)\s+maximum resident set size",stderr)
            if not values:raise RuntimeError("BSD time did not report child maximum resident set size")
            peak=int(values[-1])
    return {"seconds":elapsed,"host_peak_rss_bytes":peak,"memory_method":method,"stdout":stdout,"stderr":stderr}


def bench(cli,source,expected,backend,jobs,profile,runs):
    env={**os.environ,"MICA_GPU":"cpu" if backend=="spd1" else backend}
    legacy=backend=="spd1"
    if legacy and profile=="fast":
        raise ValueError("SPD1 archive comparison uses fixed speed codec and independent mode, not legacy --fast raw path")
    details=[]
    for i in range(runs):
        with tempfile.TemporaryDirectory(prefix="mica-bench-") as d:
            folder=Path(d)
            archive=folder/("out.shpack" if legacy else "out.gsa")
            restored=folder/"out"
            flags=["--cpu","--independent","--codec","speed"] if legacy else ["--backend",backend]
            if profile=="fast":flags.append("--fast")
            pack=measured([str(cli),"pack",*flags,"--jobs",str(jobs),str(archive),str(source)],env)
            with archive.open("rb") as f:
                magic=f.read(8)
            if legacy and magic[:7]!=b"SHPACK1" or not legacy and magic!=b"GSA1\r\n\x1a\n":
                raise AssertionError("Wrong archive format, comparison invalid")
            info=json.loads(subprocess.check_output([cli,"info",archive],env=env))
            verify=measured([str(cli),"verify","--jobs",str(jobs),str(archive)],env)
            unpack=measured([str(cli),"unpack","--jobs",str(jobs),str(archive),str(restored)],env)
            if tree(restored)!=expected:
                raise AssertionError("Restored bytes or paths changed")
            row={"run":i+1,"archive_bytes":archive.stat().st_size,
                 "pack":pack,"verify":verify,"unpack":unpack,
                 "codec_counts":{k:sum((r.get("codec") or r.get("kind"))==k for r in info["entries"])
                                 for k in sorted({r.get("codec") or r.get("kind") or "" for r in info["entries"]})}}
            print(json.dumps({"backend":backend,"jobs":jobs,"profile":profile,**row},ensure_ascii=False),flush=True)
            details.append(row)
    return {"backend":backend,"profile":profile,"jobs":jobs,"runs":details,
            "median_seconds":{op:median(x[op]["seconds"] for x in details) for op in ("pack","verify","unpack")},
            "median_packed_bytes":median(x["archive_bytes"] for x in details),
            "peak_host_rss_bytes":{op:max((x[op]["host_peak_rss_bytes"] or 0 for x in details),default=0) or None
                                   for op in ("pack","verify","unpack")}}


def host_information():
    if platform.system() != "Linux":
        return environment()
    cpu=Path("/proc/cpuinfo").read_text()
    chip=next((line.split(":",1)[1].strip() for line in cpu.splitlines() if line.startswith("model name")),platform.processor())
    memory=Path("/proc/meminfo").read_text().splitlines()[0].split()
    return {"chip":chip,"cores":os.cpu_count(),"memory_bytes":int(memory[1])*1024,
            "kernel":platform.release(),"machine":platform.machine(),
            "wsl": "microsoft" in platform.release().lower()}


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("source",type=Path)
    p.add_argument("--shpack",required=True,type=Path)
    p.add_argument("--backend",choices=("spd1","cpu","metal","cuda"),required=True)
    p.add_argument("--jobs",type=int,choices=range(1,9),required=True)
    p.add_argument("--profile",choices=("default","fast"),default="default")
    p.add_argument("--runs",type=int,default=3)
    p.add_argument("--expect-manifest")
    p.add_argument("--build-flags",required=True,help="exact compiler/configuration flags or build report")
    p.add_argument("--commit",required=True,help="exact tested commit or saved source snapshot identifier")
    p.add_argument("--out",type=Path,required=True)
    a=p.parse_args()
    if a.runs<1:p.error("positive runs required")
    if a.out.exists():p.error("refusing result overwrite")
    expected=tree(a.source.resolve(strict=True))
    raw=json.dumps(expected,ensure_ascii=False,sort_keys=True,separators=(",",":")).encode("utf-8")
    manifest=hashlib.sha256(raw).hexdigest()
    if a.expect_manifest and manifest!=a.expect_manifest:raise ValueError("benchmark source manifest mismatch")
    total=sum(v[0] for v in expected.values() if v is not None)
    cli=a.shpack.resolve(strict=True)
    env={**os.environ,"MICA_GPU":"cpu" if a.backend=="spd1" else a.backend}
    query=subprocess.run([cli,"devices"],env=env,capture_output=True,check=False)
    if query.returncode == 0:
        capabilities=json.loads(query.stdout)
        selected="cpu" if a.backend=="spd1" else a.backend
        if capabilities.get("selected")!=selected:
            raise ValueError(f"Requested {selected} but capability query selected {capabilities}")
    elif a.backend=="spd1":
        # Milestone B Linux legacy binary predates the unified JSON query.
        # Retain its actual old-style device output without guessing a backend.
        legacy_query=subprocess.run([cli,"--gpu-features"],env=env,capture_output=True,check=False)
        capabilities={"legacy_query_exit":legacy_query.returncode,
                      "legacy_gpu_features":legacy_query.stdout.decode("utf-8","replace"),
                      "selection":"legacy --cpu fixed SPD1 codec"}
    else:
        raise RuntimeError("Unified backend capability query required for SPD2 benchmark")
    result={"schema":"mica-cross-archive-bench-v1","commit":a.commit,"build_flags":a.build_flags,
            "host":platform.platform(),"machine":platform.machine(),"processor":platform.processor(),
            "logical_cpu_count":os.cpu_count(),"hardware":host_information(),"binary_sha256":hash_file(cli),
            "devices":capabilities,
            "manifest_sha256":manifest,"input_bytes":total,"files":sum(v is not None for v in expected.values())}
    result.update(bench(cli,a.source.resolve(),expected,a.backend,a.jobs,a.profile,a.runs))
    result["ratio"]=result["median_packed_bytes"]/total if total else None
    a.out.write_text(json.dumps(result,ensure_ascii=False,indent=2)+"\n","utf-8")


if __name__=="__main__":
    main()
