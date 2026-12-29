#!/bin/bash
# Build in isolation, then replace only our own app bundle. No LaunchServices override.
set -euo pipefail
cd "$(dirname "$0")"
name='Mica Archive'
scratch=$(mktemp -d -t shpackgui)
trap 'rm -r "$scratch"' EXIT
app="$scratch/$name.app"
mac="$app/Contents/MacOS"
res="$app/Contents/Resources"
mkdir -p "$mac" "$res"
cp ../../LICENSE "$res/LICENSE.txt"
cp ../../docs/PROVENANCE.md "$res/"
cp gui.plist "$app/Contents/Info.plist"
plutil -lint "$app/Contents/Info.plist"
cli=${SHPACK_CLI:-./shpack}
for notice in ../decoder/THIRD-PARTY.txt THIRD-PARTY.txt LICENSE*; do
    if [[ -f "$notice" ]]; then cat "$notice" >> "$res/THIRD-PARTY.txt"; printf '\n' >> "$res/THIRD-PARTY.txt"; fi
done
flags=(-O2)
if [[ "${1:-}" == --test ]]; then
    flags+=(-DSHPACK_UI_TEST=1)
fi
clang++ -std=c++17 -fobjc-arc -fblocks -Wall -Wextra -Wno-unused-parameter \
    -mmacosx-version-min=26.0 "${flags[@]}" gui.mm -framework Cocoa -framework UniformTypeIdentifiers -o "$mac/$name"
if [[ -x "$cli" ]]; then
    cp -L "$cli" "$mac/shpack"
    codesign -f -s - "$mac/shpack"
elif [[ "${1:-}" != --test || $# -gt 1 ]]; then
    echo "请先构建 shpack" >&2
    exit 2
fi
codesign -f -s - "$app"
codesign --verify --strict --deep "$app"
if [[ "${1:-}" == --test ]]; then
    shift; "$mac/$name" "$@"
    exit
fi
if [[ -e "$name.app" ]]; then
    [[ ! -L "$name.app" && $(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$name.app/Contents/Info.plist") == io.github.tianqijia.mica.archive ]] || exit 3
    mv "$name.app" "$scratch/old.app"
fi
if ! ditto "$app" "$name.app"; then
    if [[ -d "$scratch/old.app" ]]; then ditto "$scratch/old.app" "$name.app"; fi
    exit 4
fi
codesign --verify --strict --deep "$name.app"
