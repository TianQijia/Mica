#!/bin/sh
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -r "$tmp"' EXIT
"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror "$@" \
  ../../src/engine/archive/layers/layers.cpp ../../src/engine/archive/layers/tiles.cpp test_predict.cpp -o "$tmp/probe"
"$tmp/probe"
