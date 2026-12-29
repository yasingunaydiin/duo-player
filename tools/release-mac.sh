#!/bin/bash
# Makes build-release/Duo-mac.zip: one app for Apple and Intel Macs with everything it needs inside.
# Needs cmake, ninja and pkgconf. SDL is built from its own source, for macOS 11 and later.
set -euo pipefail
cd "$(dirname "$0")/.."
root=$PWD out=$PWD/build-release
mkdir -p "$out"
# Keeps the builder's own folder names out of the files that get shared.
export CFLAGS="-ffile-prefix-map=$out=. -ffile-prefix-map=$root=."
export CXXFLAGS=$CFLAGS
fetch() { # name, address, SHA-256
    [ -d "$out/$1" ] && return
    curl -fsSL "$2" -o "$out/$1.tar.gz"
    echo "$3  $out/$1.tar.gz" | shasum -a 256 -c -
    tar -xzf "$out/$1.tar.gz" -C "$out"
}
fetch SDL2-2.32.10 https://github.com/libsdl-org/SDL/releases/download/release-2.32.10/SDL2-2.32.10.tar.gz 5f5993c530f084535c65a6879e9b26ad441169b3e25d789d83287040a9ca5165
fetch SDL2_ttf-2.24.0 https://github.com/libsdl-org/SDL_ttf/releases/download/release-2.24.0/SDL2_ttf-2.24.0.tar.gz 0b2bf1e7b6568adbdbc9bb924643f79d9dedafe061fa1ed687d1d9ac4e453bfd

one() { # builds for one kind of processor
    local a=$1 to=$out/$1
    local common=(-G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=$a -DCMAKE_OSX_DEPLOYMENT_TARGET=11.0
        -DCMAKE_INSTALL_PREFIX="$to/sdl" -DCMAKE_PREFIX_PATH="$to/sdl" -DBUILD_SHARED_LIBS=OFF -DCMAKE_IGNORE_PREFIX_PATH="/opt/homebrew;/usr/local")
    cmake -S "$out/SDL2-2.32.10" -B "$to/b-sdl" "${common[@]}" -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TEST=OFF
    cmake --build "$to/b-sdl" --target install
    cmake -S "$out/SDL2_ttf-2.24.0" -B "$to/b-ttf" "${common[@]}" -DSDL2TTF_VENDORED=ON -DSDL2TTF_HARFBUZZ=OFF -DSDL2TTF_SAMPLES=OFF -DCMAKE_POLICY_VERSION_MINIMUM=3.5
    cmake --build "$to/b-ttf" --target install
    PKG_CONFIG_LIBDIR="$to/sdl/lib/pkgconfig" cmake -S "$root" -B "$to/duo" -G Ninja -DCMAKE_OSX_ARCHITECTURES=$a \
        -DCMAKE_OSX_DEPLOYMENT_TARGET=11.0 -DDUO_STATIC=ON -DDUO_OUT="$to" -DCMAKE_IGNORE_PREFIX_PATH="/opt/homebrew;/usr/local"
    cmake --build "$to/duo" --target Duo
}
one arm64 > "$out/arm64.log" 2>&1 & p1=$!
one x86_64 > "$out/x86_64.log" 2>&1 & p2=$!
wait $p1 || { tail -20 "$out/arm64.log"; exit 1; }
wait $p2 || { tail -20 "$out/x86_64.log"; exit 1; }

rm -rf "$out/Duo.app" "$out/Duo-mac.zip"
cp -R "$out/arm64/Duo.app" "$out/Duo.app"
lipo -create "$out"/{arm64,x86_64}/Duo.app/Contents/MacOS/Duo -output "$out/Duo.app/Contents/MacOS/Duo"
mkdir "$out/Duo.app/Contents/Resources/licences"
cp LICENSE "$out/Duo.app/Contents/Resources/licences/Duo and melonDS.txt"
cp "$out/SDL2-2.32.10/LICENSE.txt" "$out/Duo.app/Contents/Resources/licences/SDL.txt"
cp "$out/SDL2_ttf-2.24.0/LICENSE.txt" "$out/Duo.app/Contents/Resources/licences/SDL_ttf.txt"
cp "$out/SDL2_ttf-2.24.0/external/freetype/docs/FTL.TXT" "$out/Duo.app/Contents/Resources/licences/FreeType.txt"
cp assets/*.OFL.txt "$out/Duo.app/Contents/Resources/licences/"
strip -x "$out/Duo.app/Contents/MacOS/Duo" 2>/dev/null
codesign --force --sign - "$out/Duo.app"
ditto -c -k --keepParent "$out/Duo.app" "$out/Duo-mac.zip"
ls -l "$out/Duo-mac.zip"
