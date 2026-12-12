#pragma once

#include <windows.h>

namespace biorand::coop
{
    // Multi-instance support (instance.cpp): installed from DllMain when co-op is on.
    void InstallInstanceHooks(HMODULE exe);
}
