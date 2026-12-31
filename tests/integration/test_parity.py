"""Cross-tool acceptance, RGBA round trips, exact restoration and progress."""
import hashlib, json, os, struct, subprocess as sp, tempfile
from pathlib import Path
from PIL import Image, features
from test_convert import build, system_formats

ROOT=Path(__file__).resolve().parents[2]
PACK=Path(os.environ.get("SHPACK_CLI", ROOT/"build/macos/archive/shpack")).resolve()
SHC=Path(os.environ.get("SHC_CLI", ROOT/"src/frontends/macos/cli/shc")).resolve()

def call(*args,success=True,meter=False,progress=None):
    meter=meter or progress is not None
    p=sp.run(args,capture_output=True,env={**os.environ,'SHPACK_PROGRESS':str(int(meter))})
    assert (p.returncode==0)==success and p.returncode>=0, (args,p.returncode,p.stderr.decode()[-800:])
    if meter:
        events=[line.split('\t') for line in p.stderr.decode().splitlines() if line.startswith("SHP_PROGRESS\t")]
        assert events and all(len(v)==6 for v in events), events
        values=[int(e[1]) for e in events]
        assert values[0]==0 and values==sorted(values)
        assert all(0<=int(e[2])<=int(e[3]) for e in events)
        if success:
            assert values[-1]==100 and events[-1][2]==events[-1][3]
        else:
            assert 100 not in values
        if progress is not None:
            progress.extend(events)
    return p.stdout

def check_trial_progress(tmp):
    # A short single-file job must expose the actual codec trial even if
    # all of its events fit inside one progress throttling interval.
    src=tmp/'测试 图片.bmp'
    archive=tmp/'single.shpack'
    Image.new('RGB',(97,67),(71,97,101)).save(src)
    events=[]
    call(PACK,'pack','--cpu','--force-shc','--codec','speed',archive,src,progress=events)
    assert any(e[2:4]==['0','1'] and '试压' in e[4] and 'SPD1' in e[4] and e[5]==src.name
               for e in events),events
    entry,=json.loads(call(PACK,'info',archive))['entries']
    assert entry['path']==src.name and entry['codec']=='SPD1'
    out=tmp/'single-out'
    call(PACK,'unpack',archive,out,meter=True)
    assert (out/src.name).read_bytes()==src.read_bytes()

def sample(root):
    w,h=97,67
    buf=bytes(c&255 for y in range(h) for x in range(w) for c in (x*11+17,y*3+1,7*(y^x),x%4*85))
    a=Image.frombytes("RGBA",(w,h),buf)
    rgb=a.convert('RGB')
    rgb.save(root/'photo.PNG')
    a.save(root/'hidden.png')
    rgb.convert('L').save(root/'gray.png')
    pal=rgb.quantize(colors=64)
    pal.save(root/'indexed.png',transparency=0)
    rgb.save(root/'photo.bmp')
    rgb.save(root/'photo.tif')
    a.save(root/'alpha.TIFF',compression='tiff_lzw')
    pal.save(root/'photo.gif')
    rgb.save(root/'ordinary.webp',quality=81)
    a.save(root/'hidden.WEBP',lossless=True,exact=True)
    for n,ext in enumerate(['jpg','jpeg','jpe','jfif']):
        exif=Image.Exif();exif[274]=6
        rgb.save(root/f'photo.{ext}',format='JPEG',quality=80+n,exif=exif)
    rgb.save(root/'progressive.JPEG',format='JPEG',quality=95,progressive=True)
    for path in system_formats(root/'photo.PNG'):
        if path.suffix == '.heic':
            (root/'alias.heif').write_bytes(path.read_bytes())
    invalid={'animated.gif','animated.webp','animated.png','multi.tiff','high.png','not-a-photo.jpg'}
    for name in sorted(invalid):
        if name.startswith('animated') or name.startswith('multi'):
            rgb.save(root/name,save_all=True,append_images=[Image.new('RGB',(w,h),'red')])
        elif name=='high.png':Image.new('I;16',(w,h)).save(root/name)
        else:(root/name).write_bytes(b'damaged jpeg')

    # A local frame alone does not represent its full GIF logical canvas.
    partial=bytearray((root/'photo.gif').read_bytes())
    struct.pack_into('<HH',partial,6,w+1,h+1)
    (root/'partial.gif').write_bytes(partial)
    invalid.add('partial.gif')
    # Both ImageIO and WIC may return just the ordinary color frame when
    # an auxiliary decoder is missing. Use Pillow's AVIF writer on macOS
    # so CI covers this case without a third-party HEIC plug-in.
    alpha_formats = []
    if os.name=='nt':
        if os.environ.get('MICA_TEST_WIC_EXTENSIONS')=='1':
            alpha_formats = ['avif','heic']
    elif features.check('avif'):
        alpha_formats = ['avif']
    for ext in alpha_formats:
        path=root/('alpha.'+ext)
        a.save(path)
        data=path.read_bytes()
        assert b'auxC' in data and b'auxl' in data
        if ext=='heic':
            (root/'alpha.heif').write_bytes(data)
        # Unknown auxiliary and premultiplied data must stay byte-exact
        # in an archive, without becoming a silently opaque SHC image.
        for label,old,new in [('unknown',b'urn:mpeg:',b'urn:other'),('premultiplied',b'auxl',b'prem')]:
            bad=root/f'{label}.{ext}'
            assert old in data and len(old)==len(new)
            bad.write_bytes(data.replace(old,new,1))
            invalid.add(bad.name)
        # Keep the primary image and alpha metadata intact but mark
        # the auxiliary item codec as unavailable. Reading just the
        # BGR frame would appear successful and lose transparency.
        codec=b'av01' if ext=='avif' else b'hvc1'
        start,end=data.index(b'iinf'),data.index(b'iprp')
        assert data.count(codec,start,end)==2
        pos=data.rindex(codec,start,end)
        bad=root/('missing-alpha.'+ext)
        bad.write_bytes(data[:pos]+b'zzzz'+data[pos+4:])
        invalid.add(bad.name)

    # Exercise the bare codestream and the JPEG XL container using known pixels.
    jxl=Path(os.environ.get('MICA_JXL_DIR',ROOT/'build/jxl'))
    encoder=os.environ.get('MICA_JXL_FIXTURE')
    if not encoder:
        encoder=root.parent/'write-jxl'
        call('clang++','-std=c++17','-O2','-Wall','-Wextra','-Werror','-DJXL_STATIC_DEFINE',
             '-DJXL_THREADS_STATIC_DEFINE','-DJXL_CMS_STATIC_DEFINE',f'-I{jxl}/include',
             ROOT/'tests/integration/jxl_fixture.cpp',jxl/'libmica-jxl.a','-o',encoder)
    for mode,name,raw in [('rgb','opaque.jxl',rgb.tobytes()), ('rgba','hidden.JXL',buf),
                          ('animated','animated.jxl',rgb.tobytes()+Image.new('RGB',(w,h),'red').tobytes()),
                          ('gray16','high.jxl',b'\x34\x12'*(w*h))]:
        (root/name).write_bytes(sp.check_output([encoder,str(w),str(h),mode],input=raw))
    (root/'broken.jxl').write_bytes((root/'opaque.jxl').read_bytes()[:32])
    (root/'broken.webp').write_bytes((root/'hidden.WEBP').read_bytes()[:32])
    invalid.update({'animated.jxl','high.jxl','broken.jxl','broken.webp'})
    return invalid

def digest(folder):
    return {f.relative_to(folder).as_posix():hashlib.sha256(f.read_bytes()).hexdigest() for f in folder.rglob('*') if f.is_file()}

def run(tmp):
    check_trial_progress(tmp)
    before=tmp/'原图';before.mkdir()
    invalid=sample(before)
    lookup=build(tmp/'read-image')
    supported=call(PACK,'--formats').split()
    assert supported==call(SHC,'--formats').split()
    exts=set()
    images=sorted(before.iterdir())
    for n,p in enumerate(images):
        archive=tmp/(str(n)+'.shc')
        if p.name in invalid:
            call(SHC,'pack',p,archive,success=False)
            assert not archive.exists()
            continue
        exts.add(p.suffix[1:].lower().encode())
        call(SHC,'pack',p,archive)
        call(SHC,'verify',archive)
        target=tmp/(str(n)+'.png')
        call(SHC,'unpack',archive,target)
        sizes,rgba=call(lookup,'pixels',p).split(b'\n',1)
        with Image.open(target) as restored:
            assert restored.size==tuple(map(int,sizes.split())),p
            assert restored.convert('RGBA').tobytes()==rgba,p
        if p.name in ('hidden.png','hidden.WEBP','hidden.JXL'):
            assert archive.read_bytes()[:4]==b'SRA1'
            assert Image.open(before/'hidden.png').convert('RGBA').tobytes()==rgba,p
        if p.name in ('alpha.heic','alpha.heif','alpha.avif'):
            assert archive.read_bytes()[:4]==b'SRA1'
            with Image.open(p) as source:
                assert rgba[3::4]==source.convert('RGBA').getchannel('A').tobytes(),p
        if p.name=='opaque.jxl':
            assert Image.open(before/'photo.PNG').convert('RGBA').tobytes()==rgba,p
    optional=set()
    if os.name=='nt' and os.environ.get('MICA_TEST_WIC_EXTENSIONS')!='1':
        optional={b'heic', b'heif', b'avif'}
        print('Skipping optional WIC codecs. Set MICA_TEST_WIC_EXTENSIONS=1 to include them.')
    assert exts|optional==set(supported),(exts,supported)
    (before/'说明.md').write_text('![测试](./photo.PNG)\n')
    (before/'子目录').mkdir()
    (before/'子目录/empty.dat').touch()
    (before/'子目录/深层').mkdir()
    (before/'.hidden').write_bytes(b'keep hidden files')
    (before/'子目录/深层/.DS_Store.backup').write_bytes(b'keep similar names')
    (before/'其他').mkdir()
    (before/'文件夹/.DS_Store').mkdir(parents=True)
    (before/'文件夹/.DS_Store/data').write_bytes(b'keep actual directories')
    ref=digest(before)
    for parent in (before,before/'子目录',before/'子目录/深层'):
        (parent/'.DS_Store').write_bytes(parent.name.encode())
    (before/'其他/.Ds_StOrE').write_bytes(b'case insensitive')
    untouched=digest(before)
    assert len(untouched)==len(ref)+4
    conflict=tmp/'conflict.shpack'
    for flags in (('--fast','--force-shc'),('--fast','--max'),('--max','--force-shc'),
                  ('--jobs','0'),('--jobs','9'),('--budget','60'),
                  ('--max','--budget','0'),('--max','--budget','86401'),
                  ('--max','--budget','2s')):
        call(PACK,'pack',*flags,conflict,before,success=False)
        assert not conflict.exists()
    modes={'default':[], 'cpu':['--cpu','--jobs','1'], 'force':['--force-shc'],
           'fast':['--fast'], 'max':['--max','--budget','60','--jobs','8']}
    for mode,flags in modes.items():
        archive=tmp/(mode+'.shpack')
        call(PACK,'pack',*flags,archive,before,meter=True)
        info=json.loads(call(PACK,'info',archive))
        rows={e['path']:e for e in info['entries']}
        assert {f:e['sha256'] for f,e in rows.items() if e['kind']!='dir'}==ref
        assert info['original']==sum((before/name).stat().st_size for name in ref)
        if mode!='force':
            assert all(e['stored']<=e['size'] for e in rows.values()),mode
        if mode in ('default','cpu'):
            for name in ('ordinary.webp','hidden.WEBP'):
                assert rows[name]['kind'] in ('store','zstd'),rows[name]
        for p in images:
            kind=rows[p.name]['kind']
            if mode=='fast' or p.name in invalid:
                assert kind in ('zstd','store','alias'), (p,kind)
            elif mode=='force':
                assert kind.startswith('SHC-') or kind in ('layers','tiles','alias'), (p,kind)
            assert rows[p.name]['sha256']==ref[p.name]
        if mode=='default':
            for f,e in rows.items():print(f,e['kind'])
        jobs=['--jobs','8'] if mode=='max' else []
        call(PACK,'verify',*jobs,archive,meter=True)
        out=tmp/(mode+'-out')
        call(PACK,'unpack',*jobs,archive,out,meter=True)
        assert digest(out)==ref and digest(before)==untouched
        one=tmp/(mode+'-only')
        call(PACK,'unpack',archive,one,'photo.jpg',meter=True)
        assert digest(one)=={'photo.jpg':ref['photo.jpg']}
        call(PACK,'unpack',archive,one,success=False,meter=True)
        call(PACK,'unpack',archive,tmp/'missing','absent',success=False,meter=True)
        broken=bytearray(archive.read_bytes());broken[10]^=1
        archive.write_bytes(broken)
        call(PACK,'verify',archive,meter=True,success=False)
    print('PASS',len(exts),'extensions,',len(images)-len(invalid),'static images,',len(invalid),'exceptions,',len(modes),'configurations; hidden files, size guard, SHA-256, RGBA, progress and cleanup OK')

if __name__=='__main__':
    with tempfile.TemporaryDirectory(prefix='shp-parity-') as wd:run(Path(wd))
