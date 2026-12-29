#!/bin/bash
# Build only the codec and thread runner. Use libjxl's pinned dependencies
# without relying on the Homebrew shared libraries at runtime.
set -euo pipefail
export ZERO_AR_DATE=1
cd "$(dirname "$0")/.."
out=${1:-${MICA_JXL_DIR:-"$PWD/build/jxl"}}
mkdir -p "$out/downloads"
cd "$out"
out=$PWD
src="$out/libjxl-0.13.0"
build="$out/cmake"

fetch() {
    local repo=$1 ref=$2 sha=$3 dest=$4
    local file="downloads/${repo##*/}-$sha.tar.gz"
    if [[ ! -f "$file" ]]; then
        curl -fsSL --retry 2 "https://codeload.github.com/$repo/tar.gz/$ref" -o "$file.part"
        echo "$sha  $file.part" | shasum -a 256 -c -
        mv "$file.part" "$file"
    else
        echo "$sha  $file" | shasum -a 256 -c -
    fi
    if [[ ! -f "$dest/.source-$sha" ]]; then
        mkdir -p "$dest"
        tar -xzf "$file" -C "$dest" --strip-components 1
        touch "$dest/.source-$sha"
    fi
}

fetch libjxl/libjxl refs/tags/v0.13.0 24d18c9af2d1f5a17730b3f8d3f70a5c16e5ac303f5d9d5fe9dc00cf7ca82af2 "$src"
fetch google/highway refs/tags/1.2.0 7e0be78b8318e8bdbf6fa545d2ecb4c90f947df03f7aadc42c1967f019e63343 "$src/third_party/highway"
fetch google/brotli refs/tags/v1.2.1 98d35d11a78dc453aebb7d10c3748f3f73ff78c8267c0dc697b8631f67bf7e8f "$src/third_party/brotli"
fetch google/skcms 96d9171c94b937a1b5f0293de7309ac16311b722 9bb4b5bba0b7c04f6c2bce9ff713d61e23c9a20c4945161ae16290498ad74627 "$src/third_party/skcms"

cmake -S "$src" -B "$build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
    -DCMAKE_OSX_DEPLOYMENT_TARGET=26.0 -DBUILD_SHARED_LIBS=OFF -DBUILD_TESTING=OFF \
    -DJPEGXL_VERSION=0.13.0 -DJPEGXL_ENABLE_TOOLS=OFF -DJPEGXL_ENABLE_BENCHMARK=OFF \
    -DJPEGXL_ENABLE_EXAMPLES=OFF -DJPEGXL_ENABLE_DOXYGEN=OFF -DJPEGXL_ENABLE_MANPAGES=OFF \
    -DJPEGXL_ENABLE_JNI=OFF -DJPEGXL_ENABLE_SJPEG=OFF -DJPEGXL_ENABLE_OPENEXR=OFF \
    -DJPEGXL_ENABLE_SKCMS=ON -DJPEGXL_ENABLE_TCMALLOC=OFF
cmake --build "$build" --target jxl jxl_threads --parallel 5
mkdir -p include/jxl
cp "$build/lib/include/jxl/"*.h include/jxl/
xcrun libtool -static -o libmica-jxl.a "$build/lib/"libjxl{,_cms,_threads}.a \
    "$build/third_party/highway/libhwy.a" "$build/third_party/brotli/"libbrotli{enc,dec,common}.a
{
    echo 'libjxl 0.13.0'
    cat "$src/LICENSE" "$src/PATENTS"
    echo 'Highway 1.2.0'
    cat "$src/third_party/highway/LICENSE"
    echo
    cat "$src/third_party/highway/LICENSE-BSD3"
    echo
    echo 'Brotli 1.2.1'
    cat "$src/third_party/brotli/LICENSE"
    echo 'skcms 96d9171c94b937a1b5f0293de7309ac16311b722'
    cat "$src/third_party/skcms/LICENSE"
} > THIRD-PARTY.txt
