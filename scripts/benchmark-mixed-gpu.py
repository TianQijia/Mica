#!/usr/bin/env python3
"""Reproducible cross-device GSA benchmark: actual QOI PNG pixels + mixed docs.
No download; requires local official QOI tar and Pillow only to decode PNG.
Corpus files are deterministic binary writers; compare manifest SHA before
cross-device performance. Synthetic docs/opaque fixtures are coverage, not
evidence of realistic compression ratios. No warm cache flushing.
"""
import argparse
from collections import Counter
from hashlib import sha256, shake_256
from io import BytesIO
import json
import os
from pathlib import Path
import platform
import re
from statistics import median
from struct import pack
import subprocess
import sys
import tarfile
from tempfile import TemporaryFile, TemporaryDirectory
from time import perf_counter
from zipfile import ZipFile, ZipInfo, ZIP_STORED

from PIL import Image, __version__ as pillow_version
from benchmark_qoi import select, windows_peak
sys.path.insert(0, str(Path(__file__).resolve().parents[1]/"tests/cuda"))
from test_common_sources import FIXTURES
from backend import DEVICE, PACK, BUDGET

MIB=1<<20
SCHEMA="mica-mixed-qoi-v1"


def digest(path):
    h=sha256()
    with path.open("rb") as stream:
        for block in iter(lambda:stream.read(MIB),b""):h.update(block)
    return h.hexdigest()


def manifest(root):
    return {p.relative_to(root).as_posix():(p.stat().st_size,digest(p))
            for p in sorted(root.rglob("*")) if p.is_file()}


def manifest_bytes(files):
    return "".join(f"{name}\t{size}\t{hash_}\n" for name,(size,hash_) in sorted(files.items())).encode("utf8")


def classic(width,height,c,pixels,be,index):
    e=">" if be else "<"
    rows=32
    strips=[pixels[i*width*c:min(height,i+rows)*width*c] for i in range(0,height,rows)]
    tags={}
    def field(tag,t,values):
        if isinstance(values,bytes):data=values;n=len(values)
        else:data=pack(e+("H" if t==3 else "I")*len(values),*values);n=len(values)
        tags[tag]=(t,n,data)
    field(256,4,[width]);field(257,4,[height]);field(258,3,[8]*c)
    field(259,3,[1]);field(262,3,[1 if c==1 else 2])
    field(270,2,b"Mica mixed QOI source\0");field(273,4,[0]*len(strips))
    field(274,3,[1]);field(277,3,[c]);field(278,4,[rows])
    field(279,4,[len(s) for s in strips]);field(284,3,[1])
    if c==4:field(338,3,[2])
    header=bytearray((b"MM" if be else b"II")+pack(e+"HIH",42,8,len(tags)))
    header.extend(bytes(len(tags)*12+4))
    payload=bytearray();offsets=[]
    # IFD arrays are allocated before raster; offset table patched afterwards.
    values={}
    for j,(tag,(t,n,data)) in enumerate(sorted(tags.items())):
        pos=10+j*12
        header[pos:pos+8]=pack(e+"HHI",tag,t,n)
        if len(data)<=4:
            header[pos+8:pos+8+len(data)]=data;values[tag]=pos+8
        else:
            if (len(header)+len(payload))&1:payload.append(0)
            off=len(header)+len(payload);values[tag]=off
            header[pos+8:pos+12]=pack(e+"I",off);payload.extend(data)
    data=header+payload
    offsets=[0]*len(strips)
    for i in reversed(range(len(strips))):
        if len(data)&1:data.append(0xa7)
        offsets[i]=len(data);data.extend(strips[i]);data.extend(b"\x11\x43\x91")
    position=values[273];data[position:position+4*len(strips)]=pack(e+"I"*len(strips),*offsets)
    data.extend(b"Mica TIFF tail"+bytes([index]))
    return data


def bmp(w,h,c,pixels,index):
    # Pillow's native channel swap only, not a BMP file writer.
    converted=Image.frombytes("RGB" if c==3 else "RGBA",(w,h),pixels)
    bgr=converted.tobytes("raw","BGR" if c==3 else "BGRA")
    stride=(w*c+3)&~3;top=index%3==0
    data=bytearray()
    for y in range(h):
        row=y if top else h-1-y
        data.extend(bgr[row*w*c:(row+1)*w*c])
        data.extend(bytes((index+y+j)&255 for j in range(stride-w*c)))
    tail=b"Mica BMP tail"+bytes([index])
    return (pack("<2sIHHI",b"BM",62+len(data)+len(tail),0,0,62)
            +pack("<IiiHHIIiiII",40,w,-h if top else h,1,c*8,0,len(data),2835,2835,0,0)
            +b"MicaBMP!"+data+tail)


def generate(tar_path,root,count):
    root.mkdir()
    for d in ("png","tiff","bmp","docs","media"): (root/d).mkdir()
    sources=[]
    with tarfile.open(tar_path,"r:*") as tar:
        selected=select(tar,None,True)
        if len(selected)!=2843:raise ValueError(f"Expected official 2843 eligible QOI PNGs, got {len(selected)}")
        candidates=[]
        for group,name,member in selected:
            with tar.extractfile(member) as f:
                header=f.read(24);w,h=__import__("struct").unpack(">II",header[16:24])
            if w*h*4<=24*MIB and w*h>=4096:candidates.append((group,name,member))
        if len(candidates)<count:raise ValueError("insufficient eligible raw images")
        for i in range(count):
            _,name,m=candidates[i*(len(candidates)-1)//(count-1)]
            with tar.extractfile(m) as f:original=f.read()
            with Image.open(BytesIO(original)) as image:
                # Exact RGB/RGBA/gray pixel decode, no resizing or color transforms.
                c=(3,4,1,4)[i%4];mode={1:"L",3:"RGB",4:"RGBA"}[c]
                if c==1:
                    # Explicit integer luma transform independent of Pillow implementation.
                    rgb=image.convert("RGB").tobytes()
                    pixels=bytes((77*rgb[j]+150*rgb[j+1]+29*rgb[j+2]+128)>>8 for j in range(0,len(rgb),3))
                else:pixels=image.convert(mode).tobytes()
                w,h=image.size
                bc=3 if i%2==0 else 4
                bp=image.convert("RGB" if bc==3 else "RGBA").tobytes()
            stem=f"{i:03d}"
            (root/"png"/(stem+".png")).write_bytes(original)
            (root/"tiff"/(stem+".tiff")).write_bytes(classic(w,h,c,pixels,i%2==1,i))
            (root/"bmp"/(stem+".bmp")).write_bytes(bmp(w,h,bc,bp,i))
            sources.append({"qoi_path":name,"png_sha256":sha256(original).hexdigest(),"width":w,"height":h,"tiff_channels":c,"bmp_channels":bc})
    # Binary-stable tiny genuine JPEG and AVIF from existing native suite.
    for name in ("same.JPEG","tiny.avif","same.webp","animated.gif"):
        (root/"media"/name).write_bytes(FIXTURES[name])
    # Legal ZIP with deterministic pseudo-random payload stored once (not zlib-version dependent).
    zi=ZipInfo("opaque.bin",(2026,1,1,0,0,0));zi.create_system=0;zi.compress_type=ZIP_STORED
    with ZipFile(root/"media"/"opaque.zip","w") as z:z.writestr(zi,shake_256(b"Mica mixed ZIP coverage").digest(MIB))
    with (root/"docs"/"records.csv").open("wb") as f:
        f.write(b"id,type,label,value\n")
        for i in range(150000):f.write(f"{i},synthetic,{i%73},{i%151}\n".encode("ascii"))
    (root/"docs"/"notes.txt").write_bytes(b"Mica CPU Zstd synthetic document coverage.\n"*8192)
    print("Corpus generation complete",flush=True)
    return sources


def timed(command,env):
    with TemporaryFile() as stdout,TemporaryFile() as stderr:
        start=perf_counter()
        with subprocess.Popen(command,stdout=stdout,stderr=stderr,env=env) as p:
            if os.name=="nt":
                p.wait();elapsed=perf_counter()-start
                try:peak=windows_peak(p)
                except OSError:peak=None
            else:
                _,status,usage=os.wait4(p.pid,0);elapsed=perf_counter()-start
                p.returncode=os.waitstatus_to_exitcode(status)
                peak=usage.ru_maxrss*(1 if sys.platform=="darwin" else 1024)
        stdout.seek(0);stderr.seek(0)
        out=stdout.read().decode("utf8",errors="replace");err=stderr.read().decode("utf8",errors="replace")
        if p.returncode:raise RuntimeError(f"{command[1]} exited {p.returncode}: {err}")
    stats=[]
    for line in err.splitlines():
        if line.startswith("MICA_MIXED_STATS "):
            label,*fields=line.split()[1:]
            stats.append({"stage":label,**{k:int(v) for k,v in (f.split("=") for f in fields)}})
    buffers=[tuple(map(int,m)) for m in re.findall(r"(?:缓冲峰值|buffer peak)\s+(\d+)\s*/\s*(\d+)\s*B",out+"\n"+err)]
    return {"seconds":elapsed,"host_peak_rss":peak,"device_buffers":buffers,"mixed_stats":stats}


def benchmark(args,root,expected,env):
    if not args.shpack:raise ValueError("--shpack required unless --generate-only")
    cli=str(args.shpack.resolve(strict=True));result={}
    with TemporaryDirectory(prefix="mica-mixed-bench-",dir=root.parent) as tmp:
        tmp=Path(tmp)
        for mode,flags in (("default",[]),("fast",["--fast"])):
            rounds=[]
            for i in range(args.runs):
                archive=tmp/"archive.gsa";restored=tmp/"restored"
                prefix=[cli,"pack",PACK,"--jobs",str(args.jobs)]
                pack_stats=timed([*prefix,*flags,str(archive),str(root)],env)
                info=json.loads(subprocess.check_output([cli,"info",str(archive)],env=env))
                rows={r["path"]:r for r in info["entries"] if r["kind"]!="dir"}
                assert expected=={n:(r["size"],r["sha256"]) for n,r in rows.items()}
                for n,r in rows.items():
                    if n.startswith("media/"):assert r["kind"]=="CPU-STORE",(n,r["kind"])
                    if n.startswith("docs/"):assert r["kind"] in ("CPU-ZSTD","CPU-ZSTD+STORE"),(n,r["kind"])
                assert not any(r["kind"]=="GSC1" for r in rows.values()),"legacy GPU ordinary unexpectedly used"
                verify_stats=timed([cli,"verify","--jobs",str(args.jobs),str(archive)],env)
                unpack_stats=timed([cli,"unpack","--jobs",str(args.jobs),str(archive),str(restored)],env)
                assert manifest(restored)==expected,"exact SHA/path roundtrip mismatch"
                by_type={}
                for n,r in rows.items():
                    by_type.setdefault(n.split("/")[0],Counter())[r["kind"]]+=1
                row={"packed_bytes":archive.stat().st_size,"blocks":info["blocks"],"kind_counts":Counter(r["kind"] for r in rows.values()),"by_type":by_type,"pack":pack_stats,"verify":verify_stats,"unpack":unpack_stats}
                rounds.append(row);print(mode,i+1,json.dumps(row,ensure_ascii=False),flush=True)
                archive.unlink();__import__("shutil").rmtree(restored)
            result[mode]={"rounds":rounds,"median_seconds":{op:median(r[op]["seconds"] for r in rounds) for op in ("pack","verify","unpack")},"median_packed_bytes":median(r["packed_bytes"] for r in rounds)}
    return result


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("qoi_tar",type=Path);p.add_argument("corpus",type=Path)
    p.add_argument("--shpack",type=Path);p.add_argument("--count",choices=(12,16),type=int,default=16)
    p.add_argument("--jobs",type=int,default=4);p.add_argument("--budget-mib",type=int,default=1024)
    p.add_argument("--runs",type=int,default=3);p.add_argument("--generate-only",action="store_true")
    p.add_argument("--reuse",action="store_true");p.add_argument("--expect-manifest");p.add_argument("--out",type=Path)
    a=p.parse_args();root=a.corpus.resolve()
    if min(a.jobs,a.budget_mib,a.runs)<1:p.error("positive jobs, budget and runs required")
    meta=root.with_name(root.name+".source.json");mf=root.with_name(root.name+".manifest.tsv")
    if a.reuse:
        source=json.loads(meta.read_text("utf8"));assert source["schema"]==SCHEMA and source["count"]==a.count
    else:
        source={"schema":SCHEMA,"count":a.count,"sources":generate(a.qoi_tar,root,a.count),"pillow":pillow_version}
        meta.write_text(json.dumps(source,indent=2),"utf8")
    expected=manifest(root);raw=manifest_bytes(expected);hash_=sha256(raw).hexdigest()
    if a.reuse:assert raw==mf.read_bytes(),"existing corpus manifest mismatch"
    else:mf.write_bytes(raw)
    print("Corpus manifest SHA-256:",hash_,"files:",len(expected),"bytes:",sum(v[0] for v in expected.values()),flush=True)
    if a.expect_manifest and a.expect_manifest.lower()!=hash_:raise ValueError("cross-device corpus mismatch; no comparable benchmark")
    result={"schema":SCHEMA,"manifest_sha256":hash_,"input_files":len(expected),"input_bytes":sum(v[0] for v in expected.values()),"source":source,"host":platform.platform(),"python":platform.python_version(),"device":DEVICE,"jobs":a.jobs,"budget_mib":a.budget_mib}
    if not a.generate_only:
        result["results"]=benchmark(a,root,expected,{**os.environ,"MICA_GPU":DEVICE,BUDGET:str(a.budget_mib),"MICA_MIXED_STATS":"1"})
    if a.out:a.out.write_text(json.dumps(result,indent=2),"utf8")
    print(json.dumps(result,indent=2),flush=True)


if __name__=="__main__":main()
