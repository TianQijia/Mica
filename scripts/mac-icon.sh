#!/bin/bash
# Both AppKit bundles use the same SVG sources as the Windows executables.
set -euo pipefail
svg=$1
icons=$2
mkdir -p "$icons"
for n in 16 32 128 256 512; do
  sips -s format png -z "$n" "$n" "$svg" --out "$icons/icon_${n}x${n}.png" >/dev/null
  sips -s format png -z "$((n*2))" "$((n*2))" "$svg" --out "$icons/icon_${n}x${n}@2x.png" >/dev/null
done
iconutil -c icns "$icons" -o "$3"
