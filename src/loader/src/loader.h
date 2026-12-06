#pragma once

#include <windows.h>

namespace biorand
{
    // Folder that contains re0hd.exe, without a trailing backslash.
    const wchar_t* GameDir();

    // Runs the one-time initialisation that must wait until the game's code is decrypted
    // (loading *.asi files, the build mismatch message). Safe to call more than once.
    void RunDeferredInit();
}
