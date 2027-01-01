#!/bin/bash
# Run after scripts/build.sh. Use generated fixtures only.
set -euo pipefail
cd "$(dirname "$0")/.."
export SHC_CLI="$PWD/build/bin/shc"
export SHPACK_CLI="$PWD/build/bin/shpack"
export PYTHONDONTWRITEBYTECODE=1
cmp <("$SHC_CLI" --formats) <("$SHPACK_CLI" --formats)
cmp "$SHPACK_CLI" "build/macos/archive/Mica Archive.app/Contents/MacOS/shpack"
python3 -B scripts/benchmarks/menu_scores.py --check
python3 -B scripts/benchmarks/summary.py --check
for t in test_commands test_convert test_parity test_menu test_shc test_optimize test_nested test_archive_edges; do
    python3 "tests/integration/$t.py"
done
for t in test_predict test_formats test_jpeg_exact; do
    "./tests/archive/$t.sh"
done
./tests/gpu/test_gpu.sh
if [[ "$*" == *--large* ]]; then python3 tests/integration/test_large_images.py; fi

work=$(mktemp -d -t mica-tests)
trap 'rm -r "$work"' EXIT
clang++ -std=c++17 -O3 -ffp-contract=off -Wall -Wextra -Werror \
    tests/gpu/test_mgd.cpp src/decoder/libshc.a -lz -Wl,-dead_strip -o "$work/test_mgd"
"$work/test_mgd"
clang++ -std=c++17 -O2 -Wall -Wextra -Werror tests/gpu/gsc_png_metadata.cpp -o "$work/gsc_png_metadata"
"$work/gsc_png_metadata"
clang++ -std=c++17 -O2 -Wall -Wextra -Werror tests/gpu/gsc_png_export.cpp -lz -o "$work/gsc_png_export"
"$work/gsc_png_export"
clang++ -std=c++17 -O2 -Wall -Wextra -Werror tests/gpu/gsc_source_layout.cpp -o "$work/gsc_source_layout"
"$work/gsc_source_layout"
clang++ -std=c++17 -O2 -Wall -Wextra -Werror tests/gpu/gsc_bmp_layout.cpp -o "$work/gsc_bmp_layout"
"$work/gsc_bmp_layout"
clang++ -std=c++17 -O2 -Wall -Wextra -Werror tests/gpu/gsc_tiff_layout.cpp -o "$work/gsc_tiff_layout"
python3 -B tests/cuda/test_tiff_native.py --host-parser "$work/gsc_tiff_layout"
HOME="$work" ./scripts/install-cli.sh --bin-dir "$work/cli" >/dev/null
[[ -x "$work/cli/shc" && -x "$work/cli/shpack" && -x "$work/cli/mica" ]]
"$work/cli/mica" --help
HOME="$work" ./scripts/install-cli.sh --apps-dir "$PWD/build/macos/studio" --bin-dir "$work/studio" >/dev/null
[[ -x "$work/studio/shc" && ! -e "$work/studio/shpack" ]]
if [[ $(cat VERSION) == 2.* ]]; then
    # Test the same helper the single-app installer delivers. Isolate the
    # lookup from any older copies in /Applications and the user's PATH.
    appdir="$PWD/build/macos/mica"
    cmp build/bin/mica "$appdir/Mica.app/Contents/Helpers/mica"
    ./scripts/install-cli.sh --apps-dir "$appdir" --bin-dir "$work/v2" mica >/dev/null
    "$work/v2/mica" --help
    mkdir "$work/plain"
    printf 'exact bytes\n' > "$work/plain/member.txt"
    "$work/v2/mica" pack --backend cpu "$work/archive.gsa" "$work/plain"
    build/bin/mica unpack --backend cpu "$work/archive.gsa" "$work/restored"
    cmp "$work/plain/member.txt" "$work/restored/member.txt"
fi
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
./scripts/macos/build-archive-gui.sh --test "$work/sample.shpack"
./scripts/macos/build-studio.sh --test-viewer "$work/first/6.shc" "$work/second/1.shc"
