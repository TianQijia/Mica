"""Native single-image batch CLI: verify independent pixel streams and rollback."""
import argparse
from pathlib import Path
import tempfile

from test_interop import PRESETS, original_png, with_metadata, raster, run
from image_reference import read_png


def check(shc, root):
    images = {
        "same.PNG": raster(35, 17, 3),
        "nested/same.png": raster(13, 19, 4, 5),
        "nested/透明.png": raster(129, 33, ramp=True),
    }
    src = root / "source"
    for name, image in images.items():
        path = src / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(with_metadata(image))
    (src / "ignored.txt").write_text("not an image", encoding="utf8")
    for preset, flags in PRESETS:
        packed = root / (preset + "-frames")
        restored = root / (preset + "-images")
        run(shc, "pack", "gsc1", *flags, "--batch", src, packed)
        expected = {Path(n).with_suffix(".gsc").as_posix() for n in images}
        assert {p.relative_to(packed).as_posix() for p in packed.rglob("*.gsc")} == expected
        for name, image in images.items():
            frame = packed / Path(name).with_suffix(".gsc")
            # Batch frames are ordinary, independently readable .gsc files.
            run(shc, "verify", frame)
        run(shc, "unpack", "--batch", packed, restored)
        for name, image in images.items():
            out = restored / Path(name).with_suffix(".png")
            assert out.read_bytes() == (src / name).read_bytes()
            assert read_png(out.read_bytes(), *image[:3]) == image[3]
            # One file can be decoded without any neighbouring frame.
            independent = root / (preset + "-independent-" + str(len(name)) + ".png")
            run(shc, "unpack", packed / Path(name).with_suffix(".gsc"), independent)
            assert independent.read_bytes() == (src / name).read_bytes()
            independent.unlink()
        # Old raster-only GSC is still available and remains readable.
        pixel_frames = root / (preset + "-pixel-frames")
        pixel_out = root / (preset + "-pixel-output")
        run(shc, "pack", "gsc1", "--pixels", *flags, "--batch", src, pixel_frames)
        run(shc, "unpack", "--batch", pixel_frames, pixel_out)
        for name, image in images.items():
            assert read_png((pixel_out / Path(name).with_suffix(".png")).read_bytes(), *image[:3]) == image[3]
        before = {p: p.read_bytes() for p in packed.rglob("*.gsc")}
        run(shc, "pack", "gsc1", "--batch", src, packed, reject=True)
        assert all(p.read_bytes() == data for p, data in before.items())
        bad = packed / "zzz.gsc"
        frame = (packed / Path(next(iter(images))).with_suffix(".gsc")).read_bytes()
        bad.write_bytes(frame[:-1]+bytes([frame[-1]^1]))
        rejected = root / (preset + "-rejected-unpack")
        run(shc, "unpack", "--batch", packed, rejected, reject=True)
        assert not rejected.exists()
        bad.unlink()
    # Test the explicit jobs budgets through the actual pure-GPU CLI paths.
    # The host test separately checks callback thread identities.
    for jobs in (1, 2, 3):
        frames = root / f"jobs-{jobs}-frames"
        restored = root / f"jobs-{jobs}-restored"
        pixels = root / f"jobs-{jobs}-pixels"
        pixel_out = root / f"jobs-{jobs}-pixel-output"
        run(shc, "pack", "gsc1", "--batch", "--jobs", str(jobs), src, frames)
        run(shc, "unpack", "--batch", "--jobs", str(jobs), frames, restored)
        run(shc, "pack", "gsc1", "--pixels", "--batch", "--jobs", str(jobs), src, pixels)
        run(shc, "unpack", "--batch", "--jobs", str(jobs), pixels, pixel_out)
        for name, image in images.items():
            relative = Path(name).with_suffix(".png")
            assert (restored / relative).read_bytes() == (src / name).read_bytes()
            assert read_png((pixel_out / relative).read_bytes(), *image[:3]) == image[3]
    bad = src / "zzz.png"
    bad.write_bytes(b"not PNG")
    rejected = root / "rejected-pack"
    run(shc, "pack", "gsc1", "--batch", src, rejected, reject=True)
    assert not rejected.exists()
    bad.unlink()
    empty = root / "empty"
    empty.mkdir()
    run(shc, "pack", "gsc1", "--batch", empty, rejected, reject=True)
    assert not rejected.exists()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("shc", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="mica-gsc-batch-") as folder:
        check(args.shc.resolve(), Path(folder))
    print("GSC1 batch CLI: both presets, independent streams, exact originals, legacy pixels and rollback passed")


if __name__ == "__main__":
    main()
