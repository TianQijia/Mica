"""Add one 67.5 MiB decoded raster to a viewer_fixtures.py directory."""
import argparse
from pathlib import Path
import sys
from tempfile import TemporaryDirectory

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "cross_platform"))
from viewer_fixtures import Native, original_png


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("--bin", type=Path, required=True)
    args = parser.parse_args()
    target = args.root / "limit.gsc"
    if not args.root.is_dir() or target.exists():
        parser.error("choose a fixture directory without limit.gsc")
    width, height = 4608, 5120
    rgb = bytes((48, 92, 192, 13, 223, 206)) * (width * height // 2)
    with TemporaryDirectory() as work:
        source = Path(work) / "budget.png"
        source.write_bytes(original_png((width, height, 3, rgb)))
        Native(args.bin, "cpu").pack_image(source, target, ("--fast",), pixels=True)
    print(f"{target.name} decoded bytes {len(rgb)}")


if __name__ == "__main__":
    main()
