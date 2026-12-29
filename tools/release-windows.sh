#!/bin/bash
# Makes build-release/Duo-windows.zip on a Mac or Linux. Needs mingw-w64, cmake, ninja and pkgconf.
set -euo pipefail
cd "$(dirname "$0")/.."
root=$PWD out=$PWD/build-release to=$PWD/build-release/windows
mkdir -p "$to"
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
cat > "$to/mingw.cmake" <<END
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER x86_64-w64-mingw32-gcc)
set(CMAKE_CXX_COMPILER x86_64-w64-mingw32-g++)
set(CMAKE_RC_COMPILER x86_64-w64-mingw32-windres)
set(CMAKE_FIND_ROOT_PATH $to/sdl)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
END
common=(-G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE="$to/mingw.cmake" -DCMAKE_INSTALL_PREFIX="$to/sdl" -DBUILD_SHARED_LIBS=OFF)
{
    cmake -S "$out/SDL2-2.32.10" -B "$to/b-sdl" "${common[@]}" -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TEST=OFF
    cmake --build "$to/b-sdl" --target install
    cmake -S "$out/SDL2_ttf-2.24.0" -B "$to/b-ttf" "${common[@]}" -DSDL2TTF_VENDORED=ON -DSDL2TTF_HARFBUZZ=OFF -DSDL2TTF_SAMPLES=OFF -DCMAKE_POLICY_VERSION_MINIMUM=3.5
    cmake --build "$to/b-ttf" --target install
    PKG_CONFIG_LIBDIR="$to/sdl/lib/pkgconfig" cmake -S "$root" -B "$to/duo" "${common[@]}"
    cmake --build "$to/duo" --target Duo emutest
} > "$out/windows.log" 2>&1 || { grep -E 'rror' "$out/windows.log" | head -30; tail -5 "$out/windows.log"; exit 1; }

rm -rf "$out/Duo" "$out/Duo-windows.zip"
mkdir -p "$out/Duo/assets" "$out/Duo/licences" "$out/Duo/games" "$out/Duo/system"
cp "$to/duo/Duo.exe" "$out/Duo/"
x86_64-w64-mingw32-strip "$out/Duo/Duo.exe"
cp assets/*.ttf "$out/Duo/assets/"
cp LICENSE "$out/Duo/licences/Duo and melonDS.txt"
cp "$out/SDL2-2.32.10/LICENSE.txt" "$out/Duo/licences/SDL.txt"
cp "$out/SDL2_ttf-2.24.0/LICENSE.txt" "$out/Duo/licences/SDL_ttf.txt"
cp "$out/SDL2_ttf-2.24.0/external/freetype/docs/FTL.TXT" "$out/Duo/licences/FreeType.txt"
cp assets/*.OFL.txt "$out/Duo/licences/"
(cd "$out" && zip -qr Duo-windows.zip Duo)
ls -l "$out/Duo-windows.zip"
