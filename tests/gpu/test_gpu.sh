#!/bin/bash
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d -t shp-test-gpu)
trap 'rm -r "$tmp"' EXIT
clang++ -std=c++17 -Os -Wall -Wextra -Werror test_gpu.cpp ../../src/engine/gpu/common/gpu_none.cpp -o "$tmp/stub"
"$tmp/stub"
clang++ -std=c++17 -Os -Wall -Wextra -Werror -fobjc-arc test_gpu.cpp ../../src/engine/gpu/metal/gpu_metal.mm \
  -framework Metal -framework Foundation -o "$tmp/metal"
"$tmp/metal"
clang++ -std=c++17 -Os -Wall -Wextra -Werror -fobjc-arc test_metal_fit.mm ../../src/engine/gpu/metal/learn.mm \
  -framework Metal -framework Foundation -o "$tmp/metal-fit"
"$tmp/metal-fit"
