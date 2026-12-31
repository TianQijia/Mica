#!/bin/bash
# Use the same native test worker, scalar references and fixtures as CUDA.
set -euo pipefail
cd "$(dirname "$0")/../.."
tool="${SHC_CLI:-$PWD/build/bin/shc}"
archive="${SHPACK_CLI:-$PWD/build/bin/shpack}"
if [[ ! -x "$tool" || ! -x "$archive" ]]; then
    echo 'Build shc and shpack first (make build).' >&2
    exit 1
fi
png=()
large=()
if [[ $# == 1 && $1 == --large ]]; then
    png=(--all)
    large=(--large)
elif [[ $# != 0 ]]; then
    echo "Usage: $0 [--large]" >&2
    exit 2
fi
work=$(mktemp -d -t mica-metal)
trap 'rm -rf "$work"' EXIT
source scripts/macos/gsc-metal.sh
embed_gsc_metal "$work"
clang++ -std=c++17 -O3 -ffp-contract=off -Wall -Wextra -DNDEBUG -fobjc-arc -DMICA_METAL \
    -mmacosx-version-min=26.0 -I"$work" "${gsc_core[@]}" "${gsc_cpu_source[@]}" tests/cuda/roundtrip.cpp \
    -lz -framework Foundation -framework Metal -o "$work/test_metal"
export MICA_GPU=metal
"$work/test_metal"
python3 -B tests/cuda/byte_reference.py "$work/test_metal"
python3 -B tests/cuda/image_reference.py "$tool"
python3 -B tests/cuda/test_interop.py "$tool" "$archive"
python3 -B tests/cuda/test_batch_cli.py "$tool"
python3 -B tests/cuda/test_source_exact.py "$tool"
python3 -B tests/cuda/test_common_sources.py "$tool" --archive "$archive"
python3 -B tests/cuda/test_cpu_ordinary.py "$archive"
python3 -B tests/cuda/test_cpu_mixed_documents.py "$archive"
python3 -B tests/cuda/png_roundtrip.py "$work/test_metal" ${png[@]+"${png[@]}"}
python3 -B tests/cuda/test_archive_fast.py "$archive"
python3 -B tests/cuda/test_archive.py "$archive" ${large[@]+"${large[@]}"}
python3 -B tests/cuda/test_archive_png.py "$archive" ${large[@]+"${large[@]}"}

python3 -B tests/cuda/test_tiff_native.py "$tool" "$archive" --cpu-ordinary
