"""Native GSC1/GSA1 TIFF exact reconstruction, both presets, no extra dependencies."""
import argparse
from base64 import b64decode
from hashlib import sha256
from io import BytesIO
import json
import os
import random
import subprocess
from pathlib import Path
from struct import pack, pack_into, unpack_from
import tempfile
from zipfile import ZipFile, ZIP_DEFLATED
from zlib import decompress

from backend import DEVICE, PACK
from test_interop import PRESETS, original_png, raster, run
from test_source_exact import make_bmp

# Small real TIFFs generated once with Pillow; no runtime codec dependency.
OPAQUE = {
    "lzw.tiff":
        "SUkqAFYAAACAAAAP+BQSBwWEQeFQaGQmGwuHRGIROHxWJRaKReNRmORiPRuPx2QSORSWQyeSSiTSmWSuXSqYS2Yy+ZTWaTeZzmbT"
        "qcTufT2gTyhReAgKAAABAwABAAAAEAAAAAEBAwABAAAAEAAAAAIBAwADAAAA1AAAAAMBAwABAAAABQAAAAYBAwABAAAAAgAAABEB"
        "BAABAAAACAAAABUBAwABAAAAAwAAABYBAwABAAAAEAAAABcBBAABAAAATgAAABwBAwABAAAAAQAAAAAAAAAIAAgACAA=",
    "deflate.tiff":
        "SUkqABoAAAB4nGNg+M8wikbRSEUAGeL/AQAKAAABAwABAAAAEAAAAAEBAwABAAAAEAAAAAIBAwADAAAAmAAAAAMBAwABAAAACAAA"
        "AAYBAwABAAAAAgAAABEBBAABAAAACAAAABUBAwABAAAAAwAAABYBAwABAAAAEAAAABcBBAABAAAAEQAAABwBAwABAAAAAQAAAAAA"
        "AAAIAAgACAA=",
    "packbits.tiff":
        "SUkqABgDAAD/AC3/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD//wAt/wAA/wAA/wAA/wAA/wAA"
        "/wAA/wAA/wAA/wAA/wAA/wAA/wAA/wAA/wAA/wAA//8ALf8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8A"
        "AP8AAP//AC3/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD//wAt/wAA/wAA/wAA/wAA/wAA/wAA"
        "/wAA/wAA/wAA/wAA/wAA/wAA/wAA/wAA/wAA//8ALf8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8A"
        "AP//AC3/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD//wAt/wAA/wAA/wAA/wAA/wAA/wAA/wAA"
        "/wAA/wAA/wAA/wAA/wAA/wAA/wAA/wAA//8ALf8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP//"
        "AC3/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD//wAt/wAA/wAA/wAA/wAA/wAA/wAA/wAA/wAA"
        "/wAA/wAA/wAA/wAA/wAA/wAA/wAA//8ALf8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP//AC3/"
        "AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD//wAt/wAA/wAA/wAA/wAA/wAA/wAA/wAA/wAA/wAA"
        "/wAA/wAA/wAA/wAA/wAA/wAA//8ALf8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP//AC3/AAD/"
        "AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/CgAAAQMAAQAAABAAAAABAQMAAQAAABAAAAACAQMAAwAA"
        "AJYDAAADAQMAAQAAAAWAAAAGAQMAAQAAAAIAAAARAQQAAQAAAAgAAAAVAQMAAQAAAAMAAAAWAQMAAQAAABAAAAAXAQQAAQAAABAD"
        "AAAcAQMAAQAAAAEAAAAAAAAACAAIAAgA",
    "multipage.tiff":
        "SUkqAAgAAAAKAAABBAABAAAAEAAAAAEBBAABAAAAEAAAAAIBAwADAAAAhgAAAAMBAwABAAAAAQAAAAYBAwABAAAAAgAAABEBBAAB"
        "AAAAjAAAABUBAwABAAAAAwAAABYBBAABAAAAEAAAABcBBAABAAAAAAMAABwBAwABAAAAAQAAAJgDAAAIAAgACAAAAP8AAP8AAP8A"
        "AP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8A"
        "AP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8A"
        "AP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8A"
        "AP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8A"
        "AP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8A"
        "AP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8A"
        "AP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8A"
        "AP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8A"
        "AP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8A"
        "AP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8AAP8A"
        "AP8AAP8AAP8AAAAASUkqAAgAAAAKAAABBAABAAAAEAAAAAEBBAABAAAAEAAAAAIBAwADAAAAFgQAAAMBAwABAAAAAQAAAAYBAwAB"
        "AAAAAgAAABEBBAABAAAAHAQAABUBAwABAAAAAwAAABYBBAABAAAAEAAAABcBBAABAAAAAAMAABwBAwABAAAAAQAAAAAAAAAIAAgA"
        "CAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/"
        "AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/"
        "AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/"
        "AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/"
        "AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/"
        "AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/"
        "AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/"
        "AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/"
        "AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/"
        "AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/AAD/"
        "AAD/AAD/AAD/AAD/AAD/AAD/AAAAAAAA",
    "16bit.tiff":
        "SUkqAAgAAAAJAAABBAABAAAAEAAAAAEBBAABAAAAEAAAAAIBAwABAAAAEAAAAAMBAwABAAAAAQAAAAYBAwABAAAAAQAAABEBBAAB"
        "AAAAegAAABYBBAABAAAAEAAAABcBBAABAAAAAAIAABwBAwABAAAAAQAAAAAAAABFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0Uj"
        "RSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNF"
        "I0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0Uj"
        "RSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNF"
        "I0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0Uj"
        "RSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNF"
        "I0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0Uj"
        "RSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFI0UjRSNFIw==",
}


def classic(endian, channels, width=257, height=129, rows=17, mode="strip"):
    """Create legal classic TIFF with shuffled uncompressed strips and metadata."""
    p = bytearray(b"II" if endian == "<" else b"MM")
    p.extend(pack(endian + "HI", 42, 8))
    def align():
        if len(p) & 1:
            p.append(0xa7)  # padding is also part of the exact original
    def reserve(n):
        align()
        at = len(p)
        p.extend(bytes(2 + n*12 + 4))
        return at
    def short(tag, x):
        return (tag, 3, 1, pack(endian + "H", x))
    def long(tag, x):
        return (tag, 4, 1, pack(endian + "I", x))
    def shorts(tag, vals):
        return (tag, 3, len(vals), pack(endian + "H"*len(vals), *vals))
    def longs(tag, vals):
        return (tag, 4, len(vals), pack(endian + "I"*len(vals), *vals))
    def raw(tag, type_, data):
        return (tag, type_, len(data), data)
    def rationals(tag, vals):
        return (tag, 5, len(vals), pack(endian + "I"*(2*len(vals)), *(n for pair in vals for n in pair)))
    def write_ifd(at, entries):
        pack_into(endian + "H", p, at, len(entries))
        positions = {}
        for i, (tag, type_, count, value) in enumerate(sorted(entries)):
            field = at+2+12*i
            pack_into(endian + "HHI", p, field, tag, type_, count)
            if len(value) <= 4:
                off = field+8
                p[off:off+len(value)] = value
            else:
                align()
                off = len(p)
                pack_into(endian + "I", p, field+8, off)
                p.extend(value)
            positions[tag] = (field, off)
        return positions
    tile = mode=="tile"
    planar = mode=="planar"
    if tile:
        assert width==16 and height==16
        n=1
    elif planar:
        assert channels==3 and rows==height
        n=channels
    else:
        n=(height+rows-1)//rows
    counts=[width*height*channels] if tile else [width*height]*channels if planar else [
        min(rows,height-i*rows)*width*channels for i in range(n)]
    strip_tag=324 if tile else 273
    count_tag=325 if tile else 279
    entries=[long(256,width),long(257,height),shorts(258,[8]*channels),short(259,1),
             short(262,1 if channels==1 else 2),raw(270,2,b"Mica exact TIFF source\0"),
             longs(strip_tag,[0]*n),short(274,6),short(277,channels),
             longs(count_tag,counts),rationals(282,[(300,1)]),rationals(283,[(300,1)]),
             short(284,2 if planar else 1),short(296,2),raw(305,2,b"Mica synthetic fixture\0"),
             shorts(339,[1]*channels),long(34665,0),long(34853,0)]
    if tile:
        entries += [long(322,width),long(323,height)]
    else:
        entries.append(long(278,rows))
    if channels==4:
        entries.append(short(338,2))
    if channels>=3:
        # Actual small synthetic LCMS-generated profile from the PNG fixture.
        from test_interop import ICC_ZLIB
        entries.append(raw(34675,7,decompress(ICC_ZLIB)))
    main=reserve(len(entries))
    assert main==8
    exif_entries=[raw(36867,2,b"2026:01:01 12:34:56\0"),raw(37510,7,b"ASCII\0\0\0Mica synthetic")]
    exif=reserve(len(exif_entries))
    write_ifd(exif,exif_entries)
    gps_entries=[raw(1,2,b"N\0"),rationals(2,[(22,1),(0,1),(0,1)]),
                 raw(3,2,b"E\0"),rationals(4,[(114,1),(0,1),(0,1)])]
    gps=reserve(len(gps_entries));write_ifd(gps,gps_entries)
    entries=[long(tag,exif if tag==34665 else gps) if tag in (34665,34853) else (tag,type_,n_,value)
             for tag,type_,n_,value in entries]
    locations=write_ifd(main,entries)
    p.extend(b"gap before raster!")
    offsets=[0]*n
    # Logical scanlines are independent from physical strip placement.
    # Include nonzero inter-strip padding and a suffix.
    for i in reversed(range(n)):
        align()
        offsets[i]=len(p)
        if planar:
            p.extend(bytes((x+i*17)%15 for x in range(counts[i])))
        else:
            start=i*rows
            h=min(rows,height-start) if not tile else height
            for y in range(start,start+h):
                if channels==1:
                    p.extend(bytes((x//16+y%4)&7 for x in range(width)))
                else:
                    for x in range(width):
                        p.extend(bytes((x%7,y%3,(x+y)%5,0 if x%9 else 255))[:channels])
        assert len(p)==offsets[i]+counts[i]
        p.extend(b"\x11\x43\x91")
    pack_into(endian+"I"*n,p,locations[strip_tag][1],*offsets)
    p.extend(b"EXACT TIFF SUFFIX")
    return bytes(p),locations,offsets


def big_tiff():
    # Legal little-endian BigTIFF with one grayscale strip.
    tags=[(256,4,16),(257,4,16),(258,3,8),(259,3,1),(262,3,1),
          (273,16,0),(277,3,1),(278,4,16),(279,16,256),(284,3,1)]
    offset=16+8+20*len(tags)+8
    p=bytearray(b"II"+pack("<HHHQ",43,8,0,16))
    p.extend(pack("<Q",len(tags)))
    for tag,type_,value in tags:
        p.extend(pack("<HHQ",tag,type_,1))
        p.extend(pack("<Q",offset if tag==273 else value))
    p.extend(pack("<Q",0))
    assert len(p)==offset
    p.extend(bytes(range(256)))
    return bytes(p)


def native_fixtures():
    result={}
    for endian,label in (("<","little"),(">","big")):
        for c in (1,3,4):
            result[f"{label}-{c}c.tiff"]=classic(endian,c)[0]
    return result


def fallback_fixtures():
    result={k:b64decode(v) for k,v in OPAQUE.items()}
    result["big.tiff"]=big_tiff()
    result["tiled.tiff"]=classic("<",3,16,16,16,"tile")[0]
    result["planar.tiff"]=classic(">",3,16,16,16,"planar")[0]
    data,positions,offsets=classic("<",3)
    broken=bytearray(data);pack_into("<I",broken,positions[273][1],8)
    result["overlaps-ifd.tiff"]=bytes(broken)
    broken=bytearray(data);pack_into("<I",broken,positions[273][1],offsets[1])
    result["overlapping-strips.tiff"]=bytes(broken)
    return dict(sorted(result.items()))


def unprofitable_fixture():
    # Legal supported classic layout with deliberately incompressible
    # synthetic raster, so even a real device trial must not bloat output.
    data, _, offsets=classic("<",4)
    p=bytearray(data);rng=random.Random(59371)
    for i,offset in enumerate(offsets):
        count=min(17,129-i*17)*257*4
        p[offset:offset+count]=rng.randbytes(count)
    return bytes(p)


def check_unprofitable(shc,root):
    data=unprofitable_fixture();src=root/"random.tiff";src.write_bytes(data)
    for preset,flags in PRESETS:
        frame=root/f"random-{preset}.gsc";out=root/f"random-{preset}-restored.tiff"
        run(shc,"pack","gsc1",*flags,src,frame)
        record=frame.read_bytes()
        assert record[:8]==b"GSC1IMG1" and unpack_from("<I",record,8)[0]==0,("Unprofitable TIFF expanded",preset)
        assert record[36:68]==sha256(data).digest()
        run(shc,"verify",frame,device="cpu")
        run(shc,"unpack",frame,out,device="cpu")
        assert out.read_bytes()==data


def check_one(shc, root, files, native):
    for i,(name,data) in enumerate(files.items()):
        src=root/name;src.write_bytes(data)
        for preset,flags in PRESETS:
            packet=root/f"{i}-{preset}.gsc"
            out=root/f"{i}-{preset}-out.tiff"
            # Unsupported layouts are entirely CPU opaque GSC, including on
            # a machine without a usable native device.
            gpu=DEVICE if native else "cpu"
            run(shc,"pack","gsc1",*flags,src,packet,device=gpu)
            record=packet.read_bytes()
            mode,size,n=unpack_from("<III",record,8)
            assert size==len(data) and n==len(record)-68 and record[36:68]==sha256(data).digest()
            if native:
                assert record[:8]==b"GSC1TIF1" and mode==5 and len(record)<len(data),(name,preset,mode)
                count,shell,frame=unpack_from("<III",record,68)
                assert count>1 and count<=129 and shell+frame+12+8*count==n
            else:
                assert record[:8]==b"GSC1IMG1" and mode==0,(name,preset,mode)
            run(shc,"info",packet,device=gpu)
            run(shc,"verify",packet,device=gpu)
            run(shc,"unpack",packet,out,device=gpu)
            assert out.read_bytes()==data
            if native:
                # Range corruption must fail before dispatch; a metadata
                # mutation with the original digest intact fails the sink.
                for label,offset in (("strip",80),("shell",80+8*count),("frame",80+8*count+shell)):
                    corrupt=bytearray(record)
                    if label!="strip":corrupt[offset]^=1
                    if label=="strip":
                        # Offset 8 is inside original IFD, but merely changing
                        # the descriptor can still fit. Force invalid range.
                        pack_into("<I",corrupt,offset,0xffffffff)
                    bad=root/f"bad-{label}.gsc";bad.write_bytes(corrupt)
                    target=root/f"bad-{label}.tiff"
                    run(shc,"verify",bad,reject=True)
                    run(shc,"unpack",bad,target,reject=True)
                    assert not target.exists()
            packet.unlink();out.unlink()


def mixed(shc,shpack,root,cpu_ordinary=False):
    files={"native/"+k:v for k,v in native_fixtures().items()}
    files["fallback/multipage.tif"]=fallback_fixtures()["multipage.tiff"]
    files["fallback/deflate.TIFF"]=fallback_fixtures()["deflate.tiff"]
    files["fallback/random.tiff"]=unprofitable_fixture()
    files["images/photo.png"]=original_png(raster(517,199,4,7),level=0)
    files["images/bitmap.bmp"]=make_bmp(513,129,24)
    # A baseline grayscale JPEG, 1x1, constant sample 128, real Huffman
    # tables and entropy. Ordinary exact opaque source is always legal.
    def segment(marker,b):
        return b"\xff"+bytes([marker])+pack(">H",len(b)+2)+b
    huff=bytes([1])+bytes(15)+bytes([0])
    files["images/photo.jpg"]=(b"\xff\xd8"+segment(0xdb,b"\0"+bytes([1])*64)
        +segment(0xc0,pack(">BHHBBBB",8,1,1,1,1,0x11,0))
        +segment(0xc4,b"\0"+huff+b"\x10"+huff)
        +segment(0xda,b"\x01\x01\x00\x00\x3f\x00")+b"\x3f\xff\xd9")
    src=root/"mixed"
    for name,data in files.items():
        path=src/name;path.parent.mkdir(parents=True,exist_ok=True);path.write_bytes(data)
    for preset,flags in PRESETS:
        packed=root/f"batch-{preset}";out=root/f"batch-{preset}-out"
        run(shc,"pack","gsc1",*flags,"--batch",src,packed)
        for name in native_fixtures():
            assert (packed/("native/"+name+".gsc")).read_bytes()[:8]==b"GSC1TIF1"
        assert (packed/"fallback/random.tiff.gsc").read_bytes()[:12]==b"GSC1IMG1\0\0\0\0"
        run(shc,"unpack","--batch",packed,out)
        assert {p.relative_to(out).as_posix():p.read_bytes() for p in out.rglob("*") if p.is_file()}==files
    # Include mixed documents after the image-only GSC CLI test.
    files["docs/note.txt"]=b"ordinary document bytes\n"*90
    z=BytesIO()
    with ZipFile(z,"w",compression=ZIP_DEFLATED) as archive:archive.writestr("embedded.txt",b"ZIP bytes\n"*30)
    files["docs/already.zip"]=z.getvalue()
    (src/"docs").mkdir()
    for name in ("docs/note.txt","docs/already.zip"):(src/name).write_bytes(files[name])
    for preset,flags in PRESETS:
        archive=root/f"{preset}.gsa";out=root/f"{preset}-restored"
        run(shpack,"pack",PACK,*flags,"--jobs","5",archive,src)
        info=json.loads(run(shpack,"info",archive,device="cpu"))
        rows={e["path"]:e for e in info["entries"] if e["kind"]!="dir"}
        assert set(rows)==set(files)
        assert all(rows[k]["sha256"]==sha256(v).hexdigest() for k,v in files.items())
        assert all(rows["native/"+k]["kind"]=="GSC1-TIFF" for k in native_fixtures())
        assert all(rows[k]["kind"]!="GSC1-TIFF" for k in files if not k.startswith("native/"))
        allowed={"CPU-ZSTD","CPU-STORE","CPU-ZSTD+STORE"} if cpu_ordinary else {"GSC1"}
        assert all(rows[k]["kind"] in allowed for k in files if k.startswith("fallback/")),rows
        run(shpack,"verify",archive)
        run(shpack,"unpack",archive,out)
        assert {p.relative_to(out).as_posix():p.read_bytes() for p in out.rglob("*") if p.is_file()}==files
        selected=root/f"{preset}-selected"
        run(shpack,"unpack",archive,selected,"native/little-3c.tiff")
        assert (selected/"native/little-3c.tiff").read_bytes()==files["native/little-3c.tiff"]
        # Corrupt an inner TIFF range while recomputing the outer batch/index
        # checksums: native TIFF validation, not just the envelope CRC, must reject.
        data=bytearray(archive.read_bytes())
        length=unpack_from("<Q",data,len(data)-48)[0]
        index=len(data)-48-length
        count=unpack_from("<I",data,index)[0]
        at=8
        for i in range(count):
            pos=index+4+44*i
            kind,raw,stored=unpack_from("<III",data,pos)
            if kind==4:
                assert data[at:at+8]==b"GSC1TIF1"
                pack_into("<I",data,at+80,0xffffffff)
                data[pos+12:pos+44]=sha256(data[at:at+stored]).digest()
                data[-40:-8]=sha256(data[index:-48]).digest()
                break
            at+=stored
        else:raise AssertionError("No TIFF batch")
        broken=root/f"{preset}-corrupt.gsa";broken.write_bytes(data)
        target=root/f"{preset}-invalid"
        run(shpack,"verify",broken,reject=True)
        run(shpack,"unpack",broken,target,reject=True)
        assert not target.exists()
    print("TIFF mixed GSC/GSA: 6 native classic TIFF variants, exact unsupported and unprofitable fallback, both presets, selector and malformed replay")


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("shc",type=Path,nargs="?");p.add_argument("shpack",type=Path,nargs="?")
    p.add_argument("--fixtures",type=Path,help="only generate TIFF fixtures for host parser tests")
    p.add_argument("--host-parser",type=Path,help="run host-only TIFF contract test")
    p.add_argument("--cpu-ordinary",action="store_true",help="expect new GSA CPU-ZSTD/STORE fallback records")
    args=p.parse_args()
    if args.host_parser:
        with tempfile.TemporaryDirectory(prefix="mica-tiff-host-") as tmp:
            root=Path(tmp)
            for name,data in {**native_fixtures(),**fallback_fixtures()}.items():
                (root/name).write_bytes(data)
            subprocess.run([args.host_parser.resolve(strict=True),root],check=True)
    elif args.fixtures:
        args.fixtures.mkdir(parents=True,exist_ok=True)
        for name,data in {**native_fixtures(),**fallback_fixtures()}.items():
            (args.fixtures/name).write_bytes(data)
    else:
        if not args.shc or not args.shpack:p.error("Provide shc and shpack or --fixtures.")
        with tempfile.TemporaryDirectory(prefix="mica-tiff-") as temp:
            root=Path(temp)
            (root/"native").mkdir();(root/"fallback").mkdir()
            check_one(args.shc.resolve(),root/"native",native_fixtures(),True)
            check_one(args.shc.resolve(),root/"fallback",fallback_fixtures(),False)
            check_unprofitable(args.shc.resolve(),root)
            mixed(args.shc.resolve(),args.shpack.resolve(),root,args.cpu_ordinary)
