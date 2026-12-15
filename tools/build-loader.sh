#!/bin/sh
# Builds the dinput8.dll loader (src/loader) with MinGW in Docker, the same way the image and CI do,
# and puts it at src/BioRand.RE0/data/dinput8.dll, where the generator embeds it. Also runs the
# loader's format tests. Needs Docker (BuildKit). On Windows, src/loader/build.ps1 builds it with MSVC.
#
#   tools/build-loader.sh
#
# Without Docker, with g++-mingw-w64-i686 and CMake installed:
#   cmake -S src/loader -B build/loader -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-i686.cmake
#   cmake --build build/loader && cp build/loader/dinput8.dll src/BioRand.RE0/data/
set -eu

root="$(cd "$(dirname "$0")/.." && pwd)"
# The loader's version is its commit (biorand/re0#148); the Dockerfile's loader stage has no .git.
version="$(git -C "$root" rev-parse HEAD 2>/dev/null || echo unknown)"
docker build --target loader-dll --build-arg "ENHANCED_VERSION=$version" \
    --output "type=local,dest=$root/src/BioRand.RE0/data" "$root"
echo "Built src/BioRand.RE0/data/dinput8.dll"
