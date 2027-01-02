#!/bin/bash
# Only developers need the C++ toolchain and static image libraries.
set -eu
cd "$(dirname "$0")/../.."
name='Mica Studio'
case "${SHC_BACKEND:-metal}" in
  metal) backend=(-DSH_METAL); gpu_units=(src/engine/gpu/metal/{metal,learn}.mm); gpu_libs=(-framework Metal)
    gsc_backend=(-DMICA_GSC_CPU -DMICA_METAL) ;;
  # The C decoder already supplies the legacy GPU-only trainer's
  # unavailable result. SPD2 uses its own native weighted solver.
  cpu) backend=(-DMICA_GSC_CPU); gpu_units=(src/engine/gpu/common/gpu_none.cpp src/decoder/decode.cpp); gpu_libs=()
    gsc_backend=()
    MICA_BINDIR=${MICA_BINDIR:-"$PWD/build/cpu/bin"} ;;
  *) echo 'SHC_BACKEND should be metal or cpu' >&2; exit 2 ;;
esac
scratch=$(mktemp -d -t shbuild)
trap 'rm -r "$scratch"' EXIT
app="$scratch/$name.app"
webp=$(brew --prefix webp)
png=$(brew --prefix libpng)
jpg=$(brew --prefix jpeg-turbo)
jxl=${MICA_JXL_DIR:-"$PWD/build/jxl"}
[[ -f "$jxl/libmica-jxl.a" ]] || ./scripts/build-jxl.sh "$jxl"
if [[ "${SHC_BACKEND:-metal}" == metal ]]; then
  mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
  ./scripts/bundle-notices.sh "$app/Contents/Resources"
  cp src/frontends/macos/gui/studio/AppInfo.plist "$app/Contents/Info.plist"
  ./scripts/mac-icon.sh assets/mica-studio.svg "$scratch/Mica.iconset" "$app/Contents/Resources/Mica.icns"
fi
{
  echo "static const unsigned char pyramidWeights[]={"
  xxd -i < src/engine/image/models/pyramid.bin
  echo "};"
  echo "static const unsigned char contextWeights[]={"
  xxd -i < src/engine/image/models/extended.bin
  echo "};"
} > "$scratch/weights.inc"
# Reuse the same compiled backend in AppKit and in the pre-install tests.
flags=(-std=c++17 -O3 -ffp-contract=off -fobjc-arc -fblocks -DNDEBUG "${backend[@]}"
       "-DMICA_VERSION=\"$(<VERSION)\""
       -I"$jxl/include" -DJXL_STATIC_DEFINE -DJXL_THREADS_STATIC_DEFINE -DJXL_CMS_STATIC_DEFINE
       -mmacosx-version-min=26.0 -I"$scratch" -I"$webp/include" -I"$png/include" -I"$jpg/include")
libs=("$webp/lib/libwebp.a" "$webp/lib/libsharpyuv.a" "$jxl/libmica-jxl.a" "$jpg/lib/libturbojpeg.a" "$png/lib/libpng.a" -lz
      -framework Foundation -framework Cocoa ${gpu_libs[@]+"${gpu_libs[@]}"} -framework UniformTypeIdentifiers
      -framework ImageIO -framework CoreGraphics -Wl,-dead_strip)
codecs=src/engine/image/codecs
units=(src/engine/image/input/{convert,png,jpeg,webp,bmp,heif,gif}.cpp
       src/engine/platform/macos/imageio.mm
       src/engine/image/services/core.cpp "${gpu_units[@]}"
       "$codecs"/{pyramid,parallel_pyramid,context,dense,chroma,turbo,fitted,prism,best,fusion,dict,quickchroma}.cpp
       src/engine/image/services/archive.cpp "$codecs/graph.cpp"
       "$codecs"/{vivid,hue,speed,jxl,webp}.cpp)
if [[ "${1:-}" != "--benchmark" ]]; then units+=(src/frontends/cli/image_commands.cpp); fi
pids=()
finish_jobs() {
  local failed=0
  for pid in "${pids[@]}"; do wait "$pid" || failed=$?; done
  pids=()
  return "$failed"
}
for unit in "${units[@]}"; do
  # Preserve the directory in the object name. Reading WebP and encoding
  # the WBP1 pixel stream intentionally use separate webp.cpp files.
  clang++ "${flags[@]}" -c "$unit" -o "$scratch/${unit//\//_}.o" &
  pids+=("$!")
  if ((${#pids[@]}==4));then finish_jobs; fi
done
if ((${#pids[@]})); then finish_jobs; fi
# The preview belongs to the standalone CLI and the in-process benchmark.
# Keep the AppKit executable and C decoder on their existing entry points.
if [[ "${1:-}" == "--benchmark" || -n "${MICA_BINDIR:-}" ]]; then
  if [[ "${SHC_BACKEND:-metal}" == cpu ]]; then
    source scripts/macos/gsc-common.sh
  else
    source scripts/macos/gsc-metal.sh
    embed_gsc_metal "$scratch"
  fi
  gsc_core+=("${gsc_spd2[@]}")
fi
if [[ "${1:-}" == "--benchmark" ]]; then
  mkdir -p "${MICA_BINDIR:-build/bin}"
  clang++ "${flags[@]}" ${gsc_backend[@]+"${gsc_backend[@]}"} ${gsc_simd_flags[@]+"${gsc_simd_flags[@]}"} "${gsc_core[@]}" "${gsc_cpu_source[@]}" ./scripts/benchmarks/image.mm "$scratch"/*.o "${libs[@]}" -o "${MICA_BINDIR:-build/bin}/mica-bench"
  exit
fi
if [[ "${1:-}" == "--test-viewer" ]]; then
  clang++ "${flags[@]}" tests/macos/viewer_test.mm "$scratch"/*.o "${libs[@]}" -o "$scratch/test"
  "$scratch/test" "$2" "$3"
  exit $?
fi
if [[ -n "${MICA_BINDIR:-}" ]]; then
  mkdir -p "$MICA_BINDIR"
  clang++ "${flags[@]}" ${gsc_backend[@]+"${gsc_backend[@]}"} ${gsc_simd_flags[@]+"${gsc_simd_flags[@]}"} "${gsc_core[@]}" "${gsc_cpu_source[@]}" src/frontends/cli/gsc_commands.cpp \
    src/frontends/macos/cli/cli.mm "$scratch"/*.o "${libs[@]}" -o "$MICA_BINDIR/shc"
  strip -x "$MICA_BINDIR/shc"
  codesign --force --sign - "$MICA_BINDIR/shc"
fi
if [[ "${SHC_BACKEND:-metal}" == cpu ]]; then exit 0; fi
bin="$app/Contents/MacOS/$name"
clang++ "${flags[@]}" src/frontends/macos/gui/studio/app.mm "$scratch"/*.o "${libs[@]}" -o "$bin"
plutil -replace CFBundleDocumentTypes.1.LSItemContentTypes -json "$("$bin" --image-types-json)" "$app/Contents/Info.plist"
"$bin" --cli --formats
strip -x "$app/Contents/MacOS/$name"
codesign --force --sign - "$app"
codesign --verify --strict "$app"
if [[ "${1:-}" == "--stage" ]]; then
  [[ -n "${2:-}" && ! -e "$2" ]] || exit 3
  ditto "$app" "$2"
  codesign --verify --strict "$2"
  exit
fi
mkdir -p build/macos/studio
cd build/macos/studio
if [[ -e "$name.app" ]];then
  [[ -f "$name.app/Contents/Info.plist" && $(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$name.app/Contents/Info.plist") == io.github.tianqijia.mica.studio ]] || exit 3
  mv "$name.app" "$scratch/old.app"
fi
if ! ditto "$app" "$name.app"; then
  if [[ -d "$scratch/old.app" ]]; then ditto "$scratch/old.app" "$name.app";fi
  exit 4
fi
otool -L "$name.app/Contents/MacOS/$name"
