#pragma once

#include <windows.h>

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace enhanced::mods
{
    class ZipSource;
}

namespace enhanced
{
    // Folder that contains re0hd.exe, without a trailing backslash.
    const wchar_t* GameDir();

    // Runs the one-time initialisation that must wait until the game's code is decrypted
    // (serving the zip mods, reading mod.ini, applying patches.dat from the mods, loading *.asi files,
    // the build mismatch message).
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
    // Serves the zip mods' nativePC files through the engine's own file system hook (MtFile's
    // callback table, overlay.cpp, biorand/re0#178). Needs decrypted game code: the deferred init
    // runs it first, before anything reads a zip. Without zip mods it changes nothing.
    void InstallZipFileSystem();

    // The mods\ folder (mods.cpp). InitMods scans <game>\mods\ and builds the file index (a zip's
    // central directory is read, nothing else); it runs once, before the file hooks are installed.
    // Paths given to the lookups are relative to a mod's root, e.g. L"patches.dat" or
    // L"nativePC\\arc\\x.arc". Files of zip mods are only found once EnableZipMods has run.
    void InitMods();
    // True if some zip mod (not dropped) has files.
    bool HaveZipMods();
    // Checks that the game's zlib (inflate, crc32) is where the loader expects it. Needs decrypted code.
    bool InitGameZlib();
    // Checks the CRC of every stored entry of each zip mod with up to 64 MiB of them (with the game's
    // crc32, after InitGameZlib). A zip mod with a bad entry is dropped: taken out of the index, so
    // the mods before it win its files. Logged.
    void VerifyZipMods();
    // Drops every zip mod (the engine hook could not be installed). Logged.
    void DropZipMods(const char* reason);
    // Zip mods can be read from now on (InstallZipFileSystem, once the engine hook is in).
    void EnableZipMods();
    // Reads each mod's mod.ini (names, descriptions, settings). Deferred init, after EnableZipMods.
    void LoadModSettings();
    // True if any mod has a file.
    bool HaveModFiles();
    // Whether the last mod (in load order) that has rel can be read. modName (optional) receives the
    // mod's file or folder name.
    bool HasModFile(const wchar_t* rel, const wchar_t** modName = nullptr);
    // The bytes of rel from the last mod that has it: a folder mod's file, or a zip mod's entry
    // (inflated and CRC-checked). False if no mod has it, or (logged) if it is over maxSize or can't be read.
    bool ReadModFile(const wchar_t* rel, std::vector<uint8_t>& out, size_t maxSize, const wchar_t** modName = nullptr);
    // Full path of rel if the last mod that has it is a folder mod.
    bool FindFolderModFile(const wchar_t* rel, wchar_t (&out)[MAX_PATH * 2]);
    // Whether the last mod that has rel is a zip mod; its size, the zip's modified time and the mod's name.
    bool FindZipModFile(const wchar_t* rel, uint32_t* size, FILETIME* time, const wchar_t** modName);

    // A file of a zip mod, open for reading (OpenZipModFile). A stored entry is read from the zip
    // on each call; a deflated one was inflated (and its CRC checked) when it was opened. One user
    // at a time; the zip itself can be read from several threads.
    struct ZipModFile
    {
        const wchar_t* mod = nullptr; // the zip's name
        uint32_t size = 0;
        uint32_t pos = 0;
        bool inflated = false;
        std::vector<uint8_t> data;       // the whole file, if inflated
        const mods::ZipSource* zip = nullptr; // where a stored entry is read from
        uint64_t offset = 0;             // and where its data starts in the zip
    };
    // Opens rel from the zip mod that has it. False if the last mod that has it is not a zip, or
    // (logged) if it can't be read.
    bool OpenZipModFile(const wchar_t* rel, ZipModFile& out);
    // Reads up to size bytes at file.pos and moves pos on. Returns the count (0 at the end or on an error).
    uint32_t ReadZipModFile(ZipModFile& file, void* buffer, uint32_t size);

    // A loader setting from the mods' mod.ini files (biorand/re0#147), by key (lower case): key from the mod.ini
    // of the mod that gives leader (the last one in load order that has leader), so settings that only make sense
    // together (start, partner, partner_join) come from one mod. modName (optional)
    // receives that mod's file or folder name.
    bool FindModSettingInGroup(const char* leader, const char* key, std::string& value, const wchar_t** modName = nullptr);
    // A game file (relative to nativePC\), whole: from a mod if one has it, else from <game>\nativePC\.
    bool ReadGameFile(const wchar_t* nativeRel, std::vector<uint8_t>& out, size_t maxSize);
    // Whether a game file (relative to nativePC\) is in a mod or in <game>\nativePC\.
    bool GameFileExists(const wchar_t* nativeRel);

    // Room logging and the enhanced-debug.ini options (room.cpp). Needs decrypted game code.
    void InstallRoomHooks();

    // True when enhanced-debug.ini was found (room.cpp).
    bool DebugEnabled();
    // door_skip= from enhanced-debug.ini, if it has one (room.cpp).
    bool DebugDoorSkip(std::string& value);
    // submenu_port=0 in enhanced-debug.ini (room.cpp): the inventory's state machine stays the original, not the C++ port
    // (submenu.cpp), to compare the two. The item box then patches the original, and the bags stay at 6 slots.
    bool DebugSubmenuPortOff();
    // item_box= from enhanced-debug.ini, if it has one (room.cpp): none, typewriter or box, for tests (itembox.cpp); it
    // wins over Options > Enhanced > Item box and the mods' item_box.
    bool DebugItemBox(std::string& mode);
    // config_ini= from enhanced-debug.ini, if it has one (room.cpp): a test instance's own config.ini.
    bool DebugConfigIni(std::string& path);

    // config.ini written when the Options menu closes, if a Video or Controls setting (an sApp item) changed
    // (configsave.cpp). Also the debug config_ini= redirect. After InstallRoomHooks (which reads enhanced-debug.ini),
    // before InstallOptionsMenu (which reads [ENHANCED] from GameConfigPath).
    void InstallConfigSave();
    // The game's config.ini (%LOCALAPPDATA%\CAPCOM\RESIDENT EVIL 0 HD REMASTER\config.ini, as it builds it at 0xDC1FA4),
    // or the debug config_ini= file.
    bool GameConfigPath(wchar_t (&path)[MAX_PATH * 2]);

    // Door skip (doorskip.cpp, biorand/re0#138): Action cuts a door short; with the Door skip setting every door
    // is a plain fade. Also the door timing log. Needs decrypted game code; after InstallRoomHooks (which reads
    // enhanced-debug.ini) and InstallOptionsMenu (which reads the settings).
    void InstallDoorSkip();

    // Enhanced settings in the game's Options menu (optionsmenu.cpp), kept in [ENHANCED] of the game's config.ini.
    void InstallOptionsMenu();
    // Options > Enhanced > Door skip is On.
    bool DoorSkipSetting();
    // Options > Enhanced > Skip intro video / Disable demos are On.
    bool SkipIntroSetting();
    bool DisableDemosSetting();
    // The door skip's hooks are in (doorskip.cpp). The Enhanced page shows a setting only when its hooks are in,
    // and the entry is offered only when it has one.
    bool DoorSkipInstalled();
    // Title screen (title.cpp): skips the intro movie at boot and keeps the attract demo off, by the settings above.
    // Needs decrypted game code; after InstallOptionsMenu (which reads the settings).
    void InstallTitleHooks();
    bool TitleHooksInstalled();

    // The pause menu (pausemenu.cpp): Esc opens it during play, and an Options row opens the in-game Options. Needs
    // decrypted game code. The reload after a death is in deathreload.h.
    void InstallPauseMenu();
    bool PauseMenuInstalled();
    // The game's sound always follows Windows' default output device (audio.cpp): hooks CoCreateInstance for XAudio2
    // 2.7, before the game opens its sound output.
    void InstallAudioFollow();
    // The game is made per-monitor DPI aware before it makes its window (dpi.cpp), so Windows doesn't stretch it on a
    // monitor scaled above 100%.
    void InstallDpiAwareness();
    // Full screen borderless or exclusive (the Fullscreen setting), Alt+Enter, and Alt opening nothing (display.cpp).
    // Before WinMain makes the window and the device; after InstallOptionsMenu (which reads the setting) and
    // InstallConfigSave.
    void InstallDisplay();
    bool DisplayInstalled();
    // Options > Enhanced > Fullscreen is Exclusive (else Borderless, the default).
    bool FullscreenExclusiveSetting();
    // Sets it and saves [ENHANCED], as the Enhanced page does (the bot's DisplayTest). Any thread.
    void SetFullscreenExclusiveSetting(bool exclusive);
    // Bot DisplayTest (debug action 22): 0 reports the window ("fs1 borderless st96000000 0,0 2560x1440 cl2560x1440
    // t1"), 1 posts Alt+Enter to the window, 2 Alt alone, 3 SC_KEYMENU (arg: its key), 4 sets the Fullscreen setting
    // (arg 1 exclusive), 5 reports the monitor, back buffer, picture and menu mode, 6 maps the screen point arg = x | y << 16
    // as the game's ScreenToClient does (the mouse). Any thread.
    bool DisplayTest(int op, int arg, char* out, size_t size);
    // config.ini written by the game thread's next frame if an sApp item changed (configsave.cpp), as when the Options
    // close; why goes in the log (a string literal).
    void RequestConfigWrite(const char* why);
    // Bot AudioTest (debug action 19): op 0 reports, 1 makes the output again on Windows' default device (as a device
    // change would), 2 on XAudio2 device `index`. message: "on dev 0/1 rebinds 1 fail 0 src 3/9 cyc y". Any thread.
    void AudioTest(int op, int index, char* message, size_t size);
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
    // The debug menu's Save game (debugmenu.cpp): why the save screen can't open now ("game over", "during an event",
    // "not in a game"...), or nullptr. Reads only: any thread (guarded).
    const char* DebugSaveRefusal();
    // Opens the save screen without an Ink Ribbon, after checking DebugSaveRefusal again. From the cRoomPhaseMain hook
    // with the room playable (bot SaveGame, debug action 20).
    bool DebugOpenSaveScreen();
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

    // Loader bot channel (bot.cpp), strictly gated behind enhanced-debug.ini bot=1.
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

    // Item box (itembox.cpp): takes its mode from Options > Enhanced (Item box, Leave with item box) or a mod's
    // mod.ini item_box, and installs the item box and the save data hooks. Needs decrypted game code; runs after
    // InstallOptionsMenu (the settings), the *.asi plugins and InstallSubmenuPort.
    void InstallItemBox();
    // True when the item box hooks are installed (a mode other than none).
    bool ItemBoxEnabled();
    // Whether the item box can be offered: its save data hooks are in (the game code matches and re0box isn't
    // loaded). The Enhanced page shows its settings only then.
    bool ItemBoxAvailable();
    // Options > Enhanced (read once, when the item box installs): Item box (0 none, 1 typewriters, 2 boxes in the save
    // rooms), Item box UI (the RE1-style list), Place items on floor (Leave drops the item).
    int ItemBoxModeSetting();
    bool ItemBoxUISetting();
    bool PlaceItemsSetting();
    // Debug only (enhanced-debug.ini box_items=): replaces the box contents. Game thread only.
    void ItemBoxDebugFill(const std::vector<std::pair<int, int>>& items);
    // Debug only (debug menu, bot): opens the item box screen from anywhere, as a typewriter does. Game
    // thread, room playable. On false, *reason says why (the item box is off, already open, ...).
    // Opens the item box screen now, as the typewriter's choice does (itembox.cpp); why is for the log. False, with the
    // reason, if it can't.
    bool ItemBoxOpen(const char* why, const char** reason);
    // Whether the item box screen is open.
    bool ItemBoxIsOpen();
    // Item box = Boxes (itemboxroom.cpp): places a box in each save room. Called by the item box install.
    bool InstallItemBoxRooms();
    // Each frame of room play (room.cpp): the box's examine, lid and opening.
    void ItemBoxRoomTick();
    bool ItemBoxDebugOpen(const char** reason);

    // Debug only: logs the placement records and live units of the room being played (spawn.cpp).
    // Game thread only.
    void LogRoomSpawns(int room);
}
