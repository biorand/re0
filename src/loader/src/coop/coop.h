#pragma once

#include <windows.h>

namespace biorand::coop
{
    // Multi-instance support (instance.cpp): installed from DllMain when co-op is on.
    void InstallInstanceHooks(HMODULE exe);

    // Co-op experiments (coop.cpp), each behind its own biorand-coop.ini key; see the file comment.
    // LoadConfig runs from DllMain when the file exists.
    void LoadConfig(const wchar_t* path);
    bool Enabled();
    // Needs decrypted game code (deferred init).
    void InstallGameHooks();
    // Game thread, every frame while a room is playable (cRoomPhaseMain::update hook).
    void OnRoomPlayable();
}
