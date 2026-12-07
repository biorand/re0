cmake_minimum_required(VERSION 3.20)
project(biorand_loader LANGUAGES CXX)

# dinput8.dll proxy for re0hd.exe, which is 32-bit only.
# Configure with: cmake -S src/loader -B build/loader -A Win32
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "The loader must be built as 32-bit (use -A Win32).")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Static CRT so the DLL needs no VC++ redistributable.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_library(dinput8 SHARED
    src/main.cpp
    src/proxy.cpp
    src/log.cpp
    src/hook.cpp
    src/overlay.cpp
    src/mods.cpp
    src/room.cpp
    src/patches.cpp
    src/debugmenu.cpp
    src/debugdraw.cpp
    src/debugnames.cpp
    src/spawn.cpp
    src/bot.cpp
    dinput8.def
)
set_target_properties(dinput8 PROPERTIES OUTPUT_NAME dinput8 PREFIX "")
target_compile_definitions(dinput8 PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
target_compile_options(dinput8 PRIVATE /W4 /permissive- /utf-8)
target_link_libraries(dinput8 PRIVATE user32 gdi32 shlwapi advapi32)

add_executable(patch_format_test
    test/patch_format_test.cpp
)
target_include_directories(patch_format_test PRIVATE src)
target_compile_options(patch_format_test PRIVATE /W4 /permissive- /utf-8)

add_executable(scene_format_test
    test/scene_format_test.cpp
)
target_include_directories(scene_format_test PRIVATE src)
target_compile_options(scene_format_test PRIVATE /W4 /permissive- /utf-8)

add_executable(bot_format_test
    test/bot_format_test.cpp
)
target_include_directories(bot_format_test PRIVATE src)
target_compile_options(bot_format_test PRIVATE /W4 /permissive- /utf-8)

add_executable(mod_format_test
    test/mod_format_test.cpp
)
target_include_directories(mod_format_test PRIVATE src)
target_compile_definitions(mod_format_test PRIVATE MOD_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/test/fixtures")
target_compile_options(mod_format_test PRIVATE /W4 /permissive- /utf-8)
