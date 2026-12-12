#pragma once

#include <windows.h>

#include "config.h"

namespace biorand::coop
{
    // Multi-instance support (instance.cpp): installed from DllMain when co-op is on.
    void InstallInstanceHooks(HMODULE exe);

    // Reads <game>\biorand-coop.ini and starts the network (config.cpp). Runs once from the
    // deferred init (game code decrypted, mods loaded) when the ini exists. exeBuild is the
    // build string found in re0hd.exe.
    void StartNetwork(const wchar_t* iniPath, const char* exeBuild);
    // The settings read by StartNetwork (defaults before it ran).
    const CoopConfig& GetConfig();
}
