#!/usr/bin/env bash
# Build the Windows/Proton demo executables from Linux with Zig.
#
#   ./build-windows.sh
#
# Outputs:
#   build/windows/wcas-demo-gl.exe
#   build/windows/wcas-demo-vk.exe
#   build/windows/wcas-demo-d3d11.exe
#   build/windows/wcas-demo-d3d12.exe
#   build/windows/SDL3.dll
set -euo pipefail

# Do not inherit host C/C++ include paths (e.g. Zig Windows libc).
unset CPLUS_INCLUDE_PATH C_INCLUDE_PATH CPATH

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD="$ROOT/build/windows"
SDL_VERSION="${SDL_VERSION:-3.4.20}"
SDL_ARCHIVE="$ROOT/build/SDL3-devel-${SDL_VERSION}-mingw.tar.gz"
SDL_DIR="$ROOT/build/sdl3-mingw"
SDL_URL="https://github.com/libsdl-org/SDL/releases/download/release-${SDL_VERSION}/SDL3-devel-${SDL_VERSION}-mingw.tar.gz"

mkdir -p "$BUILD" "$BUILD/include"

if [[ ! -d "$SDL_DIR/x86_64-w64-mingw32" ]]; then
    echo "Downloading SDL3 ${SDL_VERSION} mingw package..."
    curl -L --fail --retry 3 "$SDL_URL" -o "$SDL_ARCHIVE"
    rm -rf "$SDL_DIR"
    mkdir -p "$SDL_DIR"
    tar -xzf "$SDL_ARCHIVE" -C "$SDL_DIR" --strip-components=1
fi

SDL_PREFIX="$SDL_DIR/x86_64-w64-mingw32"
SDL_INC="$SDL_PREFIX/include"
SDL_LIB="$SDL_PREFIX/lib"
SDL_BIN="$SDL_PREFIX/bin"

# The system Vulkan headers are platform-neutral; copy them into the build tree
# so Zig does not have to add /usr/include (which would shadow mingw libc).
if [[ -d /usr/include/vulkan ]]; then
    rm -rf "$BUILD/include/vulkan"
    mkdir -p "$BUILD/include/vulkan"
    cp -r /usr/include/vulkan/. "$BUILD/include/vulkan/"
fi
if [[ -f /usr/include/volk.h ]]; then
    cp /usr/include/volk.h "$BUILD/include/volk.h"
fi
if [[ -f /usr/include/volk.c ]]; then
    cp /usr/include/volk.c "$BUILD/include/volk.c"
fi
if [[ -d /usr/include/vk_video ]]; then
    rm -rf "$BUILD/include/vk_video"
    cp -r /usr/include/vk_video "$BUILD/include/vk_video"
fi

if command -v glslc >/dev/null 2>&1; then
    python3 "$ROOT/tools/embed_spirv.py" \
        --vert "$ROOT/shaders/scene.vert" \
        --frag "$ROOT/shaders/scene.frag" \
        --out "$ROOT/vk_shaders.h"
fi

COMMON=("$ROOT/main.cpp" "$ROOT/app.cpp" "$ROOT/platform_sdl.cpp")
INCLUDES=(-I"$ROOT" -I"$BUILD/include" -I"$SDL_INC")
FLAGS=(-target x86_64-windows-gnu -std=c++20 -O2 -DNDEBUG
    -DNOMINMAX -DWIN32_LEAN_AND_MEAN)
LINK=(-L"$SDL_LIB" "$SDL_LIB/libSDL3.dll.a")

echo "Building Windows demos..."
GLAD_OBJ="$BUILD/glad.o"
zig cc -target x86_64-windows-gnu -O2 -I"$ROOT/third_party/glad/include" \
    -c "$ROOT/third_party/glad/src/gl.c" -o "$GLAD_OBJ"

zig c++ "${FLAGS[@]}" "${INCLUDES[@]}" -I"$ROOT/third_party/glad/include" \
    "${COMMON[@]}" "$ROOT/render_gl.cpp" "$GLAD_OBJ" \
    "${LINK[@]}" -lopengl32 -lgdi32 -luser32 -o "$BUILD/wcas-demo-gl.exe"

zig c++ "${FLAGS[@]}" "${INCLUDES[@]}" "${COMMON[@]}" "$ROOT/render_vk.cpp" \
    "${LINK[@]}" -lgdi32 -luser32 -o "$BUILD/wcas-demo-vk.exe"

zig c++ "${FLAGS[@]}" "${INCLUDES[@]}" "${COMMON[@]}" "$ROOT/render_d3d11.cpp" \
    "${LINK[@]}" -ld3d11 -ldxgi -ld3dcompiler_47 -lgdi32 -luser32 -lole32 \
    -o "$BUILD/wcas-demo-d3d11.exe"

zig c++ "${FLAGS[@]}" "${INCLUDES[@]}" "${COMMON[@]}" "$ROOT/render_d3d12.cpp" \
    "${LINK[@]}" -ld3d12 -ldxgi -ld3dcompiler_47 -lgdi32 -luser32 -lole32 \
    -o "$BUILD/wcas-demo-d3d12.exe"

cp "$SDL_BIN/SDL3.dll" "$BUILD/SDL3.dll"

echo "Built:"
ls -lh "$BUILD"/wcas-demo-*.exe "$BUILD/SDL3.dll"
