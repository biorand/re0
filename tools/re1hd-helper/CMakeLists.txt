cmake_minimum_required(VERSION 3.20)
project(re1hd_helper LANGUAGES CXX)

# RE1HD (bhd.exe) test helper for the item box comparisons (biorand/re0#160); 32-bit like the game.
#   cmake -S tools/re1hd-helper -B artifacts/re1hd-helper -A Win32
#   cmake --build artifacts/re1hd-helper --config Release

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_library(re1hd-helper SHARED helper.cpp)
target_compile_options(re1hd-helper PRIVATE /W4 /permissive- /utf-8 /EHa)
target_compile_definitions(re1hd-helper PRIVATE _CRT_SECURE_NO_WARNINGS)
