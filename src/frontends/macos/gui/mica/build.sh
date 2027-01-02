#!/bin/bash
# Build one standalone native window. No runtime CLI or source-tree dependency.
set -euo pipefail
if [[ "${1:-}" == --test && $# -ne 4 ]]; then
    echo "Usage: $0 --test FIXTURES NEW_OUTPUT BACKEND" >&2
    exit 2
fi
cd "$(dirname "$0")/../../../../.."
test "$(uname -sm)" = 'Darwin arm64'
export MACOSX_DEPLOYMENT_TARGET=26.0
ui=src/frontends/macos/gui/mica
outdir="$PWD/build/macos/mica"
tmp="$outdir/obj"
mkdir -p "$tmp"
export MICA_JXL_DIR="${MICA_JXL_DIR:-$PWD/build/jxl}"
export SHPACK_ZNG_DIR="${SHPACK_ZNG_DIR:-$outdir/zng-build}"
if [[ ! -f src/decoder/libshc.a || -n "$(find src/decoder src/engine -type f \( -name '*.cpp' -o -name '*.hpp' -o -name '*.h' \) -newer src/decoder/libshc.a -print -quit)" ]]; then
    ./src/decoder/build-mac.sh
fi
webp=$(brew --prefix webp); zst=$(brew --prefix zstd)
jpg=$(brew --prefix jpeg-turbo); png=$(brew --prefix libpng)
cat "$webp/COPYING" "$zst/LICENSE" "$png/LICENSE" > "$outdir/THIRD-PARTY.txt"
source scripts/macos/build-zng.sh
source scripts/macos/gsc-metal.sh
embed_gsc_metal "$tmp"
src/decoder/weights.sh > "$tmp/weights.inc"
flags=(-std=c++17 -Os -DNDEBUG -ffp-contract=off -mmacosx-version-min=26.0 -fobjc-arc -fblocks -Wall -Wextra
       -DMICA_GSC_CPU -DMICA_METAL -DSHP_PNG_NG -DSH_METAL -I"$tmp" -I"$gsc" -Isrc/engine/common -Isrc/engine -Isrc/decoder
       -I"$ui" -I"$ng" -I"$webp/include" -I"$zst/include" -I"$jpg/include" -I"$png/include"
       ${gsc_simd_flags[@]+"${gsc_simd_flags[@]}"})
# Compile the shared viewer API directly. Old files use the existing archive reader
# and C decoder. No new-file operation links a first-generation CLI entry point.
units=("${gsc_core[@]}" "${gsc_spd2[@]}" "$gsc/gsa1.cpp"
       src/engine/archive/container/{shpack,catalog,index,reader,image_records}.cpp
       src/engine/archive/formats/{png_ng,formats,jpeg_exact,png_recipe,webp_recipe}.cpp
       src/engine/archive/layers/{layers,tiles}.cpp
       src/engine/image/input/{convert,png,jpeg,webp,bmp,heif,gif}.cpp
       src/engine/platform/macos/imageio.mm src/engine/image/services/archive.cpp
       src/engine/gpu/metal/{metal,gpu_metal}.mm src/engine/image/codecs/{pyramid,parallel_pyramid}.cpp)
libs=(src/decoder/libshc.a "$ng/libz-ng.a" "$png/lib/libpng.a" "$webp/lib/libwebp.a"
      "$webp/lib/libsharpyuv.a" "$zst/lib/libzstd.a" -framework Cocoa -framework ImageIO
      -framework CoreGraphics -framework QuartzCore -framework UniformTypeIdentifiers -framework Metal -lz -Wl,-dead_strip)
# Cache only the shared objects, keyed by their sources, headers, shaders and flags.
stamp=$({ printf '%s\n' "${flags[@]}"; xcrun clang++ --version; shasum -a 256 "${units[@]}" "$tmp/gsc_metal.inc" "$tmp/weights.inc"
         find src/engine -type f \( -name '*.h' -o -name '*.hpp' -o -name '*.inc' -o -name '*.cuh' \) -print | LC_ALL=C sort | while read -r path; do cat "$path"; done
       } | shasum -a 256 | cut -d' ' -f1)
objects=()
jobs=()
flush() {
    local result=0
    for pid in "${jobs[@]}"; do wait "$pid" || result=$?; done
    jobs=()
    return "$result"
}
for file in "${units[@]}"; do
    obj="$tmp/${file//\//_}.o"
    objects+=("$obj")
    if [[ ! -f "$obj" || ! -f "$tmp/stamp" || "$(cat "$tmp/stamp")" != "$stamp" ]]; then
        clang++ "${flags[@]}" -c "$file" -o "$obj" &
        jobs+=("$!")
        if (( ${#jobs[@]} == 4 )); then flush; fi
    fi
done
if (( ${#jobs[@]} )); then flush; fi
echo "$stamp" > "$tmp/stamp"
if [[ "${1:-}" == --objects ]]; then exit 0; fi
scratch=$(mktemp -d "$outdir/.stage.XXXXXX")
trap 'rm -rf "$scratch"' EXIT
bundle="Mica.app"
if [[ "${1:-}" == --test ]]; then flags+=(-DMC_GUI_TEST=1 -Itests/macos); bundle='MicaTest.app'; fi
app="$scratch/$bundle"; res="$app/Contents/Resources"
mkdir -p "$app/Contents/MacOS" "$res"
cp "$ui/Info.plist" "$app/Contents/Info.plist"
version=$(cat VERSION)
if [[ "$version" == 2.* ]]; then
    plutil -replace CFBundleShortVersionString -string "${version%%-*}" "$app/Contents/Info.plist"
    plutil -replace CFBundleVersion -string "${version%%-*}" "$app/Contents/Info.plist"
    plutil -insert MicaVersion -string "$version" "$app/Contents/Info.plist"
fi
if [[ -n "${MICA_RELEASE_CLI:-}" && "$bundle" == Mica.app ]]; then
    # On case-insensitive volumes the GUI binary Mica and CLI mica must
    # live in separate directories. Seal the signed helper with the app.
    test -x "$MICA_RELEASE_CLI"
    codesign --verify --strict "$MICA_RELEASE_CLI"
    mkdir -p "$app/Contents/Helpers"
    cp "$MICA_RELEASE_CLI" "$app/Contents/Helpers/mica"
fi
if [[ "$bundle" == MicaTest.app ]]; then
    plutil -replace CFBundleName -string MicaTest "$app/Contents/Info.plist"
    plutil -replace CFBundleDisplayName -string "Mica UI Tests" "$app/Contents/Info.plist"
    plutil -replace CFBundleIdentifier -string io.github.tianqijia.mica.desktop.tests "$app/Contents/Info.plist"
    plutil -remove CFBundleDocumentTypes "$app/Contents/Info.plist"
    plutil -remove UTExportedTypeDeclarations "$app/Contents/Info.plist"
fi
plutil -lint "$app/Contents/Info.plist"
./scripts/bundle-notices.sh "$res" "$outdir/THIRD-PARTY.txt"
./scripts/mac-icon.sh assets/mica-archive.svg "$scratch/Mica.iconset" "$res/Mica.icns"
clang++ "${flags[@]}" "$ui"/*.mm "${objects[@]}" "${libs[@]}" -o "$app/Contents/MacOS/Mica"
codesign --force --sign - "$app"
codesign --verify --strict --deep "$app"
# The driver needs fixtures and exits on completion. Never publish it next to
# the user-facing app. The EXIT trap removes it even after a failed test.
if [[ "$bundle" == MicaTest.app ]]; then
    shift
    "$app/Contents/MacOS/Mica" "$@"
    exit 0
fi
dest="$outdir/$bundle"
if [[ -e "$dest" || -L "$dest" ]]; then
    [[ ! -L "$dest" ]] || exit 3
    previousID=$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$dest/Contents/Info.plist")
    [[ "$previousID" == io.github.tianqijia.mica.desktop ]] || exit 3
    mv "$dest" "$scratch/previous.app"
fi
if ! mv "$app" "$dest"; then [[ ! -d "$scratch/previous.app" ]] || mv "$scratch/previous.app" "$dest"; exit 1; fi
echo "$dest"
