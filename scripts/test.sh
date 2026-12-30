#!/bin/bash
# Run after scripts/build.sh. Use generated fixtures only.
set -euo pipefail
cd "$(dirname "$0")/.."
export SHC_CLI="$PWD/build/bin/shc"
export SHPACK_CLI="$PWD/build/bin/shpack"
export PYTHONDONTWRITEBYTECODE=1
cmp <("$SHC_CLI" --formats) <("$SHPACK_CLI" --formats)
cmp "$SHPACK_CLI" "src/archive/Mica Archive.app/Contents/MacOS/shpack"
python3 -B scripts/benchmarks/menu_scores.py --check
python3 -B scripts/benchmarks/summary.py --check
for t in test_convert test_parity test_menu test_shc test_optimize test_nested test_archive_edges; do
    python3 "src/archive/tests/$t.py"
done
for t in test_predict test_formats test_jpeg_exact test_gpu; do
    "./src/archive/tests/$t.sh"
done
if [[ "$*" == *--large* ]]; then python3 src/archive/tests/test_large_images.py; fi

work=$(mktemp -d -t mica-tests)
trap 'rm -r "$work"' EXIT
clang++ -std=c++17 -O3 -ffp-contract=off -Wall -Wextra -Werror \
    src/archive/tests/test_mgd.cpp src/decoder/libshc.a -lz -Wl,-dead_strip -o "$work/test_mgd"
"$work/test_mgd"
HOME="$work" ./scripts/install-cli.sh --bin-dir "$work/cli" >/dev/null
[[ -x "$work/cli/shc" && -x "$work/cli/shpack" ]]
HOME="$work" ./scripts/install-cli.sh --apps-dir "$PWD/src" --bin-dir "$work/studio" >/dev/null
[[ -x "$work/studio/shc" && ! -e "$work/studio/shpack" ]]
if [[ "$*" != *--gui* ]]; then exit 0; fi

mkdir -p "$work/first" "$work/second"
python3 - "$work/input.png" <<'PY'
import sys
from PIL import Image
im = Image.new('RGBA', (320, 240), (36, 110, 140, 255))
im.putpixel((10, 10), (200, 60, 20, 0))
im.save(sys.argv[1])
PY
"$SHC_CLI" pack fusion "$work/input.png" "$work/original.shc"
for i in {1..10}; do cp "$work/original.shc" "$work/first/$i.shc"; done
for i in {1..8}; do cp "$work/original.shc" "$work/second/$i.shc"; done
"$SHPACK_CLI" pack "$work/sample.shpack" "$work/first" "$work/second"
./src/archive/build-gui.sh --test "$work/sample.shpack"
./src/image/build-mac.sh --test-viewer "$work/first/6.shc" "$work/second/1.shc"
