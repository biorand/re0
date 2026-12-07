#pragma once

#include <windows.h>

#include <cstdarg>
#include <cstdio>

namespace biorand
{
    // Folder that contains re0hd.exe, without a trailing backslash.
    const wchar_t* GameDir();

    // Runs the one-time initialisation that must wait until the game's code is decrypted
    // (applying biorand\patches.dat, loading *.asi files, the build mismatch message).
    // Calls made while .text is still encrypted return without latching so a post-unpack
    // hook can run initialisation later. Thread-safe.
    void RunDeferredInit();

    // Returns true if exe is loaded at 0x00400000 with decrypted OEP bytes at 0x00C48248.
    bool IsExeTextDecrypted(HMODULE exe);

    // Returns true if exe is loaded at 0x00400000 with valid PE/OEP layout whose OEP bytes
    // are still encrypted (as opposed to permanent image-base or PE layout mismatches).
    bool IsExeTextEncrypted(HMODULE exe);

    // Reads <game>\biorand\patches.dat and applies validated memory patches to the exe.
    void ApplyMemoryPatches(HMODULE exe);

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

    // "tr05" for room index 5, "#<index>" if out of range (room.cpp).
    void FormatRoomCode(int index, char (&out)[16]);

    // Debug only: logs the placement records and live units of the room being played (spawn.cpp).
    // Game thread only.
    void LogRoomSpawns(int room);
}
