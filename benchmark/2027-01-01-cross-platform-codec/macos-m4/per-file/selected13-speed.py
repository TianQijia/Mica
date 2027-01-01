#!/usr/bin/env python3
"""Small fixed Mica comparison; no full-corpus run. Prefix per-file cold-launch timing, warm each profile one tiny PNG."""
import os, sys, json, hashlib, random, subprocess, time, tempfile, pathlib, statistics
from PIL import Image
D=pathlib.Path('/Volumes/edoc/codespace/Mica-CrossPlatform-CPU-State')
ROOT=D/'fixtures/qoi-13'
METADATA=json.loads((D/'fixtures/manifest13.json').read_text())
OUT=D/'benchmark-assistant'
CPU=D/'build/integrated/cpu/shc'
METAL=D/'build/integrated/metal/shc'
PROFILES=[
    ('SPD1-speed',CPU,'legacy','speed',1),
    ('SPD2-CPU-default-1',CPU,'cpu','default',1),
    ('SPD2-CPU-default-4',CPU,'cpu','default',4),
    ('SPD2-Metal-default',METAL,'metal','default',1),
    ('SPD2-CPU-fast-1',CPU,'cpu','fast',1),
    ('SPD2-CPU-fast-4',CPU,'cpu','fast',4),
    ('SPD2-Metal-fast',METAL,'metal','fast',1),
]
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def timed(cmd, env):
    with tempfile.TemporaryFile() as log, tempfile.TemporaryFile() as err:
        start=time.perf_counter()
        with subprocess.Popen(list(map(str,cmd)),stdout=log,stderr=err,env=env) as p:
            _,status,u=os.wait4(p.pid,0)
            seconds=time.perf_counter()-start
            p.returncode=os.waitstatus_to_exitcode(status)
        log.seek(0); err.seek(0)
        text=log.read().decode(errors='replace'); errors=err.read().decode(errors='replace')
        if p.returncode: raise RuntimeError(f'{cmd}: {p.returncode} {text} {errors}')
        return seconds,u.ru_maxrss,text
def trial(profile,row,warm=False):
    name,shc,backend,preset,jobs=profile
    src=ROOT/row['path']
    env={**os.environ,'MICA_GPU':'cpu' if backend=='legacy' else backend}
    with tempfile.TemporaryDirectory(dir=OUT) as scratch:
        work=pathlib.Path(scratch)
        packed=work/('out.shc' if backend=='legacy' else 'out.gsc'); restored=work/'out.png'
        flags=[] if backend=='legacy' else ['--backend',backend,'--jobs',str(jobs)]
        pack=[shc,'pack','speed'] if backend=='legacy' else [shc,'pack','gsc1','--pixels',*flags,*(['--fast'] if preset=='fast' else [])]
        pack_s, pack_rss, pack_log=timed([*pack,src,packed],env)
        unpack_s, unpack_rss, unpack_log=timed([shc,'unpack',*flags,packed,restored],env)
        verify_s, verify_rss, verify_log=timed([shc,'verify',*flags,packed],env)
        with Image.open(restored,formats=['PNG']) as im:
            rgba=im.convert('RGBA').tobytes()
            assert im.size==(int(row['width']),int(row['height'])),(name,row['path'],'dimensions',im.size)
        actual=hashlib.sha256(rgba).hexdigest()
        assert actual==row['pixel_sha256'],(name,row['path'],'pixel mismatch',actual,row['pixel_sha256'])
        h=packed.open('rb').read(24); fmt=h[16:20] if h[:4]==b'SRA1' else h[:4]
        v={'profile':name,'source':row['path'],'source_sha256':row['sha256'],'pixel_sha256':actual,
           'input_bytes':int(row['png_bytes']),'frame_bytes':packed.stat().st_size,
           'format':fmt.decode('ascii'),'pack_seconds':pack_s,'unpack_seconds':unpack_s,'verify_seconds':verify_s,
           'pack_peak_rss_bytes':pack_rss,'unpack_peak_rss_bytes':unpack_rss,'verify_peak_rss_bytes':verify_rss}
        if not warm:return v
def main():
    OUT.mkdir(exist_ok=False)
    for row in METADATA:
        src=ROOT/row['path']
        assert src.stat().st_size==int(row['png_bytes']) and sha(src)==row['sha256']
        with Image.open(src,formats=['PNG']) as im:
            assert hashlib.sha256(im.convert('RGBA').tobytes()).hexdigest()==row['pixel_sha256']
    meta={'executables':{str(p):sha(p) for p in (CPU,METAL)},'source_count':13,
          'source_bytes':sum(int(x['png_bytes']) for x in METADATA),
          'sample_scope':'13 selected PNG only; one warmup per profile on smallest image; one measured run incl process startup and disk, pack includes built-in validation; separate verify, pixel SHA independently checked. Sequential profile order rotated by file. No full QOI.',
          'start':time.strftime('%Y-%m-%dT%H:%M:%S%z'),'python':sys.version}
    (OUT/'meta.json').write_text(json.dumps(meta,indent=2))
    warm=min(METADATA,key=lambda x:int(x['png_bytes']))
    for p in PROFILES:
        trial(p,warm,True);print('warmup',p[0],flush=True)
    rows=[]
    with (OUT/'rows.jsonl').open('w') as f:
        for i,row in enumerate(METADATA):
            order=PROFILES[i%len(PROFILES):]+PROFILES[:i%len(PROFILES)]
            for p in order:
                v=trial(p,row)
                rows.append(v);f.write(json.dumps(v)+'\n');f.flush()
            print('verified',i+1,row['path'],flush=True)
    overview=[]
    for p in PROFILES:
        a=[v for v in rows if v['profile']==p[0]]
        s={'profile':p[0],'files':len(a)}
        for k in ('input_bytes','frame_bytes','pack_seconds','unpack_seconds','verify_seconds'):s[k]=sum(x[k] for x in a)
        for k in ('pack_peak_rss_bytes','unpack_peak_rss_bytes','verify_peak_rss_bytes'):s[k]=max(x[k] for x in a)
        overview.append(s)
    (OUT/'summary.json').write_text(json.dumps(overview,indent=2))
    print(json.dumps(overview,indent=2),flush=True)
if __name__=='__main__':main()
