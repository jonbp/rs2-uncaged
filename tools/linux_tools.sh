#!/bin/sh
# Installs what it takes to make the Linux download, on Debian 12, as root. GitHub Actions uses it.
#
# SDL is built from source and becomes part of the program. The one in Debian's packages needs
# sound libraries that a player may not have; this one looks for them when it starts.
set -e
SDL=3.4.22
SUM=60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427

apt-get update -qq
apt-get install -y -qq --no-install-recommends ca-certificates curl git python3 clang llvm cmake ninja-build pkg-config glslc \
    libasound2-dev libpulse-dev libpipewire-0.3-dev libdbus-1-dev libudev-dev libx11-dev libxext-dev libxrandr-dev libxcursor-dev \
    libxfixes-dev libxi-dev libxss-dev libxtst-dev libxkbcommon-dev libwayland-dev libdecor-0-dev libdrm-dev libgbm-dev libegl-dev libgl-dev libgles-dev > /dev/null
work=$(mktemp -d)
curl -fsSL -o "$work/sdl.tar.gz" "https://github.com/libsdl-org/SDL/releases/download/release-$SDL/SDL3-$SDL.tar.gz"
echo "$SUM  $work/sdl.tar.gz" | sha256sum -c -
tar xzf "$work/sdl.tar.gz" -C "$work"
cmake -S "$work/SDL3-$SDL" -B "$work/build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_INSTALL_PREFIX=/usr/local \
    -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF
cmake --build "$work/build"
cmake --install "$work/build" > /dev/null
rm -rf "$work"
