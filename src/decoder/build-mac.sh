#!/bin/bash
# Build with Apple clang and the same static codecs as the desktop tools.
set -euo pipefail
cd "$(dirname "$0")"
source ./sources.sh
jpg=${JPEG_TURBO_PREFIX:-$(brew --prefix jpeg-turbo)}
webp=$(brew --prefix webp)
jxl=${MICA_JXL_DIR:-"$PWD/../../build/jxl"}
[[ -f "$jxl/libmica-jxl.a" ]] || ../../scripts/build-jxl.sh "$jxl"
libs=("$jpg/lib/libturbojpeg.a" "$jxl/libmica-jxl.a" "$webp/lib/libwebp.a" "$webp/lib/libsharpyuv.a")
work=$(mktemp -d -t shc-native)
trap 'rm -r "$work"' EXIT
./weights.sh > "$work/weights.inc"
flags=(-std=c++17 -O3 -DNDEBUG -ffp-contract=off -fvisibility=hidden
       -fvisibility-inlines-hidden -I"$work" -I"$jpg/include" -I"$webp/include" -I"$jxl/include"
       -DJXL_STATIC_DEFINE -DJXL_THREADS_STATIC_DEFINE -DJXL_CMS_STATIC_DEFINE)
cat > "$work/exports" <<'API'
_shc_info
_shc_decode
_shc_decode_rgba
API
# Compile in bounded groups. Wait on each PID so an early compiler failure
# cannot silently produce an incomplete library.
pids=()
join_group() {
    local pid status=0
    for pid in "${pids[@]}"; do wait "$pid" || status=$?; done
    pids=()
    return "$status"
}
for src in "${sources[@]}"; do
    obj="$work/$(basename "$src" .cpp).o"
    clang++ "${flags[@]}" -c "$src" -o "$obj" &
    pids+=("$!")
    if (( ${#pids[@]} == 4 )); then join_group; fi
done
if (( ${#pids[@]} )); then join_group; fi
clang++ -dynamiclib "$work"/*.o "${libs[@]}" -lz \
    -Wl,-dead_strip -Wl,-exported_symbols_list,"$work/exports" \
    -install_name @rpath/libshc.dylib -compatibility_version 1 -current_version 1.3 \
    -o "$work/libshc.dylib"
strip -x "$work/libshc.dylib"
codesign -s - -f "$work/libshc.dylib"
codesign --verify --strict "$work/libshc.dylib"
# A standalone archive contains all codec dependencies, leaving only system
# libraries. Consumers can link with clang++ and -lz -Wl,-dead_strip.
xcrun libtool -static -o "$work/libshc.a" "$work"/*.o "${libs[@]}"
cat "$jxl/THIRD-PARTY.txt" "$webp/COPYING" > LICENSE-jxl-webp.txt
cp "$jpg/LICENSE.md" LICENSE-turbojpeg.md
cp "$jpg/share/doc/libjpeg-turbo/README.ijg" README.ijg
mv "$work/libshc.a" "$work/libshc.dylib" .
otool -L libshc.dylib
nm -gU libshc.dylib
