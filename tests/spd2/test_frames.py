"""Reference checks for native SPD2. The worker never includes a GPU driver."""
from pathlib import Path
import argparse
import hashlib
import json
import random
import struct
import subprocess
import sys
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "cuda"))
from image_reference import decode_image, independent_frames, fixtures, mutations


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("worker", type=Path)
    parser.add_argument("exchange", type=Path, nargs="*")
    args = parser.parse_args()

    def call(data, *extra, jobs=1, reject=False):
        r = subprocess.run([args.worker, str(jobs), *map(str, extra)], input=data, capture_output=True)
        if r.returncode != int(reject):
            raise AssertionError((extra, r.returncode, r.stderr.decode(errors="replace")))
        return r.stdout, r.stderr.decode()

    modes = set()
    verified = broken = fitted = 0
    for packet, w, h, c, pixels in independent_frames():
        assert call(packet)[0] == pixels
    for mode, w, h, c, pixels in fixtures():
        packet, log = call(pixels, w, h, c, w*c, int(mode == 3))
        assert struct.unpack_from("<I", packet, 4)[0] == mode, log
        assert decode_image(packet) == (w, h, c, pixels)
        assert call(pixels, w, h, c, w*c, int(mode == 3), jobs=4)[0] == packet
        verified += 1
        if mode == 5:
            assert "fits 1" in log and "samples 0 " not in log and "nonzero 0 " not in log
            print(log.strip(), flush=True)
            fitted += 1
        if mode not in modes:
            for bad in mutations(packet):
                call(bad, reject=True)
                broken += 1
            modes.add(mode)
    rng = random.Random(9171)
    for w,h in [(1,1),(31,32),(63,65),(64,64),(65,128),(127,129),(129,127),(509,67),(513,33)]:
        for c in (3,4):
            for pad in range(4):
                data = rng.randbytes(h*(w*c+pad))
                packed, _ = call(data,w,h,c,w*c+pad,0)
                modes.add(packed[4])
                assert call(packed,jobs=3)[0] == data
                verified += 1
    for k in (1, 2, 3, 4, 7, 16, 17, 127):
        raw = b"".join(bytes([i % k, (i % k)*3 % 256, 17, 0]) for i in range(31*33))
        packet, _ = call(raw,31,33,4,31*4,0)
        assert packet[4] == 2
        assert call(packet, jobs=2)[0] == raw
        modes.add(packet[4])
        verified += 1
    assert modes == {1,2,3,4,5} and fitted, modes
    print("CPU SPD2 native images", verified, "independent fixtures", 3,
          "fitted", fitted, "malformed rejected", broken, flush=True)
    for path in args.exchange:
        with zipfile.ZipFile(path) as z:
            items=json.loads(z.read("manifest.json"))["gsc"]
            for item in items:
                pixels, _ = call(z.read(item["frame"]))
                assert hashlib.sha256(pixels).hexdigest()==item["raw_sha256"]
            print(path.name, "read",len(items),"real GPU image frames")


if __name__ == "__main__":
    main()
