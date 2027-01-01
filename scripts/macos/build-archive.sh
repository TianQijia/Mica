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
backend_libs=()
case "${SHPACK_BACKEND:-metal}" in
  metal) backend=(src/engine/gpu/metal/{gpu_metal,learn,metal}.mm)
    backend_flags=(-DSH_METAL -DMICA_METAL)
    backend_libs=(-framework Metal)
    source scripts/macos/gsc-metal.sh
    embed_gsc_metal "$tmp"
    if [[ "${SHPACK_METAL_ZSTD:-1}" == 1 ]]; then
      # Metal compiles a single source string at runtime. Embed the same
      # match finder that the Windows compiler includes directly.
      { printf 'R"match(\n'; cat src/engine/gpu/common/gpu_zstd_match.inc; printf '\n)match"\n'; } > "$tmp/gpu_zstd_match_string.inc"
      backend_flags+=(-DSHP_ZSTD_METAL)
      backend+=(src/engine/gpu/common/gpu_zstd.cpp src/engine/gpu/metal/zstd_metal.mm)
    fi ;;
  cpu) backend=(src/engine/gpu/common/gpu_none.cpp)
    backend_flags=()
    source scripts/macos/gsc-common.sh ;;

  *) echo 'SHPACK_BACKEND should be metal or cpu' >&2; exit 2 ;;
esac
# Build the shared archive and GSC objects once. Keep the launcher and CLI
# defines out of the objects linked by the viewer tests.
flags=(-std=c++17 -Os -DNDEBUG -ffp-contract=off -fvisibility=hidden -fvisibility-inlines-hidden
       "-DMICA_VERSION=\"$(<VERSION)\""
       -mmacosx-version-min=26.0 -Wall -Wextra -fobjc-arc -I"$webp/include" -I"$zst/include"
       -DSHP_PNG_NG -DMICA_GSC_CPU -I"$ng" -I"$png/include" -I"$jpg/include" -I"$tmp"
       ${backend_flags[@]+"${backend_flags[@]}"} ${gsc_simd_flags[@]+"${gsc_simd_flags[@]}"})
units=("${backend[@]}" "${gsc_core[@]}" "${gsc_spd2[@]}" "$gsc/gsa1.cpp"
       src/engine/image/services/{archive,core}.cpp src/engine/image/codecs/{pyramid,parallel_pyramid}.cpp
       src/engine/archive/container/{shpack,catalog,index,reader,image_records}.cpp
       src/engine/archive/packing/{input,writer,blocks,images}.cpp src/engine/archive/formats/png_ng.cpp
       src/engine/image/input/{convert,png,jpeg,webp,bmp,heif,gif}.cpp src/engine/platform/macos/imageio.mm
       src/engine/archive/formats/{jpeg_exact,formats,png_recipe,webp_recipe}.cpp
       src/engine/archive/layers/{layers,tiles}.cpp)
libs=(${backend_libs[@]+"${backend_libs[@]}"} -framework CoreFoundation -framework Foundation -framework CoreGraphics -framework ImageIO
      src/decoder/libshc.a "$ng/libz-ng.a" "$png/lib/libpng.a" "$webp/lib/libwebp.a"
      "$webp/lib/libsharpyuv.a" "$zst/lib/libzstd.a" -lz -Wl,-dead_strip)
pids=()
join_units() {
    local pid status=0
    for pid in "${pids[@]}"; do wait "$pid" || status=$?; done
    pids=()
    return "$status"
}
for unit in "${units[@]}"; do
    clang++ "${flags[@]}" -c "$unit" -o "$tmp/${unit//\//_}.o" &
    pids+=("$!")
    if ((${#pids[@]}==4)); then join_units; fi
done
if ((${#pids[@]})); then join_units; fi
build_tool() {
    local out="$1"
    shift
    clang++ "${flags[@]}" "$@" "$tmp"/*.o "${libs[@]}" -o "$tmp/tool"
    strip -x "$tmp/tool"
    codesign --force --sign - "$tmp/tool"
    # Never follow a command-line symlink into an existing signed app bundle.
    cp "$tmp/tool" "$out.new"
    mv -f "$out.new" "$out"
    otool -L "$out"
    wc -c "$out"
}
cli=(src/frontends/cli/{archive_commands,archive_output,gsc_commands,gsa_commands}.cpp)
out="${SHPACK_OUT:-$outdir/shpack}"
bin="${MICA_BINDIR:-$(dirname "$out")}"
mkdir -p "$bin"
build_tool "$out" -DMICA_ARCHIVE src/frontends/macos/cli/archive_main.cpp "${cli[@]}"
build_tool "$bin/mica" -DMICA_UNIFIED src/frontends/cli/{mica_commands,image_commands}.cpp "${cli[@]}"
if [[ "${MICA_VIEWER_TESTS:-0}" == 1 ]]; then
    for name in gsc_viewer gsa_viewer viewer_lifetime; do
        build_tool "$bin/test_$name" "tests/cross_platform/$name.cpp"
    done
fi
