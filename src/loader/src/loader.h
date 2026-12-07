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

    // True when debug.ini was found (room.cpp).
    bool DebugEnabled();
    // Room code ("tr05") for a room index; "#<index>" if out of range.
    void FormatRoomCode(int room, char (&out)[16]);
    int StageCount();
    const char* StageCode(int stage);
    // Room indices [first, end) of a stage.
    void StageRooms(int stage, int& first, int& end);
    // Room being played (after bgchange), or -1.
    int CurrentRoom();
    // Active bgchange.bct2 variant for a gameplay room, or room itself if none/unavailable. Game thread only.
    int ResolveRoomVariant(int room);
    // Base room of a bgchange.bct2 variant (0x61FF70), or room itself if it is none/unavailable. Game thread only.
    int BaseRoom(int room);
    // Number of entry points in a room's .bscn (biorand\ overlay first, then nativePC\), or -1.
    int SceneEntryCount(int room);
    // Why a room can't be warped to (a cutscene slot, id >= 175, or no arc\scene\<room>.arc in the
    // biorand\ overlay or nativePC\), or nullptr if it can.
    const char* WarpRoomProblem(int room);
    // A room is loaded and no phase change is pending.
    bool CanRequestWarp();
    // Changes room like a door with no animation. A bgchange variant id is replaced with its base
    // room, then the active variant is resolved before checking WarpRoomProblem and SceneEntryCount;
    // a room WarpRoomProblem rejects, or the room being played when a flag change since it loaded
    // selects another variant, is skipped (returns false), and an entry the resolved room doesn't
    // have is replaced with entry 0. All are logged. Game thread only.
    bool RequestRoomWarp(int room, int entry);

    // Debug menu (debugmenu.cpp), always installed (F5).
    void InstallDebugMenu(int menuKey);
    // Runs on the game thread each frame while a room is playable. Returns true if it asked for a
    // phase change (warp, save).
    bool DebugMenuOnPlayable();
    // Called by the DirectInput8Create proxy with the new IDirectInput8 object.
    void OnDirectInputCreated(void* directInput);
    // Shared debugmenu/bot helpers (debugmenu.cpp).
    void EnsureInputHooksInstalled();
    void EnsureBotXInputHooksInstalled();
    void EnsureInvincibilityHooksInstalled();
    bool IsInvincible();
    void SetInvincible(bool enabled);
    void TickInvincibility();
    int SavePointForRoom(int room);

    // Loader bot channel (bot.cpp), strictly gated behind debug.ini bot=1.
    bool BotEnabled();
    bool BotSpeedEnabled();
    float BotInitialSpeed();
    void InstallBotChannel();
    void ShutdownBotChannel();
    void BotOnRoomPhaseMain(void* phase, bool playable);
    void BotOnLateFrame();
    void BotOnRoomTransition(int room, int entry);
    bool BotWantsInput();
    bool BotHasVirtualPad(DWORD user);
    bool BotApplyGetDeviceState(DWORD size, void* data, HRESULT& hr);
    bool BotApplyGetDeviceData(DWORD objectSize, void* data, DWORD* count, DWORD flags, HRESULT& hr);
    bool BotApplyXInputGetState(DWORD user, void* xinputState, DWORD& result);
    bool BotApplyXInputGetCapabilities(DWORD user, DWORD flags, void* xinputCaps, DWORD& result);

    // Debug only: logs the placement records and live units of the room being played (spawn.cpp).
    // Game thread only.
    void LogRoomSpawns(int room);
}
