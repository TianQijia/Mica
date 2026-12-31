"""Feed the in-memory queue diagnostic using the normal QOI selection."""
import contextlib
import hashlib
import io
import struct
import sys
import tarfile
from PIL import Image
from benchmark_qoi import select

h = hashlib.sha256()
with tarfile.open("build/benchmarks/qoi_benchmark_suite.tar", "r:") as tar:
    with contextlib.redirect_stdout(sys.stderr):
        selected = select(tar, 12, True)
    for group, name, entry in selected:
        data = tar.extractfile(entry).read()
        h.update(f"{name}\t{len(data)}\t{hashlib.sha256(data).hexdigest()}\n".encode())
        with Image.open(io.BytesIO(data)) as image:
            rgba = image.convert("RGBA")
            if rgba.getextrema()[3] == (255, 255):
                rgba = rgba.convert("RGB")
            sys.stdout.buffer.write(struct.pack("<III", *rgba.size, len(rgba.mode)))
            sys.stdout.buffer.write(rgba.tobytes())
print("Manifest SHA-256", h.hexdigest(), file=sys.stderr)
if h.hexdigest() != "c6d8727ef67e0c15199c1fc6fe3bf6bda4e9e438fcd94c73b13c38b0dd20a80b":
    sys.exit("Different queue test inputs")
