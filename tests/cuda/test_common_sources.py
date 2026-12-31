"""Independent exact common-image sources; synthetic fixtures, no model calls.

JPEG/WebP/TIFF/GIF/AVIF are real synthetic containers. The HEIF/HEIC/JXL
samples only exercise signature identification and opaque byte preservation;
this test makes no claim of rendering those deliberately incomplete sources.
"""
import argparse
from base64 import b64decode
from hashlib import sha256
import json
from pathlib import Path
from struct import unpack_from
import tempfile

from backend import PACK
from test_interop import PRESETS, original_png, raster, run

# Generated from solid-color synthetic Pillow images. JPEG retains APP1
# bytes; WebP retains an EXIF segment; TIFF and GIF are multi-image sources.
FIXTURES={
    'same.JPEG': b64decode('/9j/4QAWRXhpZgAASUkqAAgAAAAAAAAAAAD/4AAQSkZJRgABAQAAAQABAAD/2wBDAAgGBgcGBQgHBwcJCQgKDBQNDAsLDBkSEw8UHRofHh0aHBwgJC4nICIsIxwcKDcpLDAxNDQ0Hyc5PTgyPC4zNDL/2wBDAQkJCQwLDBgNDRgyIRwhMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjL/wAARCAEAAQADASIAAhEBAxEB/8QAHwAAAQUBAQEBAQEAAAAAAAAAAAECAwQFBgcICQoL/8QAtRAAAgEDAwIEAwUFBAQAAAF9AQIDAAQRBRIhMUEGE1FhByJxFDKBkaEII0KxwRVS0fAkM2JyggkKFhcYGRolJicoKSo0NTY3ODk6Q0RFRkdISUpTVFVWV1hZWmNkZWZnaGlqc3R1dnd4eXqDhIWGh4iJipKTlJWWl5iZmqKjpKWmp6ipqrKztLW2t7i5usLDxMXGx8jJytLT1NXW19jZ2uHi4+Tl5ufo6erx8vP09fb3+Pn6/8QAHwEAAwEBAQEBAQEBAQAAAAAAAAECAwQFBgcICQoL/8QAtREAAgECBAQDBAcFBAQAAQJ3AAECAxEEBSExBhJBUQdhcRMiMoEIFEKRobHBCSMzUvAVYnLRChYkNOEl8RcYGRomJygpKjU2Nzg5OkNERUZHSElKU1RVVldYWVpjZGVmZ2hpanN0dXZ3eHl6goOEhYaHiImKkpOUlZaXmJmaoqOkpaanqKmqsrO0tba3uLm6wsPExcbHyMnK0tPU1dbX2Nna4uPk5ebn6Onq8vP09fb3+Pn6/9oADAMBAAIRAxEAPwDyyiiiu84gooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigD/9k='),
    'same.webp': b64decode('UklGRkYAAABXRUJQVlA4WAoAAAAYAAAABAAAAgAAVlA4TBEAAAAvBIAAEAfQqU40tnmBiOh/AABFWElGDgAAAElJKgAIAAAAAAAAAAAA'),
    'multi.tif': b64decode('SUkqAAgAAAALAAABBAABAAAABQAAAAEBBAABAAAAAwAAAAIBAwAEAAAAkgAAAAMBAwABAAAAAQAAAAYBAwABAAAAAgAAABEBBAABAAAAmgAAABUBAwABAAAABAAAABYBBAABAAAAAwAAABcBBAABAAAAPAAAABwBAwABAAAAAQAAAFIBAwABAAAAAgAAAOgAAAAIAAgACAAIABNTsXkTU7F5E1OxeRNTsXkTU7F5E1OxeRNTsXkTU7F5E1OxeRNTsXkTU7F5E1OxeRNTsXkTU7F5E1OxeQAAAAAAAAAAAABJSSoACAAAAAsAAAEEAAEAAAAFAAAAAQEEAAEAAAADAAAAAgEDAAQAAAByAQAAAwEDAAEAAAABAAAABgEDAAEAAAACAAAAEQEEAAEAAAB6AQAAFQEDAAEAAAAEAAAAFgEEAAEAAAADAAAAFwEEAAEAAAA8AAAAHAEDAAEAAAABAAAAUgEDAAEAAAACAAAAAAAAAAgACAAIAAgAsgcV/7IHFf+yBxX/sgcV/7IHFf+yBxX/sgcV/7IHFf+yBxX/sgcV/7IHFf+yBxX/sgcV/7IHFf+yBxX/AAAAAAAAAAAAAA=='),
    'animated.gif': b64decode('R0lGODlhBQADAIEAABNTsQAAAAAAAAAAACH/C05FVFNDQVBFMi4wAwEAAAAh/hZNaWNhIG9yaWdpbmFsIG1ldGFkYXRhACH5BAAHAAAALAAAAAAFAAMAAAgIAAEIHEiwYEAAIfkEAQcAAQAsAAAAAAUAAwCBsgcVAAAAAAAAAAAACAgAAQgcSLBgQAA7'),
    'tiny.avif': b64decode('AAAAIGZ0eXBhdmlmAAAAAGF2aWZtaWYxbWlhZk1BMUIAAAGGbWV0YQAAAAAAAAAhaGRscgAAAAAAAAAAcGljdAAAAAAAAAAAAAAAAAAAAAAOcGl0bQAAAAAAAQAAACxpbG9jAAAAAEQAAAIAAQAAAAEAAAHBAAAAKQACAAAAAQAAAa4AAAATAAAAQmlpbmYAAAAAAAIAAAAaaW5mZQIAAAAAAQAAYXYwMUNvbG9yAAAAABppbmZlAgAAAAACAABhdjAxQWxwaGEAAAAAGmlyZWYAAAAAAAAADmF1eGwAAgABAAEAAADDaXBycAAAAJ1pcGNvAAAAFGlzcGUAAAAAAAAABQAAAAMAAAAQcGl4aQAAAAADCAgIAAAADGF2MUOBAAwAAAAAE2NvbHJuY2x4AAEADQAGgAAAAA5waXhpAAAAAAEIAAAADGF2MUOBABwAAAAAOGF1eEMAAAAAdXJuOm1wZWc6bXBlZ0I6Y2ljcDpzeXN0ZW1zOmF1eGlsaWFyeTphbHBoYQAAAAAeaXBtYQAAAAAAAAACAAEEAQKDBAACBAEFhgcAAABEbWRhdBIACgUYCGTCoDIIFAAMMQABdLASAAoIGAhk0QENBoQyGxTHh4ZlAgggnlAAAABIWtlc1jBPRO4UAAi87g=='),
    'opaque.heic': b64decode('AAAAFGZ0eXBoZWljAAAAAG1pZjFvcGFxdWUtc291cmNl'),
    'opaque.heif': b64decode('AAAAFGZ0eXBtaWYxAAAAAG1pZjFvcGFxdWUtc291cmNl'),
    'opaque.jxl': b64decode('/wpvcGFxdWUtc291cmNl'),
}

def common_images(shc, work):
    for name, data in FIXTURES.items():
        src=work/name
        src.write_bytes(data)
        for preset, flags in PRESETS:
            out=work/f"{name}-{preset}.gsc"
            restored=work/f"{name}-{preset}.source"
            report=run(shc,"pack","gsc1",*flags,src,out)
            stream=out.read_bytes()
            assert stream[:8]==b"GSC1IMG1"
            method,original,payload=unpack_from("<III",stream,8)
            expected=4 if name.endswith(".JPEG") and preset=="default" else 0
            assert method==expected and original==len(data) and payload==len(stream)-68
            label=b"JER1-CPU" if expected else b"store-original"
            assert label in report and label in run(shc,"info",out)
            assert stream[36:68]==sha256(data).digest()
            if method==0:
                assert stream[68:]==data and len(stream)==len(data)+68
            else:
                assert stream[68:72]==b"JER1" and len(stream)<len(data)
            run(shc,"verify",out)
            run(shc,"unpack",out,restored)
            assert restored.read_bytes()==data
            invalid=work/"bad.gsc"
            invalid.write_bytes(stream[:-1]+bytes((stream[-1]^1,)))
            run(shc,"verify",invalid,reject=True)
            missing=work/"bad-restored"
            run(shc,"unpack",invalid,missing,reject=True)
            assert not missing.exists()
    src,frames,out=(work/name for name in ("mixed-src","mixed-frames","mixed-restored"))
    src.mkdir()
    files={**FIXTURES,"same.png":original_png(raster(31,23,4),level=0)}
    for name,data in files.items():(src/name).write_bytes(data)
    run(shc,"pack","gsc1","--batch",src,frames)
    assert (frames/"same.JPEG.gsc").is_file() and (frames/"same.webp.gsc").is_file()
    assert (frames/"same.gsc").is_file()
    run(shc,"unpack","--batch",frames,out)
    assert {p.name for p in out.iterdir()}==set(files)
    for name,data in files.items():assert (out/name).read_bytes()==data
    print("GSC common sources: explicit CPU/stored methods, both presets, same-stem mixed batches, exact originals")


def archive_images(shpack,work):
    src=work/"archive-input"
    src.mkdir()
    files={**FIXTURES,"same.png":original_png(raster(31,23,4),level=0),"document.txt":b"mixed documents\n"*50}
    for name,data in files.items():(src/name).write_bytes(data)
    for preset,flags in PRESETS:
        out=work/f"mixed-{preset}.gsa"
        restored=work/f"mixed-{preset}-out"
        run(shpack,"pack",PACK,*flags,out,src)
        info=json.loads(run(shpack,"info",out))
        rows={row["path"]:row for row in info["entries"]}
        assert rows["same.JPEG"]["kind"]==("JER1-CPU" if preset=="default" else "GSC1")
        for name,data in files.items():assert rows[name]["sha256"]==sha256(data).hexdigest()
        run(shpack,"verify",out)
        run(shpack,"unpack",out,restored)
        for name,data in files.items():assert (restored/name).read_bytes()==data
        if preset=="default":
            original=out.read_bytes()
            index=len(original)-48-unpack_from("<Q",original,len(original)-48)[0]
            wire=8
            for j in range(unpack_from("<I",original,index)[0]):
                at=index+4+j*44
                kind,raw,stored=unpack_from("<III",original,at)
                if kind==3:
                    corrupt=bytearray(original)
                    corrupt[wire+36]^=1
                    corrupt[at+12:at+44]=sha256(corrupt[wire:wire+stored]).digest()
                    corrupt[-40:-8]=sha256(corrupt[index:-48]).digest()
                    bad=work/"corrupt.gsa";bad.write_bytes(corrupt)
                    run(shpack,"verify",bad,reject=True)
                    break
                wire+=stored
            else:raise AssertionError("Missing dedicated CPU JPEG recipe")
    print("GSA mixed originals: JPEG CPU recipe and fast ordinary fallback, SHA-256 exact")


if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("shc",type=Path)
    parser.add_argument("--archive",type=Path)
    args=parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="mica-common-sources-") as tmp:
        common_images(args.shc.resolve(),Path(tmp))
        if args.archive:archive_images(args.archive.resolve(),Path(tmp))
