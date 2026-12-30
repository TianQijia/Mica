#!/usr/bin/env python3
"""Export a pair of QOI benchmark JSON reports into a new run directory."""
import argparse
import csv
import json
from math import isclose
from pathlib import Path

# Stable mode order and labels across platforms, including the original M4 run.
LABELS = {
    "png": "PNG · libpng", "jxl-e1": "JPEG XL e1", "jxl-e3": "JPEG XL e3",
    "jxl-e7": "JPEG XL e7", "webp-z4": "WebP z4", "vivid": "VIV1", "hue": "HUE1",
    "metalfit": "MGD1", "turbo": "TUR1", "light": "QCH1 Fast", "quick": "QCH1 Balanced",
    "quality": "QCH1 Fine", "archive": "SHC Archive", "chroma": "CHR1",
    "cpu": "PYM1 · CPU", "metal": "PYM1 · GPU", "fastcpu": "PYF1 · CPU", "fastmetal": "PYF1 · GPU",
    "dense": "DEN1", "context": "CXM", "fitted": "FIT1", "prism": "PRI1",
    "pro": "PRO1", "fusion": "FUS1", "dict": "DIC1", "speed": "SPD1",
    "jxl1": "SHC JXL1 e1", "jxl": "SHC JXL1 e3", "jxl7": "SHC JXL1 e7", "webp": "SHC WBP1",
    "jpeg-q75": "JPEG Q75 · 4:2:0",
}
IMAGE = ("images pixels png_bytes output_bytes bytes_per_image bpp h0_bits_per_byte "
         "encode_ms decode_ms encode_p95_ms decode_p95_ms rgb_psnr_db front").split()
ARCHIVE = ("verified_files archive_bytes bytes_per_image bpp h0_bits_per_byte saved_pct "
           "pack_s unpack_s pack_ms_per_image unpack_ms_per_image pack_peak_bytes unpack_peak_bytes").split()


def mark_frontier(rows):
    """Compare unrounded values across all lossless modes, retaining exact ties."""
    lossless = [row for key, row in rows.items() if key != "jpeg-q75"]
    keys = ("output_bytes", "encode_ms", "decode_ms")
    for row in lossless:
        row["front"] = not any(all(t[k] <= row[k] for k in keys) and
                               any(t[k] < row[k] for k in keys) for t in lossless)


def image_rows(group, subset, rows):
    for mode in sorted(rows, key=list(LABELS).index):
        item = rows[mode]
        if not isclose(item["bpp"] * item["pixels"], 8 * item["output_bytes"]):
            raise ValueError(f"Inconsistent bpp for {subset}/{group}/{mode}")
        yield [subset, group, mode, LABELS[mode], *[item[k] for k in IMAGE[:-2]],
               item.get("rgb_psnr_db"), item.get("front")]


def tables(images, archive):
    for key in ("manifest_sha256", "images", "pixels", "png_bytes"):
        if images[key] != archive[key]:
            raise ValueError(f"Image and archive reports disagree on {key}")
    totals, groups = [], []
    for subset, summary, detail in (("full", "comparison", "groups"),
                                     ("opaque", "opaque", "opaque_groups")):
        rows = images[summary]
        parts = images[detail]
        if any(group.keys() != rows.keys() for group in parts.values()):
            raise ValueError(f"Missing group measurements in {subset}")
        for mode, result in rows.items():
            for key in ("images", "pixels", "png_bytes", "output_bytes"):
                expected = sum(group[mode][key] for group in parts.values())
                if not isclose(result[key], expected, rel_tol=1e-13) or (
                        subset == "full" and key != "output_bytes" and result[key] != images[key]):
                    raise ValueError(f"Inconsistent {key} for {subset}/{mode}")
        totals.extend(image_rows("all", subset, rows))
        for name in sorted(parts):
            groups.extend(image_rows(name, subset, parts[name]))

    runs = archive["results"]
    kinds = sorted({key for rows in runs.values() for row in rows for key in row["kinds"]})
    codecs = sorted({key for rows in runs.values() for row in rows for key in row["codecs"]})
    multi = archive["runs"] > 1
    packed = []
    for mode, rows in runs.items():
        if len(rows) != archive["runs"]:
            raise ValueError(f"Incomplete archive rounds for {mode}")
        for run, item in enumerate(rows, 1):
            if item["verified_files"] != images["images"] or sum(item["kinds"].values()) != images["images"]:
                raise ValueError(f"Incomplete archive verification for {mode}")
            packed.append([mode, *([run] if multi else []), *[item[k] for k in ARCHIVE],
                           *[item["kinds"].get(k, 0) for k in kinds],
                           *[item["codecs"].get(k, 0) for k in codecs]])
    header = ["subset", "group", "mode", "label", *IMAGE]
    return {
        "images.csv": [header, *totals],
        "groups.csv": [header, *groups],
        "archive.csv": [["mode", *(["run"] if multi else []), *ARCHIVE,
                         *("kind_" + k for k in kinds), *("codec_" + k for k in codecs)], *packed],
    }


def cell(value):
    if isinstance(value, float):
        return int(value) if value.is_integer() else round(value, 9)
    return value


def write_tables(images, archive, dest):
    reports = tables(images, archive)
    # Check the complete pair before creating any output. Never replace a run.
    dest.mkdir(parents=True, exist_ok=False)
    for name, rows in reports.items():
        with (dest / name).open("x", encoding="utf-8", newline="") as f:
            writer = csv.writer(f, lineterminator="\n")
            for row in rows:
                writer.writerow(map(cell, row))
    print(f'Exported {images["images"]} images, manifest {images["manifest_sha256"]}')


def export(source, dest):
    images, archive = (json.loads((source / name).read_text(encoding="utf-8"))
                       for name in ("images.json", "archive.json"))
    write_tables(images, archive, dest)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="folder containing images.json and archive.json")
    parser.add_argument("dest", type=Path, help="new folder under benchmark/")
    args = parser.parse_args()
    try:
        export(args.source, args.dest)
    except (OSError, KeyError, ValueError) as error:
        parser.error(str(error))
