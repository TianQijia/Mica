#!/bin/bash
# Run before signing. Take license texts from the libraries used for this build.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
res="$1"
cp "$root/LICENSE" "$res/LICENSE.txt"
cp "$root/docs/PROVENANCE.md" "$res/"
jpeg=$(brew --prefix jpeg-turbo)
png=$(brew --prefix libpng)
webp=$(brew --prefix webp)
jxl=${MICA_JXL_DIR:-"$root/build/jxl"}

# Resolve each Homebrew opt symlink to the actual keg, including its revision.
version() {
    (cd -P "$1" && basename "$PWD")
}

{
    echo 'This software is based in part on the work of the Independent JPEG Group.'
    echo "libjpeg-turbo $(version "$jpeg")"
    echo "libpng $(version "$png")"
    echo "WebP $(version "$webp")"
    echo 'zlib (macOS)'
    if [[ $# -gt 1 ]]; then
        echo "Zstandard $(version "$(brew --prefix zstd)")"
        echo 'zlib-ng 2.2.4'
    fi
    echo
    cat "$jpeg/LICENSE.md" "$jpeg/share/doc/libjpeg-turbo/README.ijg" "$root/src/decoder/ZLIB-LICENSE.txt"
    cat "$jxl/THIRD-PARTY.txt"
    if [[ $# -gt 1 ]]; then
        # Archive's build collected WebP, Zstandard, PNG and zlib-ng notices.
        test -s "$2"
        cat "$2"
    else
        cat "$webp/COPYING" "$png/LICENSE"
    fi
} > "$res/THIRD-PARTY.txt"
