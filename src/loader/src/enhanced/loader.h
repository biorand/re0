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
    // Fingerprint of the loaded mods (names, zip entry CRCs, folder file names and sizes), for the co-op
    // handshake. Computed on first call, after InitMods.
    uint64_t ModsHash();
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
    // together (start, partner, partner_join; item_box, allow_leave) come from one mod. modName (optional)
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
    // The path of enhanced-debug.ini: the RE0_ENHANCED_DEBUG_INI environment variable, else <game>\enhanced-debug.ini
    // (room.cpp; the file may not exist). False when the path does not fit. Any thread, from DllMain on.
    bool DebugIniPath(wchar_t (&path)[MAX_PATH * 2]);
    // door_skip= from enhanced-debug.ini, if it has one (room.cpp).
    bool DebugDoorSkip(std::string& value);
    // config_ini= from enhanced-debug.ini, if it has one (room.cpp): a test instance's own config.ini.
    bool DebugConfigIni(std::string& path);

    // config.ini written when the Options menu closes, if a Video or Controls setting (an sApp item) changed
    // (configsave.cpp). Also the debug config_ini= redirect. After InstallRoomHooks (which reads enhanced-debug.ini),
    // before InstallOptionsMenu (which reads [ENHANCED] from GameConfigPath).
    void InstallConfigSave();
    // The Controls page's rebuilds of the players' controls (sGamePad::setControlType, setKeyboardType) on the game
    // thread between frames (padsettings.cpp). InstallConfigSave installs it once its frame hook is in, and that hook
    // calls PadSettingsFrame after each frame's moves.
    void InstallPadSettings();
    void PadSettingsBeforeFrame();
    void PadSettingsFrame();
    // Whether this process applied its save file's options (cSaveManager::applySystemData: the title's read, a new
    // file), watched from start-up (padsettings.cpp). A co-op guest that joined from its title's "Press any key" never
    // did; sync_glue.cpp reads and applies them then.
    void InstallSavedOptionsWatch();
    bool SavedOptionsApplied();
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
    // Test (bot CoopTest 15): the door skip mode from the next door on, as door_skip= would set it: 0 off,
    // 1 always, 2 press; -1 back to enhanced-debug.ini's door_skip= (or the setting) as at start-up. Lets one game
    // session switch which PC skips (the co-op mixed door skip cases) without a restart.
    void DoorSkipDebugMode(int mode);
    // A door transition (sDoorLoad) is running: where it goes, and its model and direction as it started (before door
    // skip made them 0). Game thread only.
    bool DoorInProgress(int& room, int& entry, int& model, int& direction);
    // Title screen (title.cpp): skips the intro movie at boot and keeps the attract demo off, by the settings above.
    // Needs decrypted game code; after InstallOptionsMenu (which reads the settings).
    void InstallTitleHooks();
    bool TitleHooksInstalled();

    // The pause menu (pausemenu.cpp): Esc opens it during play, and an Options row opens the in-game Options. Needs
    // decrypted game code. The reload after a death is in deathreload.h.
    void InstallPauseMenu();
    // The player chose Quit Game (the pause menu's, or the Options' in game): noted by pausemenu.cpp and configsave.cpp;
    // taken once on the title that follows (co-op: a guest that quits leaves the session). Notes older than a minute
    // don't count.
    void NotePlayerQuit();
    bool TakePlayerQuit();
    bool PauseMenuInstalled();
    // Something that may hold an Esc back from opening the pause menu, asked when Esc would open it (co-op: an Esc the
    // co-op code pressed itself to close a menu or skip a movie, the other player's game over coming): returns why, or
    // nullptr. Game thread.
    using PauseEscBlocker = const char* (*)();
    void SetPauseEscBlocker(PauseEscBlocker blocker);
    // Whether the pause menu's Options are open, or fading out or in around it (game thread).
    bool PauseMenuOptionsBusy();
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
    // have is replaced with entry 0. All are logged. Game thread only. model / direction: a door's animation
    // (the co-op spectator follows the other player through its door with it); 0 is the plain fade.
    bool RequestRoomWarp(int room, int entry, int model = 0, int direction = 0);

    // Debug menu (debugmenu.cpp), installed unless menu=0 (F5). menu=false hooks only the late frame
    // (sGameTool::move) for co-op and invites, with no menu key, invincibility or menu drawing.
    void InstallDebugMenu(int menuKey, bool menu);
    // Runs on the game thread each frame while a room is playable. Returns true if it asked for a
    // phase change (warp, save).
    bool DebugMenuOnPlayable();
    // The debug menu's Save game (debugmenu.cpp): why the save screen can't open now ("game over", "during an event",
    // "not in a game"...), or nullptr. Reads only: any thread (guarded).
    const char* DebugSaveRefusal();
    // Opens the save screen without an Ink Ribbon, after checking DebugSaveRefusal again. From the cRoomPhaseMain hook
    // with the room playable (bot SaveGame, debug action 20).
    bool DebugOpenSaveScreen();
    // Tests (bot CoopTest 42): opens or closes the debug menu as F5 does, without the keyboard focus F5 needs.
    bool DebugMenuTestOpen(bool open);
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
    // bot_pipe= (default "re0-enhanced-bot"), without the \\.\pipe\ prefix.
    const char* BotPipeName();
    void InstallBotChannel();
    void InstallKeyboardFocusHook();
    // #176: a co-op session that went live at runtime: the room-transition hook and the keyboard focus
    // hook that a co-op ini installs at boot (both once).
    void EnsureCoopRoomHooks();
    void ShutdownBotChannel();
    void BotOnRoomPhaseMain(void* phase, bool playable);
    void BotOnLateFrame();
    void BotOnRoomTransition(int room, int entry);
    bool BotWantsInput();
    // Test only (co-op CoopTest 17's struggle): presses the given DirectInput keys for ttlFrames frames, as a bot input command would.
    void BotTestPressKeys(const uint8_t* dik, size_t count, uint32_t ttlFrames);
    bool BotHasVirtualPad(DWORD user);
    bool BotApplyGetDeviceState(DWORD size, void* data, HRESULT& hr);
    bool BotApplyGetDeviceData(DWORD objectSize, void* data, DWORD* count, DWORD flags, HRESULT& hr);
    bool BotApplyXInputGetState(DWORD user, void* xinputState, DWORD& result);
    bool BotApplyXInputGetCapabilities(DWORD user, DWORD flags, void* xinputCaps, DWORD& result);

    // Item box (itembox.cpp): reads its settings from the mods' mod.ini and installs the typewriter item box and
    // the save data hooks. Needs decrypted game code; runs after the *.asi plugins are loaded.
    void InstallItemBox();
    // True when the item box hooks are installed (item_box=typewriter).
    bool ItemBoxEnabled();
    // Debug only (enhanced-debug.ini box_items=): replaces the box contents. Game thread only.
    void ItemBoxDebugFill(const std::vector<std::pair<int, int>>& items);
    // Debug only (debug menu, bot): opens the item box screen from anywhere, as a typewriter does. Game
    // thread, room playable. On false, *reason says why (the item box is off, already open, ...).
    bool ItemBoxDebugOpen(const char** reason);
    // Debug only (bot CoopTest 44): while the box is open, moves the one-slot item in the controlled character's bag
    // slot arg into the box's first free view slot, or (arg 0x100 + slot) the view slot's item into the bag.
    bool ItemBoxDebugMove(int arg, const char** reason);
    // Co-op (coop/box_sync.h): one box for both players. Items are (id, count) without fillers. Game thread.
    using ItemBoxItems = std::vector<std::pair<int, int>>;
    // Called after the box screen closed, with the box when it opened and now.
    void ItemBoxSetCloseListener(void (*listener)(const ItemBoxItems& atOpen, const ItemBoxItems& atClose));
    bool ItemBoxIsOpen();
    // While keep is true, a slot the game stores (sSaveManager storeGameData) leaves the box saved with that slot as it
    // was: co-op's capture stores into a slot it borrows in memory and puts back. Game thread.
    void ItemBoxKeepSlotRecords(bool keep);
    // The box (while it is open: as it was when it opened). Returns a number that changes when this PC
    // replaced the box itself (a new game, a loaded slot, box_items=), not when ItemBoxReplace did.
    uint32_t ItemBoxContents(ItemBoxItems& out);
    // Replaces the box. False while it is open or when the box is off.
    bool ItemBoxReplace(const ItemBoxItems& items);
    // While the box is open: the box as it is now, the view's changes included. False when it isn't open, or while the
    // game is between the steps of an exchange (the next frame has it).
    bool ItemBoxLiveContents(ItemBoxItems& out);
    // Called at the typewriter's choice (item_box=typewriter), with box true when the box was chosen. For the box,
    // false refuses it: the choice is then a No. For a save or a No, the return value is ignored.
    void ItemBoxSetChoiceListener(bool (*listener)(bool box));
    // The blank-mirror guard (save_guard.h, the save write hook in itembox.cpp): this game's copy of data0.bin is the
    // file's (it read the whole file, or wrote the file). Until then a write of data0.bin is refused while the file
    // exists. Any thread.
    bool SaveFileReadHere();
    // The mod's item box mode: 0 none (or not installed), 1 typewriter (the typewriter's choice), 2 box (its own save
    // points, bit 0x80).
    int ItemBoxMode();

    // Debug only: logs the placement records and live units of the room being played (spawn.cpp).
    // Game thread only.
    void LogRoomSpawns(int room);
}
