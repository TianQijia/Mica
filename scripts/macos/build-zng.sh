#!/bin/bash
# Source this script from build-archive.sh. The standalone app includes only the
# statically linked encoder. Never load a host Python or Pillow runtime.
ngdir="${SHPACK_ZNG_DIR:-$tmp}"
mkdir -p "$ngdir"
ng="$ngdir/zng"
if [[ ! -e "$ngdir/zng.tar.gz" ]];then
  curl -fsSL --retry 2 https://codeload.github.com/zlib-ng/zlib-ng/tar.gz/refs/tags/2.2.4 -o "$ngdir/zng.tar.gz"
fi
(cd "$ngdir"; echo "a73343c3093e5cdc50d9377997c3815b878fd110bf6511c2c7759f2afb90f5a3  zng.tar.gz" | shasum -a 256 -c -)
if [[ ! -e "$ng/libz-ng.a" || ! -e "$ngdir/zlib-ng-2.2.4/LICENSE.md" ]]; then
  tar -C "$ngdir" -xf "$ngdir/zng.tar.gz"
  cmake -S "$ngdir/zlib-ng-2.2.4" -B "$ng" -DBUILD_SHARED_LIBS=OFF -DZLIB_COMPAT=OFF \
    -DZLIB_ENABLE_TESTS=OFF -DZLIBNG_ENABLE_TESTS=OFF -DWITH_GTEST=OFF -DWITH_NATIVE_INSTRUCTIONS=OFF \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_POLICY_VERSION_MINIMUM=3.5
  cmake --build "$ng" --parallel 6
fi
cat "$ngdir/zlib-ng-2.2.4/LICENSE.md" >> "$outdir/THIRD-PARTY.txt"
