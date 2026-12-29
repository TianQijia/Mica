#!/bin/bash
# Keep a single executable in the signed app. Do not replace unrelated files.
set -euo pipefail
cd "$(dirname "$0")"
tmp=$(mktemp -d -t shpkg)
trap 'rm -rf "$tmp"' EXIT
SHPACK_OUT="$tmp/shpack" ./build.sh
SHPACK_CLI="$tmp/shpack" ./build-gui.sh
cli='Mica Archive.app/Contents/MacOS/shpack'
if [[ ! -e shpack && ! -L shpack ]]; then ln -s "$cli" shpack; fi
codesign --verify --strict --deep 'Mica Archive.app'
"$cli" --help
