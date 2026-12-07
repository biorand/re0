#pragma once

#include <windows.h>

#include <cstdarg>
#include <cstdio>

namespace biorand
{
    // Folder that contains re0hd.exe, without a trailing backslash.
    const wchar_t* GameDir();

    // Runs the one-time initialisation that must wait until the game's code is decrypted
    // (loading *.asi files, the build mismatch message). Safe to call more than once.
    void RunDeferredInit();

    // printf into a fixed buffer. Returns false if the result does not fit. Unlike swprintf_s,
    // which ends the process on overflow, this truncates, so a long path can't crash the game.
    template <size_t N>
    bool FormatPath(wchar_t (&buf)[N], const wchar_t* fmt, ...)
    {
        va_list args;
        va_start(args, fmt);
        int n = _vsnwprintf_s(buf, N, _TRUNCATE, fmt, args);
        va_end(args);
        return n >= 0;
    }

    // Overlay redirection of nativePC files to biorand\ and file-open logging (overlay.cpp).
    void InstallFileHooks(HMODULE exe);

    // Room logging and the debug.ini options (room.cpp). Needs decrypted game code.
    void InstallRoomHooks();
}
