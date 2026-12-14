# CMake toolchain for building the loader with 32-bit MinGW-w64 on Linux (Debian: g++-mingw-w64-i686-posix).
#   cmake -S src/loader -B build/loader -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-i686.cmake
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86)

# GCC only: clang's i686-mingw target does not handle the loader's SEH guard (src/enhanced/guard.cpp).
find_program(MINGW_CXX NAMES i686-w64-mingw32-g++-posix i686-w64-mingw32-g++ REQUIRED)
set(CMAKE_CXX_COMPILER ${MINGW_CXX})
# The version resource (src/version.rc.in, generated into the build folder).
find_program(MINGW_RC NAMES i686-w64-mingw32-windres REQUIRED)
set(CMAKE_RC_COMPILER ${MINGW_RC})

set(CMAKE_FIND_ROOT_PATH /usr/i686-w64-mingw32)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)

# Lets `ctest` run the Windows tests (guard_test) when Wine is installed.
find_program(WINE_EXECUTABLE wine)
if(WINE_EXECUTABLE)
    set(CMAKE_CROSSCOMPILING_EMULATOR ${WINE_EXECUTABLE})
endif()
