#!/bin/sh
# Generate an include in a temporary build directory. No runtime model paths.
set -eu
cd "$(dirname "$0")/../engine/image/models"
echo 'static const unsigned char pyramidWeights[]={'
xxd -i < pyramid.bin
echo '};'
echo 'static const unsigned char contextWeights[]={'
xxd -i < extended.bin
echo '};'
