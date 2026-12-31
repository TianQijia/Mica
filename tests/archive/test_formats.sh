#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
tmp=$(mktemp -d -t shp-format-test)
trap 'rm -r "$tmp"' EXIT
w=$(brew --prefix webp)
p=$(brew --prefix libpng)
clang++ -std=c++17 -O3 -Wall -Wextra -Werror -I"$w/include" -I"$p/include" \
  ../../src/engine/archive/formats/{formats,png_recipe,webp_recipe}.cpp test_formats.cpp "$w/lib/libwebp.a" "$w/lib/libsharpyuv.a" \
  "$p/lib/libpng.a" -lz -o "$tmp/test"
"$tmp/test" "$@"
