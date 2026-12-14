#pragma once

#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace biorand
{
    // Folder that contains re0hd.exe, without a trailing backslash.
    const wchar_t* GameDir();

    // Runs the one-time initialisation that must wait until the game's code is decrypted
    // (applying patches.dat from the mods, loading *.asi files, the build mismatch message).
    // Calls made while .text is still encrypted return without latching so a post-unpack
    // hook can run initialisation later. Thread-safe.
    void RunDeferredInit();

    // Returns true if exe is loaded at 0x00400000 with decrypted OEP bytes at 0x00C48248.
    bool IsExeTextDecrypted(HMODULE exe);

    // Returns true if exe is loaded at 0x00400000 with valid PE/OEP layout whose OEP bytes
    // are still encrypted (as opposed to permanent image-base or PE layout mismatches).
    bool IsExeTextEncrypted(HMODULE exe);

    // Reads patches.dat (the last mod that has one) and applies validated memory patches to the exe.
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

    // Redirection of nativePC files to the mods and file-open logging (overlay.cpp). Loads the
    // mods first (InitMods).
    void InstallFileHooks(HMODULE exe);

    // The mods\ folder (mods.cpp). InitMods scans <game>\mods\, extracts zips to mods\.cache\ and
    // builds the file index; it runs once, before the file hooks are installed. Paths given to the
    // lookups are relative to a mod's root, e.g. L"patches.dat" or L"nativePC\\arc\\x.arc".
    void InitMods();
    // True if any mod has a file.
    bool HaveModFiles();
    // Full path of rel in the last mod (in load order) that has it. modName (optional) receives
    // the mod's file or folder name.
    bool FindModFile(const wchar_t* rel, wchar_t (&out)[MAX_PATH * 2], const wchar_t** modName = nullptr);
    // A loader setting from the mods' mod.ini files (biorand/re0#147), by key (lower case): the value from the
    // last mod (in load order) whose mod.ini has it. modName (optional) receives that mod's file or folder name.
    bool FindModSetting(const char* key, std::string& value, const wchar_t** modName = nullptr);
    // key from the mod.ini of the mod that gives leader (the last one that has leader), so settings that only
    // make sense together (start, partner, partner_join; item_box, allow_leave) come from one mod.
    bool FindModSettingInGroup(const char* leader, const char* key, std::string& value, const wchar_t** modName = nullptr);
    // Whether any mod has a mod.ini. Old start.ini/seed.ini files are only read when none has: a seed made
    // before biorand/re0#147 on its own.
    bool AnyModIni();
    // Full path of a game file (relative to nativePC\): from a mod if one has it, else <game>\nativePC\.
    bool ResolveGameFile(const wchar_t* nativeRel, wchar_t (&out)[MAX_PATH * 2]);

    // Room logging and the biorand-debug.ini options (room.cpp). Needs decrypted game code.
    void InstallRoomHooks();

    // True when biorand-debug.ini was found (room.cpp).
    bool DebugEnabled();
    // door_skip= from biorand-debug.ini, if it has one (room.cpp).
    bool DebugDoorSkip(std::string& value);

    // Door skip (doorskip.cpp, biorand/re0#138): Action cuts a door short; with the Door skip setting every door
    // is a plain fade. Also the door timing log. Needs decrypted game code; after InstallRoomHooks (which reads
    // biorand-debug.ini) and InstallOptionsMenu (which reads the settings).
    void InstallDoorSkip();

    // Enhanced settings in the game's Options menu (optionsmenu.cpp), kept in [ENHANCED] of the game's config.ini.
    void InstallOptionsMenu();
    // Options > Enhanced > Door skip is On.
    bool DoorSkipSetting();
    // The door skip's hooks are in (doorskip.cpp); the Enhanced entry is offered only then.
    bool DoorSkipInstalled();
    // Draws the "Enhanced" label into the option textures as the game loads them (optionstex.cpp).
    void InstallOptionsLabel();
    // The page title's copy of the label was drawn into op_wd06 the last time it loaded.
    bool EnhancedTitleDrawn();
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
    // Number of entry points in a room's .bscn (from the mods first, then nativePC\), or -1.
    int SceneEntryCount(int room);
    // Why a room can't be warped to (a cutscene slot, id >= 175, or no arc\scene\<room>.arc in the
    // mods or nativePC\), or nullptr if it can.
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

    // Loader bot channel (bot.cpp), strictly gated behind biorand-debug.ini bot=1.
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

    // Item box (itembox.cpp): reads its settings from the mods' mod.ini (seed.ini before #147) and installs the typewriter item box and
    // the save data hooks. Needs decrypted game code; runs after the *.asi plugins are loaded.
    void InstallItemBox();
    // True when the item box hooks are installed (item_box=typewriter).
    bool ItemBoxEnabled();
    // Debug only (biorand-debug.ini box_items=): replaces the box contents. Game thread only.
    void ItemBoxDebugFill(const std::vector<std::pair<int, int>>& items);
    // Debug only (debug menu, bot): opens the item box screen from anywhere, as a typewriter does. Game
    // thread, room playable. On false, *reason says why (no item box in this seed, already open, ...).
    bool ItemBoxDebugOpen(const char** reason);

    // Debug only: logs the placement records and live units of the room being played (spawn.cpp).
    // Game thread only.
    void LogRoomSpawns(int room);
}
