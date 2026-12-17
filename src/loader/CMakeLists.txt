cmake_minimum_required(VERSION 3.20)
project(re0_enhanced LANGUAGES CXX)

# dinput8.dll proxy for re0hd.exe, which is 32-bit only. Two ways to build it:
#   MinGW (Linux, the Dockerfile): cmake -S src/loader -B build/loader -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-i686.cmake
#   MSVC (Windows, build.ps1):     cmake -S src/loader -B build/loader -A Win32
# The format tests do not need Windows: configured without a toolchain on Linux, only they are built
# and `ctest` runs them natively.

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

if(MSVC)
    set(warnings /W4 /permissive- /utf-8)
    # Static CRT so the DLL needs no VC++ redistributable.
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
else()
    set(warnings -Wall)
endif()

# MinGW code generation for the DLL and its tests, so the tests (guard_test) run the code the way the
# game does. The game calls our hooks with 4-byte stack alignment; GCC otherwise assumes 16 for SSE
# spills. The game memory casts and null checks follow MSVC rules, so turn off the GCC optimisations
# that assume strict aliasing and that a dereferenced pointer is not null.
set(mingw_codegen)
if(MINGW)
    set(mingw_codegen
        -msse2 -mfpmath=sse -mincoming-stack-boundary=2
        -fno-strict-aliasing -fno-delete-null-pointer-checks)
endif()

enable_testing()

function(loader_test name)
    add_executable(${name} test/${name}.cpp ${ARGN})
    target_include_directories(${name} PRIVATE src)
    target_compile_options(${name} PRIVATE ${warnings} ${mingw_codegen})
    if(MINGW)
        target_link_options(${name} PRIVATE -static)
    endif()
    add_test(NAME ${name} COMMAND ${name})
endfunction()

loader_test(patch_format_test)
loader_test(scene_format_test)
loader_test(bot_format_test)
loader_test(mod_format_test)
loader_test(itembox_test)
loader_test(audio_logic_test)
loader_test(pausemenu_test)
loader_test(deathreload_test)
loader_test(configsave_test)
loader_test(display_logic_test)
loader_test(inventory_test)
target_compile_definitions(mod_format_test PRIVATE MOD_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/test/fixtures")
# The decomp layout of src/game and src/mt (biorand/re0#184): reads the sources.
loader_test(layout_test)
target_compile_definitions(layout_test PRIVATE LAYOUT_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src")

if(NOT WIN32)
    return()
endif()

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "The loader must be built as 32-bit (MSVC: -A Win32, MinGW: cmake/mingw-i686.cmake).")
endif()

# File metadata (src/version.rc.in, biorand/re0#148). Its version is the git commit, written to version.h and
# version.rc at build time by cmake/version.cmake; ENHANCED_VERSION overrides it (the Dockerfile's loader
# stage has no .git).
enable_language(RC)
# Not kept in the cache: a build folder configured once with -DENHANCED_VERSION=X goes back to git on the
# next configure without it.
set(loader_version_override "${ENHANCED_VERSION}")
unset(ENHANCED_VERSION CACHE)
set(version_dir ${CMAKE_CURRENT_BINARY_DIR}/generated)
set(version_h ${version_dir}/version.h)
set(version_rc ${version_dir}/version.rc)
add_custom_target(loader_version
    COMMAND ${CMAKE_COMMAND} -DOUT=${version_h} -DRC_IN=${CMAKE_CURRENT_SOURCE_DIR}/src/version.rc.in
            -DRC_OUT=${version_rc} -DVERSION=${loader_version_override}
            -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR} -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/version.cmake
    BYPRODUCTS ${version_h} ${version_rc}
    VERBATIM)
# The target has to exist before the sources list it, so write it once at configure time too.
if(NOT EXISTS ${version_rc})
    execute_process(COMMAND ${CMAKE_COMMAND} -DOUT=${version_h} -DRC_IN=${CMAKE_CURRENT_SOURCE_DIR}/src/version.rc.in
                            -DRC_OUT=${version_rc} -DVERSION=${loader_version_override}
                            -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR} -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/version.cmake)
endif()

# Files built into the DLL (res/embedded.rc.in, src/enhanced/embedded.h).
set(embedded_rc ${version_dir}/embedded.rc)
set(RES_DIR ${CMAKE_CURRENT_SOURCE_DIR}/res)
configure_file(res/embedded.rc.in ${embedded_rc} @ONLY)
file(GLOB_RECURSE embedded_files CONFIGURE_DEPENDS ${RES_DIR}/itembox/*)
set_source_files_properties(${embedded_rc} PROPERTIES OBJECT_DEPENDS "${embedded_files}")

add_library(dinput8 SHARED
    src/enhanced/main.cpp
    src/enhanced/proxy.cpp
    src/enhanced/log.cpp
    src/enhanced/hook.cpp
    src/enhanced/guard.cpp
    src/enhanced/overlay.cpp
    src/enhanced/mods.cpp
    src/enhanced/room.cpp
    src/enhanced/doorskip.cpp
    src/enhanced/optionsmenu.cpp
    src/enhanced/configsave.cpp
    src/enhanced/optionstex.cpp
    src/enhanced/title.cpp
    src/enhanced/pausemenu.cpp
    src/enhanced/deathreload.cpp
    src/enhanced/audio.cpp
    src/enhanced/dpi.cpp
    src/enhanced/display.cpp
    src/enhanced/patches.cpp
    src/enhanced/debugmenu.cpp
    src/enhanced/debugdraw.cpp
    src/enhanced/debugnames.cpp
    src/enhanced/spawn.cpp
    src/enhanced/bot.cpp
    src/enhanced/itembox.cpp
    src/enhanced/itemboxscreen.cpp
    src/enhanced/itemboxroom.cpp
    src/enhanced/inventory.cpp
    src/enhanced/assertlog.cpp
    src/enhanced/submenu.cpp
    src/game/achievement/sAchievementUnlocker.cpp
    src/game/area/aInGameStart.cpp
    src/game/chara/player/sPlayer.cpp
    src/game/chara/player/think/cPlayerThink.cpp
    src/game/chara/player/uPlayerBase.cpp
    src/game/chara/sGameChara.cpp
    src/game/chara/uCharaBase.cpp
    src/game/door/sDoorLoad.cpp
    src/game/extra/sExtraData.cpp
    src/game/flag/sFlagManager.cpp
    src/game/game_info/sGameInfo.cpp
    src/game/gui/cGUIObjMessageGame.cpp
    src/game/gui/costume/uGUICostume.cpp
    src/game/gui/fade/uGUIFade.cpp
    src/game/gui/option/uOptionManager.cpp
    src/game/gui/pause/uGUIPause.cpp
    src/game/gui/sGameGUI.cpp
    src/game/gui/sub/sSubMenu.cpp
    src/game/gui/sub/uGUISubMenu.cpp
    src/game/gui/title/uGUITitle.cpp
    src/game/gui/uGameGUI.cpp
    src/game/item/cBaggage.cpp
    src/game/item/sItem.cpp
    src/game/item/sItemPut.cpp
    src/game/room/phase/cRoomPhaseExit.cpp
    src/game/room/sRoomControl.cpp
    src/game/save/cSaveManager.cpp
    src/game/save/sSaveManager.cpp
    src/game/scene/sSceneInfo.cpp
    src/game/script/sEventScript.cpp
    src/game/sound/sBH0Sound.cpp
    src/game/sound/sSoundManager.cpp
    src/game/system/sGameOver.cpp
    src/game/system/sGamePause.cpp
    src/game/unit/sGameUnit.cpp
    src/game/utility/GameTimer.cpp
    src/mt/MtMatrix.cpp
    src/mt/MtProperty.cpp
    src/mt/cGUIInstance.cpp
    src/mt/cResource.cpp
    src/mt/sApp.cpp
    src/mt/sKeyboard.cpp
    src/mt/rGUI.cpp
    src/mt/sMain.cpp
    src/mt/sRender.cpp
    src/mt/uCoord.cpp
    src/mt/uGUI.cpp
    ${version_rc}
    ${embedded_rc}
    dinput8.def
)
add_dependencies(dinput8 loader_version)
target_include_directories(dinput8 PRIVATE src ${version_dir})
set_source_files_properties(${version_rc} PROPERTIES GENERATED TRUE)
set_source_files_properties(src/enhanced/main.cpp PROPERTIES OBJECT_DEPENDS ${version_h})
set_target_properties(dinput8 PROPERTIES OUTPUT_NAME dinput8 PREFIX "")
target_compile_definitions(dinput8 PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
target_compile_options(dinput8 PRIVATE ${warnings} ${mingw_codegen})
target_link_libraries(dinput8 PRIVATE user32 gdi32 shlwapi advapi32 shell32 ole32)

if(MINGW)
    # Link the C++ runtime, libgcc and winpthread in, so the DLL only imports system DLLs
    # (kernel32, user32, ..., and msvcrt.dll, the C runtime every Windows version has).
    # --enable-stdcall-fixup maps the undecorated names in dinput8.def to the stdcall symbols.
    target_link_options(dinput8 PRIVATE -static -s -Wl,--enable-stdcall-fixup)
endif()

# The SEH guard (src/enhanced/guard.cpp). Windows only: run it with Wine on Linux.
loader_test(guard_test src/enhanced/guard.cpp)
# interop.h's calls (biorand/re0#184): 32-bit Windows calling conventions, so Windows only too.
loader_test(interop_test)
