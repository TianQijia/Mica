#!/bin/bash
# Pull the shared image codecs from the static decoder library.
set -euo pipefail
cd "$(dirname "$0")"
tmp=$(mktemp -d -t shpack)
trap 'rm -rf "$tmp"' EXIT
webp=$(brew --prefix webp); zst=$(brew --prefix zstd)
png=$(brew --prefix libpng); jpg=$(brew --prefix jpeg-turbo)
cat "$webp/COPYING" "$zst/LICENSE" "$png/LICENSE" > THIRD-PARTY.txt
source ./build-zng.sh
../decoder/weights.sh > "$tmp/weights.inc"
case "${SHPACK_BACKEND:-metal}" in
  metal) backend=(gpu_metal.mm ../image/native/learn.mm ../image/native/metal.mm -DSH_METAL -framework Metal)
    if [[ "${SHPACK_METAL_ZSTD:-1}" == 1 ]]; then
      # Metal compiles a single source string at runtime. Embed the same
      # match finder that the Windows compiler includes directly.
      { printf 'R"match(\n'; cat gpu_zstd_match.inc; printf '\n)match"\n'; } > "$tmp/gpu_zstd_match_string.inc"
      backend+=(-DSHP_ZSTD_METAL -I"$tmp" gpu_zstd.cpp metal/zstd_metal.mm)
    fi ;;
  cpu)   backend=(gpu_none.cpp) ;;
  *) echo 'SHPACK_BACKEND should be metal or cpu' >&2; exit 2 ;;
esac
clang++ -std=c++17 -Os -DNDEBUG -ffp-contract=off -fvisibility=hidden -fvisibility-inlines-hidden \
  -mmacosx-version-min=26.0 -Wall -Wextra -I"$webp/include" -I"$zst/include" \
  -fobjc-arc -framework CoreFoundation -framework Foundation -framework CoreGraphics -framework ImageIO \
  -DSHP_PNG_NG -I"$ng" -I"$png/include" -I"$jpg/include" \
  -I"$tmp" ../image/native/archive.cpp ../image/native/pyramid.cpp \
  shpack.cpp png_ng.cpp convert.cpp imageio.mm jpeg_exact.cpp formats.cpp layers.cpp tiles.cpp "${backend[@]}" ../decoder/libshc.a \
  "$ng/libz-ng.a" "$png/lib/libpng.a" "$webp/lib/libwebp.a" "$webp/lib/libsharpyuv.a" "$zst/lib/libzstd.a" \
  -lz -Wl,-dead_strip -o "$tmp/shpack"
strip -x "$tmp/shpack"
codesign --force --sign - "$tmp/shpack"
# Never follow the command-line symlink into an existing signed app bundle.
out="${SHPACK_OUT:-shpack}"
cp "$tmp/shpack" "$out.new"
mv -f "$out.new" "$out"
otool -L "$out"
wc -c "$out"
