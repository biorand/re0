#pragma once

#include <windows.h>

#include "config.h"

namespace biorand::coop
{
    // Multi-instance support (instance.cpp): installed from DllMain when co-op is on.
    void InstallInstanceHooks(HMODULE exe);

    // Reads <game>\biorand-coop.ini (config.cpp), from DllMain when the file exists. Enabled() is
    // true from then on.
    void LoadConfig(const wchar_t* iniPath);
    bool Enabled();
    // The settings read by LoadConfig (defaults before it ran).
    const CoopConfig& GetConfig();
    // Starts the network when the ini has a role= (config.cpp). Runs once from the deferred init
    // (game code decrypted, mods loaded). exeBuild is the build string found in re0hd.exe.
    void StartNetwork(const char* exeBuild);

    // In-game side (coop.cpp). Needs decrypted game code (deferred init).
    void InstallGameHooks();
    // Game thread, every frame while a room is playable (cRoomPhaseMain::update hook).
    void OnRoomPlayable();
    // Game thread, late in every frame, in every game phase (sGameTool::move, debugmenu.cpp):
    // receives network messages and updates the status line.
    void OnLateFrame();
    // Game thread, around sSceneInfo::transition (0x61E2C0) from changeRoom: a door or a warp.
    void OnRoomTransition(int room, int entry, unsigned flags);
    void OnRoomTransitionDone();
}
