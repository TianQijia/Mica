#!/bin/bash
# Use make build-cpu. Supply both Metal binaries to add hardware interchange.
set -euo pipefail
cd "$(dirname "$0")/../.."
cpu="${MICA_CPU_BINDIR:-$PWD/build/cpu/bin}"
for tool in "$cpu/shc" "$cpu/shpack"; do
    [[ -x "$tool" ]] || { echo "Missing $tool. Run make build-cpu first." >&2; exit 1; }
    linked=$(otool -L "$tool")
    if grep -Eiq 'Metal\.framework|libcuda|libcudart' <<< "$linked"; then
        echo "Unexpected GPU dependency in $tool" >&2
        exit 1
    fi
done
work=$(mktemp -d -t mica-spd2)
trap 'rm -r "$work"' EXIT
source scripts/macos/gsc-common.sh
flags=(${gsc_simd_flags[@]+"${gsc_simd_flags[@]}"} -std=c++17 -O3 -Wall -Wextra -Werror -ffp-contract=off)
for name in bytes packet codec palette fit predict mpr1; do
    clang++ "${flags[@]}" -c "src/engine/cpu/gsc/$name.cpp" -o "$work/$name.o"
done
for name in vectors frames; do
    clang++ "${flags[@]}" "tests/spd2/$name.cpp" "$work"/*.o -lz -o "$work/$name"
done
clang++ "${flags[@]}" tests/cpu/test_mpr1.cpp "$work/mpr1.o" -lz -o "$work/test_mpr1"
clang++ "${flags[@]}" tests/spd2/backend_policy.cpp -o "$work/backend_policy"
clang++ "${flags[@]}" tests/cpu/test_gsc_simd.cpp "$work"/*.o -lz -o "$work/test_gsc_simd"
"$work/backend_policy"
"$work/test_gsc_simd"
"$work/test_mpr1"
python3 -B tests/cuda/byte_reference.py "$work/vectors"
python3 -B tests/spd2/test_frames.py "$work/frames" "$@"
python3 -B tests/cuda/test_interop.py --cpu "$cpu/shc" "$cpu/shpack" "$@"
python3 -B tests/cuda/test_cpu_ordinary.py --cpu "$cpu/shpack"
python3 -B tests/spd2/test_cli.py "$cpu/shc" "$cpu/shpack"
if [[ -n "${MICA_METAL_BINDIR:-}" ]]; then
    python3 -B tests/spd2/test_cli.py "$cpu/shc" "$cpu/shpack" --gpu metal \
        --gpu-shc "$MICA_METAL_BINDIR/shc" --gpu-shpack "$MICA_METAL_BINDIR/shpack"
fi
