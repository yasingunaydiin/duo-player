#!/bin/bash
# Makes build-release/Duo-switch.zip, to unpack on the SD card. Needs devkitPro with the packages listed in the README.
set -euo pipefail
cd "$(dirname "$0")/.."
export DEVKITPRO=${DEVKITPRO:-/opt/devkitpro}
root=$PWD out=$PWD/build-release
mkdir -p "$out"
# Keeps the builder's own folder names out of the files that get shared.
export CFLAGS="-ffile-prefix-map=$out=. -ffile-prefix-map=$root=."
export CXXFLAGS=$CFLAGS
cmake -S . -B "$out/switch" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/cmake/Switch.cmake" -DDUO_OUT="$out/switch-out" > "$out/switch.log" 2>&1
cmake --build "$out/switch" >> "$out/switch.log" 2>&1 || { tail -20 "$out/switch.log"; exit 1; }
rm -rf "$out/sd" "$out/Duo-switch.zip"
d=$out/sd/switch/duo
mkdir -p "$d/games" "$d/system" "$d/licences"
cp "$out/switch-out/duo.nro" "$d/"
cp LICENSE "$d/licences/Duo and melonDS.txt"
cp assets/*.OFL.txt "$d/licences/"
cp switch/other-licences.txt "$d/licences/Other libraries.txt"
for l in switch-sdl2 switch-sdl2_ttf switch-freetype switch-harfbuzz switch-libpng switch-zlib switch-bzip2 switch-mesa switch-libdrm_nouveau; do
    [ -d "$DEVKITPRO/portlibs/switch/licenses/$l" ] && cp -R "$DEVKITPRO/portlibs/switch/licenses/$l" "$d/licences/"
done
(cd "$out/sd" && zip -qr ../Duo-switch.zip switch)
ls -l "$out/Duo-switch.zip"
