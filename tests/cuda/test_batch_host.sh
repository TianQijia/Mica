#!/bin/bash
# Runs on a development host without a GPU; no native kernel claims.
set -euo pipefail
cd "$(dirname "$0")/../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cxx="${CXX:-c++}"
flags=(-std=c++17 -O2 -pthread -Wall -Wextra -Werror)
"$cxx" "${flags[@]}" tests/cuda/test_batch_host.cpp -o "$work/test_batch_host"
"$work/test_batch_host" "$work/fixtures"
"$cxx" "${flags[@]}" tests/cuda/test_mixed_ordered.cpp -o "$work/test_mixed_ordered"
"$work/test_mixed_ordered"
if [[ "$(uname -s)" == Linux ]]; then
    "$cxx" "${flags[@]}" -DMICA_METAL -I. -include tests/cuda/host/linux_file_io.hpp \
        src/frontends/cli/gsc_commands.cpp tests/cuda/host/mock_batch_cli.cpp -o "$work/mock-shc"
    MICA_MOCK_BUDGET_RETRY=1 python3 -B tests/cuda/test_batch_cli.py "$work/mock-shc"
fi
