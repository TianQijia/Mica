#!/usr/bin/env python3
"""Make and read real GSC1/GSA1 interchange bundles with any native backend.

No GPU simulation and no third-party Python modules. Write on each backend,
copy the immutable ZIP via an authorized channel, then run read on other
backends. A read verifies independent pixel samples or exact source bytes,
not simply the decode success reported by the product.

Examples:
  python tests/cross_platform/test_backends.py selftest --bin build/linux-cpu/bin --backend cpu
  python tests/cross_platform/test_backends.py write --bin build/bin --backend metal --bundle mac-metal.zip
  python tests/cross_platform/test_backends.py read --bin build/linux-cpu/bin --backend cpu --bundle mac-metal.zip
"""
import argparse
from base64 import b64decode
from hashlib import sha256
import json
import os
from pathlib import Path, PurePosixPath
import platform
from struct import unpack_from
import subprocess
import sys
import tempfile
from zipfile import ZIP_DEFLATED, ZipFile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "cuda"))
from image_reference import (COEFFICIENT_BYTES, decode_image, independent_frames,
                             mutations, read_png)
from test_interop import HARDWARE, metadata_chunks, original_png, raster, with_metadata
from test_source_exact import make_bmp
from test_tiff_native import classic, OPAQUE
from test_common_sources import FIXTURES
from test_cpu_mixed_documents import fixtures as document_fixtures

SCHEMA = "mica-native-interop-v2"
BACKENDS = ("cpu", "metal", "cuda")
PRESETS = (("default", ()), ("fast", ("--fast",)))
MAX_BUNDLE = 512 << 20


def digest(data):
    return sha256(data).hexdigest()


def assert_eq(a, b, label):
    if a != b:
        raise AssertionError(label)


def exact_tree(root):
    return {p.relative_to(root).as_posix(): p.read_bytes() if p.is_file() else None
            for p in root.rglob("*") if p.name != ".DS_Store"}


def safe_name(name):
    p = PurePosixPath(name)
    if (not name or name.startswith("/") or "\\" in name or ":" in name or
            any(x in ("", ".", "..") for x in name.split("/")) or p.as_posix() != name):
        raise ValueError(f"invalid bundle member: {name!r}")
    return p


def put(root, name, data):
    path = root.joinpath(*safe_name(name).parts)
    if data is None:
        path.mkdir(parents=True, exist_ok=True)
    else:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
    return path


class Native:
    def __init__(self, bindir, backend, jobs=4):
        self.backend = backend
        self.jobs = jobs
        self.shc = bindir.resolve() / ("shc.exe" if os.name == "nt" else "shc")
        self.shpack = bindir.resolve() / ("shpack.exe" if os.name == "nt" else "shpack")
        for cli in (self.shc, self.shpack):
            if not cli.is_file():
                raise ValueError(f"Missing executable: {cli}")

    def command(self, cli, *args, reject=False, backend=None):
        selected = backend or self.backend
        env = {**os.environ, "MICA_GPU": selected, "PYTHONUTF8": "1"}
        p = subprocess.run([str(cli), *(str(a) for a in args)], env=env,
                           capture_output=True, timeout=300)
        if reject:
            if p.returncode == 0:
                raise AssertionError(f"{selected} unexpectedly accepted: {args}")
        elif p.returncode:
            raise AssertionError(f"{selected} failed ({p.returncode}): {args}\n"
                                 f"{p.stdout.decode(errors='replace')}\n"
                                 f"{p.stderr.decode(errors='replace')}")
        return p.stdout

    def c(self, *args, **kwargs):
        return self.command(self.shc, *args, **kwargs)

    def a(self, *args, **kwargs):
        return self.command(self.shpack, *args, **kwargs)

    def selected_devices(self):
        # A writer/reader labelled CUDA or Metal may never quietly run on
        # CPU. Verify the same explicit selection through both entry points.
        values=[]
        for op in (self.c,self.a):
            result=json.loads(op("devices"))
            assert_eq(result.get("requested"),self.backend,"backend request not honored")
            assert_eq(result.get("selected"),self.backend,"selected backend differs")
            matching=[d for d in result["devices"] if d["backend"]==self.backend]
            if not any(d["compiled"] and d["available"] for d in matching):
                raise AssertionError(f"selected backend not compiled/available: {result}")
            values.append(result)
        return values

    def pack_image(self, src, dst, flags, pixels=False):
        # Explicit env selection must work on all three OSes. Backend selection
        # never relies on the host's default adapter.
        self.c("pack", "gsc1", "--backend", self.backend, "--jobs", str(self.jobs),
               *(("--pixels",) if pixels else ()), *flags, src, dst)
        assert_eq(dst.read_bytes()[:4], b"GSC1", "wrong image magic")

    def pack_archive(self, src, dst, flags):
        self.a("pack", "--backend", self.backend, "--jobs", str(self.jobs), *flags, dst, src)
        assert_eq(dst.read_bytes()[:8], b"GSA1\r\n\x1a\n", "wrong archive magic: legacy route selected")


def pixel_inputs(large=False):
    images = {
        "one": (1, 1, 4, bytes((27, 88, 219, 0))),
        "tiled": raster(35, 17, 3),
        "palette": raster(11, 17, 4, 7),
        "indexed": raster(513, 33, 4, 23),
        # The baseline encoder chooses fitted mode 5 on 129x128 non-palette pixels.
        "adaptive": raster(129, 128),
        "rgba-boundary": raster(517, 199, ramp=True),
        "high-color-rgb": raster(513, 65, 3),
    }
    if large:
        images["large-fit"] = raster(1025, 1025, ramp=True)
    return images


def source_inputs():
    return {
        "源-png.png": original_png(raster(517, 199, 4, 7), level=0),
        "annotated.png": with_metadata(raster(129, 128, ramp=True)),
        "rgb-bmp.bmp": make_bmp(513, 129, 24),
        "rgba-bmp.bmp": make_bmp(517, -137, 32),
        "tiny-bmp.bmp": make_bmp(1, -1, 24),
        "rgb-tiff.tiff": classic("<", 3)[0],
        "rgba-tiff.tiff": classic(">", 4)[0],
        "opaque-tiff.tiff": b64decode(OPAQUE["deflate.tiff"]),
        "photo.jpg": FIXTURES["same.JPEG"],
        "animated.gif": FIXTURES["animated.gif"],
        "image.webp": FIXTURES["same.webp"],
    }


def archive_inputs(large=False):
    data = {"empty-dir": None, **document_fixtures()}
    for name, content in source_inputs().items():
        data["images/source/" + name] = content
    if large:
        # An actual multi-block file, deterministic without allocating a
        # random generator state proportional to its length.
        data["docs/cross-block.dat"] = bytes(range(256)) * (33 * 4096)
    for name in list(data):
        for p in PurePosixPath(name).parents:
            if str(p) != ".":
                data.setdefault(str(p), None)
    return data


def image_mode(packet):
    assert_eq(packet[:4], b"GSC1", "not GSC1")
    mode = unpack_from("<I", packet, 4)[0]
    if mode > 5:
        raise AssertionError(f"unexpected pixel mode {mode}")
    return mode


def fit_nonzero(packet):
    if image_mode(packet) != 5:
        return 0
    coefficients = unpack_from("<" + "h" * (COEFFICIENT_BYTES // 2), packet, 44)
    return sum(x != 0 for x in coefficients)


def write_bundle(native, bundle, label, large):
    if bundle.exists():
        raise ValueError("Refusing to overwrite an existing bundle")
    bundle.parent.mkdir(parents=True, exist_ok=True)
    devices = native.selected_devices()
    payload = {}
    pixel_rows, source_rows, archives = [], [], []
    with tempfile.TemporaryDirectory(prefix="mica-cross-write-") as dirname:
        root = Path(dirname)
        for name, image in pixel_inputs(large).items():
            raw = with_metadata(image)
            path = put(root, "inputs/pixels/" + name + ".png", raw)
            payload["inputs/pixels/" + name + ".png"] = raw
            for preset, flags in PRESETS:
                key = f"gsc/pixels/{name}-{preset}.gsc"
                dst = root / "out.gsc"
                native.pack_image(path, dst, flags, pixels=True)
                packet = dst.read_bytes()
                mode = image_mode(packet)
                if mode >= 3:
                    assert_eq(decode_image(packet), image, f"independent decode {key}")
                native.c("verify", dst)
                payload[key] = packet
                pixel_rows.append({"name": name, "input": "inputs/pixels/" + name + ".png",
                                   "frame": key, "preset": preset, "mode": mode,
                                   "shape": list(image[:3]), "pixel_sha256": digest(image[3]),
                                   "fit_coefficients_nonzero": fit_nonzero(packet)})
                dst.unlink()
        if native.backend == "cpu" and not any(r["preset"] == "default" and
                r["mode"] == 5 and r["fit_coefficients_nonzero"] > 0 for r in pixel_rows):
            raise AssertionError("CPU default did not emit an actual nonzero fitted mode-5 model")
        for name, data in source_inputs().items():
            key = "inputs/sources/" + name
            path = put(root, key, data)
            payload[key] = data
            for preset, flags in PRESETS:
                frame = f"gsc/sources/{name}-{preset}.gsc"
                dst = root / "out.gsc"
                native.pack_image(path, dst, flags)
                packet = dst.read_bytes()
                if packet[4:8] not in (b"SRC1", b"BMP1", b"IMG1", b"TIF1"):
                    raise AssertionError(f"not an exact-source frame: {name}: {packet[:8]!r}")
                native.c("verify", dst)
                payload[frame] = packet
                source_rows.append({"input": key, "frame": frame, "preset": preset,
                                    "sha256": digest(data), "method": unpack_from("<I", packet, 8)[0]})
                dst.unlink()
        # The deliberately profitable native sources must exercise reconstruction,
        # not a blanket raw-store path. Tiny and unsupported layouts may store.
        methods = {r["method"] for r in source_rows if r["preset"] == "default"}
        if not {1, 3, 5}.issubset(methods):
            raise AssertionError(f"missing profitable PNG/BMP/TIFF reconstruction: {methods}")
        # Preserve every original byte and the directory inventory, even empty directories.
        original = archive_inputs(large)
        src = root / "archive-input"
        src.mkdir()
        for name, data in original.items():
            put(src, name, data)
            if data is not None:
                payload["inputs/archive/" + name] = data
        for preset, flags in PRESETS:
            key = f"gsa/{preset}.gsa"
            dst = root / "out.gsa"
            native.pack_archive(src, dst, flags)
            native.a("verify", dst)
            info = json.loads(native.a("info", dst))
            assert_eq(info["format"], "GSA1", "archive info wrong format")
            inventory = {r["path"]: (r["kind"], r.get("sha256")) for r in info["entries"]}
            assert_eq(set(inventory), set(original), "archive members differ")
            for name, data in original.items():
                if data is not None:
                    assert_eq(inventory[name][1], digest(data), f"archive recorded SHA {name}")
            payload[key] = dst.read_bytes()
            archives.append({"frame": key, "preset": preset,
                             "kind_counts": {k: sum(row[0] == k for row in inventory.values())
                                             for k in sorted({r[0] for r in inventory.values()})}})
            dst.unlink()
        manifest = {"schema": SCHEMA, "writer": label, "backend": native.backend,
                    "host": platform.platform(), "machine": platform.machine(),
                    "jobs": native.jobs, "large": large,
                    "cli_version": native.c("--version").decode("utf-8", "replace").strip(),
                    "devices": devices,
                    "pixels": pixel_rows, "sources": source_rows,
                    "archives": archives, "empty_and_parent_dirs": sorted(n for n,d in original.items() if d is None),
                    "members": {k: {"size": len(d), "sha256": digest(d)} for k,d in sorted(payload.items())}}
        # Write atomically within an existing directory. Fail if another writer placed the target.
        with tempfile.NamedTemporaryFile(dir=bundle.parent, suffix=".zip", delete=False) as f:
            temporary = Path(f.name)
        try:
            with ZipFile(temporary, "w", ZIP_DEFLATED, compresslevel=6) as z:
                z.writestr("manifest.json", json.dumps(manifest, ensure_ascii=False, indent=2).encode())
                for filename, data in sorted(payload.items()):
                    z.writestr(filename, data)
            # os.link is atomic and does not overwrite (same filesystem).
            os.link(temporary, bundle)
        finally:
            temporary.unlink()
    print("WROTE", bundle, "sha256", digest(bundle.read_bytes()), flush=True)
    return manifest


def read_members(bundle):
    with ZipFile(bundle) as z:
        all_entries = z.infolist()
        names = [item.filename for item in all_entries]
        if len(names) != len(set(names)) or sum(x.file_size for x in all_entries) > MAX_BUNDLE:
            raise ValueError("duplicate or oversized ZIP members")
        for name in names:
            safe_name(name)
        m = json.loads(z.read("manifest.json"))
        assert_eq(m["schema"], SCHEMA, "unknown interchange schema")
        assert_eq(set(names), set(m["members"]) | {"manifest.json"}, "manifest membership")
        payload = {}
        for name, expected in m["members"].items():
            data = z.read(name)
            assert_eq((len(data), digest(data)), (expected["size"], expected["sha256"]),
                      "bundle member SHA mismatch " + name)
            payload[name] = data
        return m, payload


def reject_corruption(native, root, data, archive=False):
    if len(data) < 16:
        raise AssertionError("frame unexpectedly short")
    invalid = data[:-1] + bytes((data[-1] ^ 1,))
    src = put(root, "broken.gsa" if archive else "broken.gsc", invalid)
    dst = root / "rejected-output"
    op = native.a if archive else native.c
    op("verify", src, reject=True)
    op("unpack", src, dst, reject=True)
    if dst.exists():
        raise AssertionError("published output for corrupted frame")
    src.unlink()


def test_independent(native, root):
    for i,(frame,w,h,c,pixels) in enumerate(independent_frames()):
        expected = (w,h,c,pixels)
        assert_eq(decode_image(frame), expected, "independent packet inconsistent")
        packet = put(root, f"independent-{i}.gsc", frame)
        output = root / f"independent-{i}.png"
        native.c("verify", packet)
        native.c("unpack", packet, output)
        assert_eq(read_png(output.read_bytes(),w,h,c),pixels,"independent frame samples")
        for j, data in enumerate(mutations(frame)):
            corrupt = put(root, f"bad-inner-{i}-{j}.gsc", data)
            native.c("verify", corrupt, reject=True)
            rejected = root / f"rejected-{i}-{j}.png"
            native.c("unpack", corrupt, rejected, reject=True)
            if rejected.exists():
                raise AssertionError("published internally malformed frame")


def read_bundle(native, bundle, label):
    devices = native.selected_devices()
    bundle_hash = digest(bundle.read_bytes())
    if bundle_hash in HARDWARE:
        return read_historical(native, bundle, label, bundle_hash)
    manifest, payload = read_members(bundle)
    modes, source_methods = set(), set()
    with tempfile.TemporaryDirectory(prefix="mica-cross-read-") as dirname:
        root = Path(dirname)
        test_independent(native, root)
        for entry in manifest["pixels"]:
            name, key = entry["name"], entry["frame"]
            src = payload[entry["input"]]
            w,h,c = entry["shape"]
            pixels = read_png(src,w,h,c)
            assert_eq(digest(pixels),entry["pixel_sha256"],f"original sample digest {name}")
            packet = payload[key]
            mode = image_mode(packet)
            modes.add(mode)
            assert_eq(mode, entry["mode"], "mode changed")
            assert_eq(fit_nonzero(packet),entry["fit_coefficients_nonzero"], "fit coefficients changed")
            if mode >= 3:
                assert_eq(decode_image(packet),(w,h,c,pixels),f"independent reader {name}")
            f = put(root,key,packet)
            dst = f.with_suffix(".png")
            native.c("verify",f)
            native.c("unpack",f,dst)
            result = dst.read_bytes()
            assert_eq(read_png(result,w,h,c),pixels,"native decoded pixels "+key)
            assert_eq(metadata_chunks(result), metadata_chunks(src), "PNG metadata changed "+key)
            reject_corruption(native,root,packet)
        for entry in manifest["sources"]:
            key = entry["frame"]
            packet, original = payload[key], payload[entry["input"]]
            assert_eq(digest(original),entry["sha256"], "original source digest")
            assert_eq(unpack_from("<I",packet,8)[0],entry["method"], "source method changed")
            source_methods.add(entry["method"])
            f = put(root,key,packet)
            dst = f.with_suffix(".original")
            native.c("verify",f)
            native.c("unpack",f,dst)
            assert_eq(dst.read_bytes(),original, "source bytes changed "+key)
            reject_corruption(native,root,packet)
        expected = {name:None for name in manifest["empty_and_parent_dirs"]}
        prefix = "inputs/archive/"
        expected.update({n[len(prefix):]:d for n,d in payload.items() if n.startswith(prefix)})
        for i,entry in enumerate(manifest["archives"]):
            key = entry["frame"]
            packet = payload[key]
            f = put(root,key,packet)
            dst = root / f"archive-out-{i}"
            info = json.loads(native.a("info",f))
            assert_eq(info["format"], "GSA1", "wrong archive info")
            rows = {r["path"]: r for r in info["entries"]}
            assert_eq(set(rows),set(expected),"inventory members changed")
            for n,data in expected.items():
                if data is not None:
                    assert_eq(rows[n]["sha256"],digest(data),"recorded original SHA "+n)
            native.a("verify","--jobs",str(native.jobs),f)
            native.a("unpack","--jobs",str(native.jobs),f,dst)
            assert_eq(exact_tree(dst),expected,"restored tree differs")
            target = "images/source/源-png.png"
            selected = root / f"selected-{i}"
            native.a("unpack",f,selected,target)
            assert_eq((selected/target).read_bytes(),expected[target],"selected original differs")
            assert_eq(sorted(str(p.relative_to(selected).as_posix()) for p in selected.rglob("*") if p.is_file()),
                      [target], "selective unpack created unrelated files")
            reject_corruption(native,root,packet,archive=True)
    summary = {"schema": SCHEMA, "writer": manifest["writer"], "writer_backend":manifest["backend"],
               "reader": label, "reader_backend": native.backend, "reader_devices": devices,
               "bundle_sha256":digest(bundle.read_bytes()), "pixel_frames":len(manifest["pixels"]),
               "exact_sources":len(manifest["sources"]), "gsa_archives":len(manifest["archives"]),
               "modes": sorted(modes), "methods":sorted(source_methods),
               "independent_legacy_modes":[3,4,5],"result":"pass"}
    print(json.dumps(summary,ensure_ascii=False,indent=2),flush=True)
    return summary


def read_historical(native, bundle, label, bundle_hash):
    """Use the pinned, independently generated pre-SRC1 CUDA/Metal hardware ZIP."""
    images = {"tiled": raster(35,17,3), "palette": raster(11,17,4,7),
              "indexed": raster(513,33,4,23), "adaptive": raster(129,128),
              "rgba": raster(517,199,ramp=True)}
    modes = set()
    with ZipFile(bundle) as z, tempfile.TemporaryDirectory(prefix="mica-cross-history-") as d:
        root=Path(d)
        for name,(w,h,c,pixels) in images.items():
            for preset,_ in PRESETS:
                key=f"gsc/{name}-{preset}.gsc"
                packet=z.read(key)
                mode=image_mode(packet); modes.add(mode)
                if mode >= 3:
                    assert_eq(decode_image(packet),(w,h,c,pixels),"historical independent frame "+key)
                source=put(root,key,packet)
                dst=source.with_suffix(".png")
                native.c("verify",source)
                native.c("unpack",source,dst)
                assert_eq(read_png(dst.read_bytes(),w,h,c),pixels,"historical pixels "+key)
        expected={"empty-dir":None,"nested":None,"nested/原件":None}
        for name in ("zero-length.bin","nested/ordinary.bin","note.txt","nested/原件/透明.png",
                     "nested/rgb-stored.png","nested/rgb-dynamic.png","nested/原件/color-ramp.png",
                     "nested/medium.png"):
            expected[name]=z.read("originals/"+name)
        for preset,_ in PRESETS:
            source=put(root,f"gsa/{preset}.gsa",z.read(f"gsa/{preset}.gsa"))
            dst=root/(preset+"-restored")
            native.a("verify",source)
            native.a("unpack",source,dst)
            assert_eq(exact_tree(dst),expected,"historical original tree differs")
    report={"historical_writer":HARDWARE[bundle_hash],"reader":label,
            "reader_backend":native.backend,"bundle_sha256":bundle_hash,
            "pixel_frames":10,"gsa_archives":2,"modes":sorted(modes),"result":"pass"}
    print(json.dumps(report,ensure_ascii=False,indent=2),flush=True)
    return report


def legacy(native):
    """Verify unchanged first-generation --cpu semantics, including SPD1."""
    with tempfile.TemporaryDirectory(prefix="mica-cross-legacy-") as d:
        root=Path(d)
        w,h,c,pixels=raster(129,128,3,ramp=True)
        image=original_png((w,h,c,pixels))
        src=put(root,"image.png",image)
        frame=root/"legacy.shc"
        out=root/"legacy.png"
        native.c("pack","speed",src,frame,backend="cpu")
        if b"SPD1" not in frame.read_bytes()[:64]:
            raise AssertionError("legacy speed route no longer emits SPD1")
        native.c("verify",frame,backend="cpu")
        native.c("unpack",frame,out,backend="cpu")
        assert_eq(read_png(out.read_bytes(),w,h,c),pixels,"legacy SPD1 pixels changed")
        archive=root/"legacy.shpack"
        native.a("pack","--cpu","--independent","--codec","speed","--jobs","2",archive,src,backend="cpu")
        assert_eq(archive.read_bytes()[:7],b"SHPACK1","legacy --cpu archive route changed")
        native.a("verify",archive,backend="cpu")
        dst=root/"legacy-out"
        native.a("unpack",archive,dst,backend="cpu")
        assert_eq((dst/"image.png").read_bytes(),image,"legacy exact source changed")


def verify_unavailable(native, backend):
    with tempfile.TemporaryDirectory(prefix="mica-unavailable-") as d:
        root = Path(d)
        src = put(root,"test.png",original_png(raster(129,128)))
        dst = root/"bad.gsc"
        native.c("pack","gsc1","--pixels",src,dst,backend=backend,reject=True)
        if dst.exists():
            raise AssertionError("explicit unavailable backend silently fell back or published output")
        native.c("pack","gsc1","--backend",backend,"--pixels",src,dst,backend="cpu",reject=True)
        if dst.exists():
            raise AssertionError("explicit CLI backend silently fell back or published output")
        # auto must be operational even without a compatible native GPU.
        native.c("pack","gsc1","--pixels",src,dst,backend="auto")
        native.c("verify",dst,backend="auto")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("action",choices=("write","read","selftest"))
    p.add_argument("--bin",required=True,type=Path)
    p.add_argument("--backend",required=True,choices=BACKENDS)
    p.add_argument("--bundle",type=Path)
    p.add_argument("--label",default=None)
    p.add_argument("--large",action="store_true")
    p.add_argument("--jobs",type=int,choices=range(1,9),default=4)
    p.add_argument("--probe-unavailable",choices=("metal","cuda"),action="append",default=[])
    p.add_argument("--out-json",type=Path)
    p.add_argument("--legacy",action="store_true",help="also run first-generation CPU regressions")
    a=p.parse_args()
    if a.action!="selftest" and not a.bundle:
        p.error("--bundle required for write/read")
    if a.action=="selftest" and a.bundle:
        p.error("--bundle is not used for selftest")
    label=a.label or f"{sys.platform}-{a.backend}"
    native=Native(a.bin,a.backend,a.jobs)
    if a.action=="write":
        summary=write_bundle(native,a.bundle,label,a.large)
    elif a.action=="read":
        summary=read_bundle(native,a.bundle,label)
    else:
        with tempfile.TemporaryDirectory(prefix="mica-cross-selftest-") as d:
            bundle=Path(d)/"selftest.zip"
            write_bundle(native,bundle,label,a.large)
            summary=read_bundle(native,bundle,label)
    if a.legacy:
        legacy(native)
    for missing in a.probe_unavailable:
        verify_unavailable(native,missing)
    if a.out_json:
        a.out_json.write_text(json.dumps(summary,ensure_ascii=False,indent=2)+"\n","utf-8")


if __name__=="__main__":
    main()
