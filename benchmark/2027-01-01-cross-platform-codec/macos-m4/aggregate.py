"""Reconcile every measured row and write the six matching-fidelity tables."""
from pathlib import Path
from statistics import median
import csv, json, hashlib
from collections import Counter,defaultdict
root=Path(__file__).resolve().parent
manifest={r["path"]:r for r in json.loads((root/"manifest.json").read_text())}
assert len(manifest)==13
total=sum(r["png_bytes"] for r in manifest.values())
pixels=sum(r["width"]*r["height"] for r in manifest.values())
assert total==13280833 and pixels==13303577

def lines(file):
    return [json.loads(line) for line in (root/file).read_text().splitlines()]
def mb(n):
    return n/1048576
phases=("pack","unpack","verify")
result=[]
cold=lines("per-file/rows.jsonl")
assert len(cold)==91
for r in json.loads((root/"per-file/summary.json").read_text()):
    per=[e for e in cold if e["profile"]==r["profile"]]
    assert len(per)==13 and {x["source"] for x in per}==set(manifest)
    for row in per:
        m=manifest[row["source"]]
        assert row["source_sha256"]==m["sha256"] and row["pixel_sha256"]==m["pixel_sha256"]
    assert sum(x["frame_bytes"] for x in per)==r["frame_bytes"]
    for k in phases:
        assert abs(sum(x[k+"_seconds"] for x in per)-r[k+"_seconds"])<1e-8
        assert max(x[k+"_peak_rss_bytes"] for x in per)==r[k+"_peak_rss_bytes"]
    name=r["profile"]
    backend="metal" if "Metal" in name else "cpu"
    preset="speed" if name.startswith("SPD1") else "default" if "default" in name else "fast"
    jobs=None if preset=="speed" else 1 if backend=="metal" else int(name[-1])
    result.append(dict(kind="per-pixel",backend=backend,jobs=jobs,preset=preset,runs=1,stored=r["frame_bytes"],
        **{k+"_s":r[k+"_seconds"] for k in phases},**{k+"_rss":r[k+"_peak_rss_bytes"] for k in phases}))

groups=defaultdict(list)
raw=lines("timing.jsonl")
assert len(raw)==96
for record in raw:
    if record["trial"]==0:
        assert record["checked"]==1
        continue
    key=tuple(record[x] for x in ["kind","backend","jobs","preset"])
    assert record["checked"]==13 and sum(record["methods"].values())==13
    assert record["stored"]==sum(e["stored"] for e in record["members"])
    if record["kind"]!="gsa":
        assert len(record["members"])==13 and {x["path"] for x in record["members"]}==set(manifest)
        for row in record["members"]:
            m=manifest[row["path"]]
            assert row["restored"]==m["pixel_sha256" if record["kind"]=="batch-pixel" else "sha256"]
    for k in phases:
        n=1 if record["kind"]=="gsa" or (record["kind"].startswith("batch") and k!="verify") else 13
        assert len(record[k])==n
        assert record[k+"_rss"]==max(e["rss"] for e in record[k])
        assert abs(record[k+"_s"]-sum(x["ns"] for x in record[k])/1e9)<1e-8
    groups[key].append(record)
assert len(groups)==24
for (kind,backend,jobs,preset),rows in groups.items():
    assert sorted(r["trial"] for r in rows)==[1,2,3]
    assert len({r["stored"] for r in rows})==1
    assert all(r["methods"]==rows[0]["methods"] for r in rows)
    result.append(dict(kind=kind,backend=backend,jobs=jobs,preset=preset,runs=len(rows),stored=rows[0]["stored"],
        methods=" / ".join(f"{k} × {n}" for k,n in sorted(rows[0]["methods"].items())),
        **{k+"_s":median(r[k+"_s"] for r in rows) for k in phases},
        **{k+"_rss":max(r[k+"_rss"] for r in rows) for k in phases}))
workers=lines("in-process.jsonl")
assert len(workers)==7
for w in workers:
    runs=w["runs"]
    assert runs==3 and len(w["rows"])==13*runs
    assert {e["path"] for e in w["rows"]}==set(manifest)
    for path,meta in manifest.items():
        part=[x for x in w["rows"] if x["path"]==path]
        assert sorted(e["trial"] for e in part)==[1,2,3]
        assert all(e["w"]==meta["width"] and e["h"]==meta["height"] for e in part)
        assert len({e["stored"] for e in part})==1
    for phase in ("encode","decode"):
        assert abs(sum(median(e[phase+"_ns"] for e in w["rows"] if e["path"]==path) for path in manifest)/1e9-w[phase+"_s"])<1e-9
    preset={"speed":"speed","gsc1":"default","gsc1-fast":"fast"}[w["mode"]]
    counts=Counter(x["route"] for x in w["rows"] if x["trial"]==1)
    result.append(dict(kind="memory",backend=w["backend"],jobs=w["jobs"],preset=preset,runs=runs,stored=w["stored"],
        methods=" / ".join(f"{k} × {n}" for k,n in sorted(counts.items())),pack_s=w["encode_s"],unpack_s=w["decode_s"],process_rss=w["peak_rss"]))
assert len(result)==38
sort=["memory","per-pixel","batch-pixel","gsc","batch-exact","gsa"]
order=["speed","default","fast"]
result.sort(key=lambda r:(sort.index(r["kind"]),order.index(r["preset"]),r["backend"],r["jobs"] or 0))
for x in result:
    x.update(input_png_bytes=total,pixels=pixels,ratio_to_png=x["stored"]/total,
             bpp=x["stored"]*8/pixels,pack_MP_s=pixels/x["pack_s"]/1e6,unpack_MP_s=pixels/x["unpack_s"]/1e6)
for kind in sort:
    for preset in order[1:]:
        z=[x for x in result if x["kind"]==kind and x["preset"]==preset and x["backend"]=="cpu"]
        assert len(z)==2 and z[0]["stored"]==z[1]["stored"]
with open(root/"summary.csv","w",newline="") as f:
    cols="kind backend jobs preset runs input_png_bytes pixels stored ratio_to_png bpp pack_s unpack_s verify_s pack_MP_s unpack_MP_s pack_rss unpack_rss verify_rss process_rss methods".split()
    writer=csv.DictWriter(f,cols)
    writer.writeheader()
    writer.writerows(result)
(root/"summary.json").write_text(json.dumps(result,ensure_ascii=False,indent=2)+"\n")
heads={"memory":"同进程像素核心","per-pixel":"逐文件启动 · 像素","batch-pixel":"批量目录 · 像素",
       "gsc":"逐文件启动 · GSC1 原件","batch-exact":"批量目录 · GSC1 原件","gsa":"单个 GSA1 归档 · 全部原件"}
md=[]
for kind in sort:
    md.extend(["## "+heads[kind],""])
    if kind=="memory":
        md.extend(["每张每档预热一次，再测三次，逐图中位数相加。核对直通样本。编解码计时不含载入 PNG、命令启动及额外导出。峰值为整个工作进程的最大 RSS。","",
          "| 后端 | 档位 | 体积 B | 编码 s | 解码 s | 峰值 MiB |","|---|---|---:|---:|---:|---:|"])
    else:
        note={"per-pixel":"逐文件各启动一个进程，含 PNG 读写。每档一轮，由 Dot 计时。Metal 单图使用 --jobs 1。",
              "batch-pixel":"每轮打包和解包各启动一次，含 PNG 读写。verify 栏单独启动 13 次求和。",
              "gsc":"每项均为 13 个独立 CLI 进程的耗时总和。解包按 PNG 原件逐字节核对。",
              "batch-exact":"每轮对目录打包和解包各一次。verify 栏单独启动 13 次求和。",
              "gsa":"每个动作各一次启动。依次检查原件 SHA-256、文件名、目录及相对路径。"}[kind]
        md.extend([note,"","| 后端 | 档位 | 体积 B | 打包 s | 解包 s | verify s | 峰值 MiB（打包／解包／校验）|",
                   "|---|---|---:|---:|---:|---:|---:|"])
    for x in result:
        if x["kind"]!=kind:continue
        name="SPD1 CPU" if x["preset"]=="speed" else "Metal" if x["backend"]=="metal" else "CPU × "+str(x["jobs"])
        start=f'| {name} | {x["preset"]} | {x["stored"]:,} | {x["pack_s"]:.4f} | {x["unpack_s"]:.4f} |'
        if kind=="memory":md.append(start+f' {mb(x["process_rss"]):.1f} |')
        else:md.append(start+f' {x["verify_s"]:.4f} | '+ "／".join(f'{mb(x[k+"_rss"]):.1f}' for k in phases)+" |")
    md.append("")
(root/"tables.md").write_text("\n".join(md),encoding="utf-8")
print("PASS 13 inputs, 91 per-file pixel records, 72 timed + 24 warmup CLI profiles and 273 in-process rows")
print("Wrote",len(result),"summaries")
