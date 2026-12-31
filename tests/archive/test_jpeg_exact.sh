#!/bin/sh
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -r "$tmp"' EXIT
"${CXX:-c++}" -std=c++17 -Os -Wall -Wextra -Wpedantic -Werror \
  -I"$(brew --prefix jpeg-turbo)/include" ../../src/engine/archive/formats/jpeg_exact.cpp test_jpeg_exact.cpp \
  ../../src/decoder/libshc.a -lz -o "$tmp/check"
"$tmp/check" "$@"
