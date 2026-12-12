#!/bin/sh
# Builds the SDL_shadercross CLI (with vendored DXC and SPIRV-Cross) into local/shadercross.
# Only needed to regenerate the compiled shaders in compat/shaders/generated.
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
DIR="$ROOT/local/shadercross"
if [ ! -d "$DIR/src" ]; then
  git clone --recursive --depth 1 --shallow-submodules https://github.com/libsdl-org/SDL_shadercross.git "$DIR/src"
fi
cmake -S "$DIR/src" -B "$DIR/build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DSDLSHADERCROSS_VENDORED=ON -DSDLSHADERCROSS_CLI=ON -DSDLSHADERCROSS_SHARED=OFF -DSDLSHADERCROSS_STATIC=ON \
  -DSDLSHADERCROSS_DXC=ON -DSDLSHADERCROSS_INSTALL=OFF
ninja -C "$DIR/build"
echo "built: $(find "$DIR/build" -maxdepth 2 -name shadercross -type f -perm +111 | head -1)"
