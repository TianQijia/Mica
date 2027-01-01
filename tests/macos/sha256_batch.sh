#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/../.."
source scripts/macos/gsc-metal.sh
tmp=$(mktemp -d -t mica-sha256)
trap 'rm -rf "$tmp"' EXIT
embed_gsc_metal "$tmp"
xcrun clang++ -std=c++17 -O2 -fobjc-arc -DMICA_METAL -I"$tmp" \
    tests/macos/sha256_batch.mm src/engine/gpu/metal/runtime/driver.mm \
    -framework Foundation -framework Metal -o "$tmp/check"
"$tmp/check"
