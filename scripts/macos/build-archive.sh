#!/bin/bash
# Pull the shared image codecs from the static decoder library.
set -euo pipefail
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d -t shpack)
trap 'rm -rf "$tmp"' EXIT
webp=$(brew --prefix webp); zst=$(brew --prefix zstd)
png=$(brew --prefix libpng); jpg=$(brew --prefix jpeg-turbo)
outdir=build/macos/archive
mkdir -p "$outdir"
cat "$webp/COPYING" "$zst/LICENSE" "$png/LICENSE" > "$outdir/THIRD-PARTY.txt"
source ./scripts/macos/build-zng.sh
src/decoder/weights.sh > "$tmp/weights.inc"
case "${SHPACK_BACKEND:-metal}" in
  metal) backend=(src/engine/gpu/metal/{gpu_metal,learn,metal}.mm -DSH_METAL -framework Metal)
    source scripts/macos/gsc-metal.sh
    embed_gsc_metal "$tmp"
    backend+=(-DMICA_METAL)
    if [[ "${SHPACK_METAL_ZSTD:-1}" == 1 ]]; then
      # Metal compiles a single source string at runtime. Embed the same
      # match finder that the Windows compiler includes directly.
      { printf 'R"match(\n'; cat src/engine/gpu/common/gpu_zstd_match.inc; printf '\n)match"\n'; } > "$tmp/gpu_zstd_match_string.inc"
      backend+=(-DSHP_ZSTD_METAL -I"$tmp" src/engine/gpu/common/gpu_zstd.cpp src/engine/gpu/metal/zstd_metal.mm)
    fi ;;
  cpu) backend=(src/engine/gpu/common/gpu_none.cpp)
    source scripts/macos/gsc-common.sh ;;

  *) echo 'SHPACK_BACKEND should be metal or cpu' >&2; exit 2 ;;
esac
backend+=(${gsc_simd_flags[@]+"${gsc_simd_flags[@]}"} -DMICA_ARCHIVE -DMICA_GSC_CPU src/frontends/cli/gsc_commands.cpp
          "${gsc_core[@]}" "${gsc_spd2[@]}" "${gsc_archive[@]}")
clang++ -std=c++17 -Os -DNDEBUG -ffp-contract=off -fvisibility=hidden -fvisibility-inlines-hidden \
  -mmacosx-version-min=26.0 -Wall -Wextra -I"$webp/include" -I"$zst/include" \
  -fobjc-arc -framework CoreFoundation -framework Foundation -framework CoreGraphics -framework ImageIO \
  -DSHP_PNG_NG -I"$ng" -I"$png/include" -I"$jpg/include" \
  -I"$tmp" src/engine/image/services/archive.cpp src/engine/image/codecs/{pyramid,parallel_pyramid}.cpp \
  src/frontends/macos/cli/archive_main.cpp src/frontends/cli/{archive_commands,archive_output}.cpp \
  src/engine/archive/container/{shpack,catalog,index,reader,image_records}.cpp \
  src/engine/archive/packing/{input,writer,blocks,images}.cpp src/engine/archive/formats/png_ng.cpp \
  src/engine/image/input/{convert,png,jpeg,webp,bmp,heif,gif}.cpp src/engine/platform/macos/imageio.mm \
  src/engine/archive/formats/{jpeg_exact,formats,png_recipe,webp_recipe}.cpp src/engine/archive/layers/{layers,tiles}.cpp \
  "${backend[@]}" src/decoder/libshc.a \
  "$ng/libz-ng.a" "$png/lib/libpng.a" "$webp/lib/libwebp.a" "$webp/lib/libsharpyuv.a" "$zst/lib/libzstd.a" \
  -lz -Wl,-dead_strip -o "$tmp/shpack"
strip -x "$tmp/shpack"
codesign --force --sign - "$tmp/shpack"
# Never follow the command-line symlink into an existing signed app bundle.
out="${SHPACK_OUT:-$outdir/shpack}"
cp "$tmp/shpack" "$out.new"
mv -f "$out.new" "$out"
otool -L "$out"
wc -c "$out"
