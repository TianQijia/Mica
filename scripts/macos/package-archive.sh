#!/bin/bash
# Package the compatible Archive CLI and the unified CLI from this build.
set -euo pipefail
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d -t shpkg)
trap 'rm -rf "$tmp"' EXIT
SHPACK_OUT="$tmp/shpack" ./scripts/macos/build-archive.sh
MICA_CLI="${MICA_BINDIR:-$tmp}/mica" SHPACK_CLI="$tmp/shpack" ./scripts/macos/build-archive-gui.sh
cd build/macos/archive
cli='Mica Archive.app/Contents/MacOS/shpack'
if [[ ! -e shpack && ! -L shpack ]]; then ln -s "$cli" shpack; fi
codesign --verify --strict --deep 'Mica Archive.app'
"$cli" --help
