"""Pillow fixtures for macOS ImageIO or a CMake-built Windows WIC reader."""
import os
import struct
from pathlib import Path
from tempfile import TemporaryDirectory
from PIL import Image, features
import subprocess as sp

here = Path(__file__).resolve().parent
root = here.parents[1]


def build(exe):
    if "MICA_TEST_CONVERT" in os.environ:
        return Path(os.environ["MICA_TEST_CONVERT"])
    webp, png, jpg = (Path(sp.check_output(["brew", "--prefix", p], text=True).strip())
                      for p in ("webp", "libpng", "jpeg-turbo"))
    readers = ["convert", "png", "jpeg", "webp", "bmp", "heif", "gif"]
    sp.run(["clang++", "-std=c++17", "-Os", "-Wall", "-Wextra", "-Werror", "-fobjc-arc",
            f"-I{webp}/include", f"-I{png}/include", f"-I{jpg}/include",
            *(root / "src/engine/image/input" / f"{name}.cpp" for name in readers),
            root/"src/engine/platform/macos/imageio.mm",
            here/"test_convert.cpp", root/"src/decoder/libshc.a",
            webp/"lib/libwebp.a", webp/"lib/libsharpyuv.a", png/"lib/libpng.a",
            "-lz", "-framework", "Foundation", "-framework", "ImageIO", "-framework",
            "CoreGraphics", "-Wl,-dead_strip", "-o", exe], check=True)
    return exe


def system_formats(source):
    """Windows can run the core suite even on a host without optional codecs."""
    if os.name == "nt":
        if os.environ.get("MICA_TEST_WIC_EXTENSIONS") != "1":
            return
        from pillow_heif import register_heif_opener
        register_heif_opener()
    for ext in ("heic", "avif"):
        target = source.with_suffix("." + ext)
        if os.name == "nt":
            with Image.open(source) as im:
                im.save(target)
        else:
            sp.run(["sips", "-s", "format", ext, source, "--out", target],
                   check=True, stdout=sp.DEVNULL)
        yield target


def check_wic_alpha(path, run, reject):
    # The color conversion of a system codec can differ from Pillow. Compare
    # colors with WIC reading an opaque twin, alpha with an independent
    # decoder of the actual file (a lossy HEIC may quantize alpha too).
    w, h = 97, 67
    rgb = Image.frombytes("RGB", (w, h), bytes(v for y in range(h) for x in range(w)
                          for v in (37 if y < 32 else 137, 31 + (x+y) % 20, 201)))
    ramp = bytes(i % 256 for i in range(w*h))
    quality = -1 if path.suffix == ".heic" else 100
    for label, plane in [("clear", bytes(w*h)), ("opaque", b"\xff"*(w*h)),
                         ("ramp", ramp), ("rotated", ramp)]:
        options = dict(quality=quality)
        if label == "rotated":
            exif = Image.Exif()
            exif[274] = 6
            options["exif"] = exif.tobytes()
        control = path.with_stem("control-"+label)
        src = path.with_stem("alpha-"+label)
        rgb.save(control, **options)
        rgba = rgb.copy()
        rgba.putalpha(Image.frombytes("L", (w, h), plane))
        rgba.save(src, **options)
        reference = run(control, "pixels")
        decoded = run(src, "pixels")
        with Image.open(src) as sample:
            alpha = sample.convert("RGBA").getchannel("A")
        # WIC can apply an AVIF item rotation to both planes. Only accept
        # that exact orientation when the opaque control confirms it.
        if label == "rotated" and reference.size == (h, w) and alpha.size == (w, h):
            alpha = alpha.transpose(Image.Transpose.ROTATE_270)
        if label == "ramp":
            assert len(set(alpha.tobytes())) == 256
        reference.putalpha(alpha)
        assert decoded.size == reference.size and decoded.tobytes() == reference.tobytes(), src

    # Malformed high-precision alpha must be rejected before WIC can
    # reduce it to eight bits.
    data = path.with_stem("alpha-ramp").read_bytes()
    mono = b"pixi\0\0\0\0\1\x08"
    assert mono in data
    bad = path.with_stem("deep-alpha")
    bad.write_bytes(data.replace(mono, mono[:-1]+b"\x0a", 1))
    reject(bad)


def exercise(tmp):
    exe = build(tmp/"check")
    checks = 0

    def run(src, mode, ok=True):
        nonlocal checks
        proc = sp.run([exe, mode, src], capture_output=True)
        checks += 1
        if proc.returncode != (0 if ok else 1):
            raise RuntimeError((src.name, mode, proc.returncode, proc.stderr.decode(errors="replace")))
        if not ok:
            assert proc.stderr
            return proc.stderr.decode("utf-8", errors="replace")
        dimensions, buf = proc.stdout.split(b"\n", 1)
        size = tuple(map(int, dimensions.split()))
        return Image.frombytes("RGBA", size, buf)


    def verify(path, rgba=None, compare=True):
        if rgba is None:
            with Image.open(path) as im:
                rgba = im.convert("RGBA")
        got = run(path, "pixels")
        assert got.size == rgba.size, (path.name, got.size, rgba.size)
        if compare:
            assert got.tobytes() == rgba.tobytes(), (path.name, "pixel mismatch")
        print(path.name, "OK" if compare else "verified dimensions", flush=True)

    def reject(path):
        run(path, "pixels", False)
        print(path.name, "preserved", flush=True)

    w, h = 79, 43
    raw = bytes(c & 255 for y in range(h) for x in range(w)
                for c in (x*17+37, y*7+19, (x^y)*5, (x%4)*85))
    rgba = Image.frombytes("RGBA", (w,h), raw)
    rgb = rgba.convert("RGB")
    pal = rgb.quantize(colors=64)
    for source, name in [(rgb, "sample.PNG"), (rgba, "alpha.png"), (rgb.convert("L"), "gray.png"),
                         (rgba.convert("LA"), "gray-alpha.png"), (rgb.convert("1"), "bit.png"),
                         (pal,"index.png"), (rgb, "sample.bmp"), (rgb,"sample.tif"),
                         (pal,"sample.gif"), (rgb, "sample.webp")]:
        src = tmp/name
        source.save(src)
        verify(src)
    src=tmp/"trns.png"
    pal.save(src, transparency=0)
    verify(src)
    src=tmp/"hidden-rgb.webp"
    rgba.save(src, exact=True, lossless=True)
    verify(src, rgba=rgba)
    src=tmp/"hidden-rgb.tiff"
    rgba.save(src)
    verify(src, rgba=rgba)
    src=tmp/"hidden-rgb.gif"
    pal.save(src, transparency=0, optimize=False)
    verify(src)
    for orientation in range(1,9):
        exif=Image.Exif()
        exif[274]=orientation
        for ext in (["JpEg", "png", "webp", "tiff"] if orientation==6 else ["JpEg"]):
            src=tmp/f"orientation-{orientation}.{ext}"
            rgb.save(src, exif=exif, quality=92, progressive=True)
            verify(src, rgb.convert("RGBA") if ext=="tiff" else None)
    for mode, name in [("I;16","16.png"),("I;16","16.tif"),("CMYK","cmyk.jpeg")]:
        src=tmp/name
        Image.new(mode,(w,h)).save(src)
        reject(src)
    for ext in ["png","gif","webp","tiff"]:
        src=tmp/("animation."+ext)
        rgb.save(src,save_all=True,append_images=[Image.new("RGB",(w,h),"red")],duration=40)
        reject(src)
    src=tmp/"bad.jpg"
    src.write_bytes((tmp/"orientation-1.JpEg").read_bytes()[:-20])
    reject(src)
    src=tmp/"unknown.txt"
    src.write_bytes((tmp/"sample.PNG").read_bytes())
    reject(src)
    # ISO 21496-1 HDR gain-map HEIF/AVIF (tmap derived item) must be preserved
    # on both macOS and Windows even when no auxl/auxC box is present.
    def box(kind, body):
        return struct.pack(">I", 8 + len(body)) + kind + body
    for ext, count, infe in (("avif", struct.pack(">IH", 0, 1), b"\x02\0\0\0\0\x01\0\0tmap\0"),
                             ("heic", struct.pack(">II", 1 << 24, 1), b"\x03\0\0\0\0\0\0\x01\0\0tmap\0")):
        src = tmp / f"gainmap.{ext}"
        ftyp = box(b"ftyp", b"avif\0\0\0\0mif1" if ext == "avif" else b"heic\0\0\0\0mif1")
        iinf = box(b"iinf", count + box(b"infe", infe))
        src.write_bytes(ftyp + box(b"meta", b"\0\0\0\0" + iinf))
        # Require the container check specifically. These minimal boxes
        # would also be rejected by a decoder looking for actual pixels.
        assert "不支持的附加影像" in run(src, "pixels", False)
    for src in system_formats(tmp/"sample.PNG"):
        verify(src, rgba=rgba, compare=False)
        if os.name == "nt":
            check_wic_alpha(src, run, reject)
    if features.check("avif"):
        src=tmp/"animation.avif"
        rgb.save(src,save_all=True,append_images=[Image.new("RGB",(w,h),"red")],duration=40)
        reject(src)
    for n in [77, 78, 79, 80]:
        # All four row padding lengths, both DIB scanline directions and
        # nonzero padding / trailers must survive byte for byte.
        src=tmp/f"row-{n}.bmp"
        img=Image.frombytes("RGB",(n,h),bytes(i%255 for i in range(n*h*3)))
        img.save(src)
        assert sp.check_output([exe,"bmp",src]).strip()==b"62"
        checks+=1
        b=bytearray(src.read_bytes())
        stride=(3*n+3)&~3
        for y in range(h):
            start=54+y*stride+3*n
            b[start:start+stride-3*n]=bytes([y+1])*(stride-3*n)
        b[54:]=b"".join(b[54+y*stride:54+(y+1)*stride] for y in reversed(range(h)))
        struct.pack_into("<i",b,22,-h)
        b.extend(b"trailer")
        struct.pack_into("<I",b,2,len(b))
        src.write_bytes(b)
        verify(src,img.convert("RGBA"))
        sp.check_output([exe,"bmp",src])
        checks+=1
    for spare in [0, 255]:
        src=tmp/f"spare-{spare}.bmp"
        data=bytearray(raw)
        data[3::4]=bytes([spare])*(w*h)
        Image.frombytes("RGBA",(w,h),bytes(data)).save(src)
        verify(src,rgb.convert("RGBA"))
        sp.check_output([exe,"bmp",src])
        checks+=1
    src=tmp/"variable.bmp"
    rgba.save(src)
    sp.check_output([exe,"skip-bmp",src])
    checks+=1
    print(checks, "checks passed")


if __name__ == "__main__":
    with TemporaryDirectory(prefix="shp-convert-") as folder:
        exercise(Path(folder))
