#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d -t shp-test-gpu)
trap 'rm -r "$tmp"' EXIT
clang++ -std=c++17 -Os -Wall -Wextra -Werror tests/test_gpu.cpp gpu_none.cpp -o "$tmp/stub"
"$tmp/stub"
clang++ -std=c++17 -Os -Wall -Wextra -Werror -fobjc-arc tests/test_gpu.cpp gpu_metal.mm \
  -framework Metal -framework Foundation -o "$tmp/metal"
"$tmp/metal"
clang++ -std=c++17 -Os -Wall -Wextra -Werror -fobjc-arc tests/test_metal_fit.mm ../image/native/learn.mm \
  -framework Metal -framework Foundation -o "$tmp/metal-fit"
"$tmp/metal-fit"
