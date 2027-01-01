#!/bin/bash
# Keep the legacy tools for compatibility tests. Version 2 embeds the unified CLI in Mica.app.
set -euo pipefail
cd "$(dirname "$0")/.."
if [[ "$(uname -s)" != Darwin || "$(uname -m)" != arm64 ]]; then
    echo "Mica requires macOS on Apple silicon." >&2
    exit 1
fi
for program in brew cmake clang++ xcrun xxd sips iconutil codesign curl tar shasum; do
    command -v "$program" >/dev/null || { echo "Missing $program" >&2; exit 1; }
done
for name in libpng jpeg-turbo webp zstd; do
    [[ -d "$(brew --prefix "$name")/include" ]] || { echo "Missing $name" >&2; exit 1; }
done

mkdir -p build/bin
export MACOSX_DEPLOYMENT_TARGET=26.0
export MICA_BINDIR="$PWD/build/bin"
export MICA_JXL_DIR="${MICA_JXL_DIR:-$PWD/build/jxl}"
./scripts/build-jxl.sh "$MICA_JXL_DIR"
./src/decoder/build-mac.sh
./scripts/macos/build-studio.sh
./scripts/macos/package-archive.sh
cp 'build/macos/archive/Mica Archive.app/Contents/MacOS/shpack' "$MICA_BINDIR/shpack"
for product in 'build/macos/studio/Mica Studio.app' 'build/macos/archive/Mica Archive.app' build/bin/mica build/bin/shc build/bin/shpack; do
    codesign --verify --strict --deep "$product"
done
cmp <(build/bin/shc --formats) <(build/bin/shpack --formats)
build/bin/shc --version
build/bin/shpack --version
if [[ $(cat VERSION) == 2.* ]]; then
    MICA_RELEASE_CLI="$MICA_BINDIR/mica" ./src/frontends/macos/gui/mica/build.sh
    cmp "$MICA_BINDIR/mica" build/macos/mica/Mica.app/Contents/Helpers/mica
fi
