#!/bin/bash
# Only developers need the C++ toolchain and the three static image libraries.
set -eu
cd "$(dirname "$0")"
name='Mica Studio'
scratch=$(mktemp -d -t shbuild)
trap 'rm -r "$scratch"' EXIT
app="$scratch/$name.app"
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
webp=$(brew --prefix webp)
png=$(brew --prefix libpng)
jpg=$(brew --prefix jpeg-turbo)
cp ../../LICENSE "$app/Contents/Resources/LICENSE.txt"
cp ../../docs/PROVENANCE.md ../decoder/THIRD-PARTY.txt "$app/Contents/Resources/"
cp native/AppInfo.plist "$app/Contents/Info.plist"
icons="$scratch/Stamp.iconset"
mkdir -p "$icons"
for n in 16 32 128 256 512; do
  sips -s format png -z "$n" "$n" ../../assets/stamp.svg --out "$icons/icon_${n}x${n}.png" >/dev/null
  sips -s format png -z "$((n*2))" "$((n*2))" ../../assets/stamp.svg --out "$icons/icon_${n}x${n}@2x.png" >/dev/null
done
iconutil -c icns "$icons" -o "$app/Contents/Resources/Stamp.icns"
cp "$webp/COPYING" "$app/Contents/Resources/LIBWEBP-LICENSE.txt"
cp "$png/LICENSE" "$app/Contents/Resources/LIBPNG-LICENSE.txt"
cp "$jpg/LICENSE.md" "$app/Contents/Resources/JPEG-TURBO-LICENSE.md"
cp "$jpg/share/doc/libjpeg-turbo/README.ijg" "$app/Contents/Resources/README.ijg"
{
  echo "static const unsigned char pyramidWeights[]={"
  xxd -i < models/pyramid.bin
  echo "};"
  echo "static const unsigned char contextWeights[]={"
  xxd -i < models/extended.bin
  echo "};"
} > "$scratch/weights.inc"
# Reuse the same compiled backend in AppKit and in the pre-install tests.
flags=(-std=c++17 -O3 -ffp-contract=off -fobjc-arc -fblocks -DNDEBUG -DSH_METAL
       -mmacosx-version-min=26.0 -I"$scratch" -I"$webp/include" -I"$png/include" -I"$jpg/include")
libs=("$webp/lib/libwebpdecoder.a" "$jpg/lib/libturbojpeg.a" "$png/lib/libpng.a" -lz
      -framework Foundation -framework Cocoa -framework Metal -framework UniformTypeIdentifiers
      -framework ImageIO -framework CoreGraphics -Wl,-dead_strip)
units=(../archive/convert.mm native/core.cpp native/metal.mm native/pyramid.cpp native/context.cpp
       native/dense.cpp native/chroma.cpp native/turbo.cpp native/fitted.cpp native/prism.cpp
       native/best.cpp native/fusion.cpp native/dict.cpp native/quickchroma.cpp native/archive.cpp
       native/graph.cpp native/learn.mm native/vivid.cpp native/hue.cpp native/speed.cpp)
pids=()
finish_jobs() {
  local failed=0
  for pid in "${pids[@]}"; do wait "$pid" || failed=$?; done
  pids=()
  return "$failed"
}
for unit in "${units[@]}"; do
  clang++ "${flags[@]}" -c "$unit" -o "$scratch/$(basename "$unit").o" &
  pids+=("$!")
  if ((${#pids[@]}==4));then finish_jobs; fi
done
if ((${#pids[@]})); then finish_jobs; fi
if [[ "${1:-}" == "--test-viewer" ]]; then
  clang++ "${flags[@]}" native/viewer_test.mm "$scratch"/*.o "${libs[@]}" -o "$scratch/test"
  "$scratch/test" "$2" "$3"
  exit $?
fi
if [[ -n "${MICA_BINDIR:-}" ]]; then
  mkdir -p "$MICA_BINDIR"
  clang++ "${flags[@]}" native/cli.mm "$scratch"/*.o "${libs[@]}" -o "$MICA_BINDIR/shc"
  strip -x "$MICA_BINDIR/shc"
  codesign --force --sign - "$MICA_BINDIR/shc"
fi
bin="$app/Contents/MacOS/$name"
clang++ "${flags[@]}" native/app.mm "$scratch"/*.o "${libs[@]}" -o "$bin"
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
cd ..
if [[ -e "$name.app" ]];then
  [[ -f "$name.app/Contents/Info.plist" && $(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$name.app/Contents/Info.plist") == io.github.tianqijia.mica.studio ]] || exit 3
  mv "$name.app" "$scratch/old.app"
fi
if ! ditto "$app" "$name.app"; then
  if [[ -d "$scratch/old.app" ]]; then ditto "$scratch/old.app" "$name.app";fi
  exit 4
fi
otool -L "$name.app/Contents/MacOS/$name"
