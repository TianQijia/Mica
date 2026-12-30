"""Render the shared application mark for Explorer and Win32 controls."""
from io import BytesIO
from pathlib import Path
import sys

from PIL import Image
from resvg_py import svg_to_bytes

source, dest = map(Path, sys.argv[1:])
png = svg_to_bytes(svg_path=str(source), width=1024, height=1024, skip_system_fonts=True)
with Image.open(BytesIO(png)) as icon:
    icon.save(dest, format="ICO", sizes=[(n, n) for n in (16, 20, 24, 32, 40, 48, 64, 96, 128, 256)])
