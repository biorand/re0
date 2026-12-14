// Room tracking and debug options for automated in-game tests.
//
// Always on: every room the game loads is logged ("room load: tr05 (5)"), and "room=tr05" is
// logged once the room is playable, so the harness can wait for it.
//
// The F5 debug menu is always on (debugmenu.cpp). The automated-test options (warp, give, spawn
// log) are off unless <game>\biorand-debug.ini exists, or the BIORAND_DEBUG_INI environment
// variable names an ini file. It is never read from a mod, and seed zips never contain it.
//
// Game hooks (Jan 28 2025 build, see the Loader and Executable wiki pages):
//  * cRoomPhaseMain::update, vtable slot at .rdata 0xCE6BAC (0x608AD0). Runs on the game thread
//    every frame while a room is being played; sub-state +0x08 == 2 is normal play. Debug actions
//    run here, after the original update, the same way a room script's door opcode would.
//  * sRoomControl::loadRoom (0x611480), called from 0x60F7EE and 0x610047. Loads a room's arcs.
//  * The scene lookup in the room transition (call at 0x61E576), to check the entry
//    against the loaded room's entry count before the player is placed.

#include "bot_format.h"
#include "coop/coop.h"
#include "guard.h"
#include "hook.h"
#include "loader.h"
#include "log.h"
#include "scene_format.h"

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <vector>

#ifdef _MSC_VER
#include <intrin.h>
#endif

namespace
{
    // Game addresses.
    constexpr uintptr_t kRoomPhaseMainUpdateSlot = 0xCE6BAC; // cRoomPhaseMain vtable (0xCE6B90) slot 7
    constexpr uintptr_t kRoomPhaseMainUpdate = 0x608AD0;
    constexpr uintptr_t kLoadRoom = 0x611480;            // __thiscall(sRoomControl*, int room), ret 4
    constexpr uintptr_t kLoadRoomCallSites[] = {0x60F7EE, 0x610047};
    constexpr uintptr_t kRoomControl = 0xDCBEB4;         // sRoomControl*
    constexpr uintptr_t kDoorLoad = 0xDCBEB8;            // sDoorLoad*
    constexpr uintptr_t kDoorLoadRequest = 0x552AE0;     // __thiscall(sDoorLoad*, room, entry, doorModel, doorDir), ret 0x10
    constexpr uintptr_t kItemManager = 0xDCBF44;         // sItem*
    constexpr uintptr_t kFlagManager = 0xDCC014;         // sFlag*
    constexpr uintptr_t kBgChangeManager = 0xDCFFFC;     // bgchange.bct2 table manager
    constexpr size_t kBgChangeTreeHead = 0x28;           // std::map::_Myhead
    constexpr size_t kBgChangeTreeRoot = 0x04;           // _Myhead->_Parent (root node)
    constexpr uintptr_t kResolveBgChangeRoom = 0x61FE90; // int __cdecl(int room)
    constexpr uintptr_t kCanonicalRoom = 0x61FF70;       // int __cdecl(int room): variant -> base room
    constexpr uintptr_t kStageCodes = 0xDB1110;          // const char* [12]
    constexpr uintptr_t kStageBaseRoomIndex = 0xDB0B70;  // u32 [11]
    constexpr int kStageCount = 11;
    constexpr int kRoomCount = 0x163;
    // sRoomControl::changeRoom (0x610C60) asserts room <= 0xAE. The slots above it (the dt, ds, dd,
    // dc and dp stages) are cutscene stages and can't be warped to.
    constexpr int kWarpRoomCount = 0xAF;
    // Room transition (sSceneInfo, 0x61E2C0): __thiscall(mgr, room, entry, flags). Its only caller is
    // changeRoom (0x610C99). It gets the room's scene object with 0x61E0F0 (__thiscall(mgr, room,
    // flags), ret 8), called at 0x61E576, and then places the players at scene entry `entry`
    // (0x61ED50), which only checks entry < 16.
    constexpr uintptr_t kSceneForRoom = 0x61E0F0;
    constexpr uintptr_t kSceneForRoomCallSite = 0x61E576;
    constexpr uintptr_t kSceneForRoomReturn = 0x61E57B;
    constexpr uintptr_t kRoomTransition = 0x61E2C0;          // __thiscall(sSceneInfo*, room, entry, flags), ret 0xC
    constexpr uintptr_t kRoomTransitionCallSite = 0x610C99;  // only call inside sRoomControl::changeRoom (0x610C60)
    // In the transition's frame at that call: the entry argument, relative to the stack pointer
    // after the function's prologue (sub esp,0x14 and four pushes), is at +0x2C.
    constexpr size_t kTransitionEntryArg = 0x2C;
    // Scene object: resolved room (after bgchange) at +0x0C, entry count at +0x9F24 (entries of
    // 0x48 bytes at +0x9AA4, at most 16), copied from rSceneInfo (+0xA0 count, +0xAC entries).
    constexpr size_t kSceneRoom = 0x0C;
    constexpr size_t kSceneEntryCount = 0x9F24;
    constexpr int kMaxEntries = 16;

    // sRoomControl fields.
    constexpr size_t kRoomControlPendingPhase = 0xB8 + 0x18; // requested phase, -1 when none
    constexpr size_t kRoomControlRoom = 0x114;               // room being played (after bgchange)
    // cRoomPhaseMain fields.
    constexpr size_t kRoomPhaseMainState = 0x08;
    constexpr int kRoomPhaseMainPlaying = 2;
    // sItem: Rebecca's bag at +0x20: { i32; { i32 id; i32 count; } items[6]; personal item; equipped index }
    // (see the Item IDs wiki page).
    constexpr size_t kRebeccaBag = 0x20;
    constexpr size_t kRebeccaBagSlots = kRebeccaBag + 4;
    constexpr uintptr_t kBagAddItem = 0x4DB4C0; // int __thiscall(bag*, id, count), ret 8: slot or -1
    constexpr int kBagSlots = 6;

    using RoomPhaseUpdateFn = uintptr_t(__thiscall*)(void* self, int arg);
    using LoadRoomFn = uintptr_t(__thiscall*)(void* self, int room);
    using DoorLoadRequestFn = void(__thiscall*)(void* self, int room, int entry, int doorModel, int doorDir);
    using BgChangeRoomFn = int(__cdecl*)(int room);
    using BagAddFn = int(__thiscall*)(void* bag, int id, int count);

    bool IsTwoSlotItem(int id)
    {
        constexpr int kTwoSlot[] = {5, 6, 7, 8, 9, 11, 12, 23, 104};
        for (int t : kTwoSlot)
            if (id == t)
                return true;
        return false;
    }

    RoomPhaseUpdateFn s_realRoomPhaseMainUpdate;

    struct Warp
    {
        int room;
        int entry;
    };

    struct DebugConfig
    {
        bool enabled;
        bool warpSet;
        Warp warp;
        std::vector<Warp> warpList;
        int warpDelayMs = 1500;
        int warpKey = VK_F9;
        std::vector<std::pair<int, int>> give;     // item id, count
        std::vector<std::pair<int, int>> boxItems; // item id, count
        bool boxItemsSet = false;
        bool menu = true;
        int menuKey = VK_F5;
        bool spawnLog = true;
        int spawnLogDelayMs = 1000;
        biorand::bot::BotIniConfig bot;
    } s_debug;

    // Incremented by every loadRoom; the playable-room line is logged once per load.
    volatile LONG s_loadCount;
    LONG s_loggedLoad = -1;
    bool s_firstRoomDone;
    ULONGLONG s_playingSince;
    // Playable time in the current room, for the spawn log (paused during events).
    ULONGLONG s_roomPlayMs;
    ULONGLONG s_lastPlayTick;
    LONG s_spawnLoggedLoad = -1;
    size_t s_warpListNext;
    bool s_keyWasDown;
    bool s_bgChangeFaultLogged;

    // Seed start room (mod.ini, written by the door randomizer; start.ini before biorand/re0#147). A new game starts on the train in
    // tr07; the loader then warps to pl0f entry 0, whose entry event (the plant rejoin) brings Billy
    // into the party, and from there to the start room. Solo (partner=0, biorand/re0#164): straight to
    // the start room, and Billy joins the same way, through pl0f, the first time Rebecca reaches
    // partner_join=<room>:<entry> (the final rooms need both), then back to that room and entry.
    constexpr int kNewGameRoom = 0x07;     // tr07
    constexpr int kPartnerJoinRoom = 0x9C; // pl0f
    constexpr ULONGLONG kStartDelayMs = 1000;
    constexpr uintptr_t kPlayerManager = 0xDCBF3C; // sPlayer*
    constexpr size_t kPlayerPartner = 0x3C;        // partner unit, null without one
    enum class StartStep
    {
        Idle,
        Joining, // warped to pl0f; then to s_joinTarget
    };
    bool s_startSet;
    Warp s_start;
    bool s_startPartner = true;
    bool s_partnerJoinSet;
    Warp s_partnerJoin;
    Warp s_joinTarget;
    StartStep s_startStep = StartStep::Idle;
    ULONGLONG s_startPlayableSince;
    // The room load (s_loadCount) a loader warp (RequestRoomWarp: the start, the debug options, the bot)
    // caused, so a warp into tr07 is not taken for a new game (biorand/re0#124, #165). -1: none.
    LONG s_warpLoad = -1;

    template <typename T>
    T Read(uintptr_t address)
    {
        return *reinterpret_cast<const T*>(address);
    }

    // "tr05" for room index 5. Out of range: "#<index>".
    void RoomCode(int index, char (&out)[16])
    {
        auto bases = reinterpret_cast<const uint32_t*>(kStageBaseRoomIndex);
        auto codes = reinterpret_cast<const char* const*>(kStageCodes);
        if (index >= 0 && index < kRoomCount)
        {
            for (int s = kStageCount - 1; s >= 0; s--)
            {
                if (static_cast<uint32_t>(index) >= bases[s])
                {
                    sprintf_s(out, "%.2s%02x", codes[s], index - static_cast<int>(bases[s]));
                    return;
                }
            }
        }
        sprintf_s(out, "#%d", index);
    }

    // Parses a room code ("tr05", "sh1e") or a room index ("5", "0x24"). Returns -1 if invalid.
    int ParseRoom(const char* s)
    {
        if (s[0] == '\0')
            return -1;
        char* end;
        if (s[0] >= '0' && s[0] <= '9')
        {
            long v = std::strtol(s, &end, 0);
            return *end == '\0' && v >= 0 && v < kRoomCount ? static_cast<int>(v) : -1;
        }
        if (std::strlen(s) != 4 || !std::isxdigit(static_cast<unsigned char>(s[2])) ||
            !std::isxdigit(static_cast<unsigned char>(s[3])))
            return -1;
        auto bases = reinterpret_cast<const uint32_t*>(kStageBaseRoomIndex);
        auto codes = reinterpret_cast<const char* const*>(kStageCodes);
        long hex = std::strtol(s + 2, &end, 16);
        for (int st = 0; st < kStageCount; st++)
        {
            if (_strnicmp(codes[st], s, 2) != 0)
                continue;
            int index = static_cast<int>(bases[st]) + static_cast<int>(hex);
            int next = st + 1 < kStageCount ? static_cast<int>(bases[st + 1]) : kRoomCount;
            return index < next ? index : -1;
        }
        return -1;
    }

    // "<room>[:<entry>]"
    bool ParseWarp(const char* s, Warp& warp)
    {
        char room[32];
        const char* colon = std::strchr(s, ':');
        size_t len = colon != nullptr ? static_cast<size_t>(colon - s) : std::strlen(s);
        if (len == 0 || len >= sizeof(room))
            return false;
        std::memcpy(room, s, len);
        room[len] = '\0';
        warp.room = ParseRoom(room);
        warp.entry = 0;
        if (colon != nullptr)
        {
            char* end;
            if (colon[1] < '0' || colon[1] > '9')
                return false;
            long entry = std::strtol(colon + 1, &end, 0);
            if (*end != '\0' || entry < 0 || entry >= 16)
                return false;
            warp.entry = static_cast<int>(entry);
        }
        return warp.room >= 0;
    }

    void Trim(char*& s)
    {
        while (*s == ' ' || *s == '\t')
            s++;
        size_t n = std::strlen(s);
        while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n'))
            s[--n] = '\0';
    }

    void ApplyOption(char* key, char* value)
    {
        Warp warp;
        if (_stricmp(key, "warp") == 0)
        {
            if (!ParseWarp(value, warp))
                biorand::Log("debug: bad warp '%s' (expected <room>:<entry>, e.g. tr05:0)", value);
            else if (const char* problem = biorand::WarpRoomProblem(warp.room))
                biorand::Log("debug: bad warp '%s' (%s)", value, problem);
            else
            {
                s_debug.warpSet = true;
                s_debug.warp = warp;
            }
        }
        else if (_stricmp(key, "warp_list") == 0)
        {
            char* next = nullptr;
            for (char* tok = strtok_s(value, ",", &next); tok != nullptr; tok = strtok_s(nullptr, ",", &next))
            {
                Trim(tok);
                const char* problem = nullptr;
                if (!ParseWarp(tok, warp))
                    biorand::Log("debug: bad warp_list entry '%s'", tok);
                else if ((problem = biorand::WarpRoomProblem(warp.room)) != nullptr)
                    biorand::Log("debug: bad warp_list entry '%s' (%s)", tok, problem);
                else
                    s_debug.warpList.push_back(warp);
            }
        }
        else if (_stricmp(key, "warp_delay_ms") == 0)
        {
            s_debug.warpDelayMs = std::atoi(value);
        }
        else if (_stricmp(key, "warp_key") == 0)
        {
            // Virtual-key code, e.g. 0x78 (F9).
            s_debug.warpKey = static_cast<int>(std::strtol(value, nullptr, 0));
        }
        else if (_stricmp(key, "menu") == 0)
        {
            s_debug.menu = std::atoi(value) != 0;
        }
        else if (_stricmp(key, "menu_key") == 0)
        {
            // Virtual-key code, e.g. 0x74 (F5).
            s_debug.menuKey = static_cast<int>(std::strtol(value, nullptr, 0));
        }
        else if (_stricmp(key, "spawn_log") == 0)
        {
            s_debug.spawnLog = std::atoi(value) != 0;
        }
        else if (_stricmp(key, "spawn_log_delay_ms") == 0)
        {
            s_debug.spawnLogDelayMs = std::atoi(value);
        }
        else if (_stricmp(key, "give") == 0)
        {
            // <item id>[:<count>], repeatable.
            char* end;
            long id = std::strtol(value, &end, 0);
            long count = *end == ':' ? std::strtol(end + 1, &end, 0) : 1;
            // Two-slot items go through the game's own bag function, which adds the filler slot.
            if (*end == '\0' && id > 1 && id < 180 && count > 0)
                s_debug.give.emplace_back(static_cast<int>(id), static_cast<int>(count));
            else
                biorand::Log("debug: bad give '%s' (expected <item id>[:<count>])", value);
        }
        else if (_stricmp(key, "box_items") == 0)
        {
            // <item id>[:<count>],...: the item box contents (item_box=typewriter only).
            char* next = nullptr;
            for (char* tok = strtok_s(value, ",", &next); tok != nullptr; tok = strtok_s(nullptr, ",", &next))
            {
                Trim(tok);
                char* end;
                long id = std::strtol(tok, &end, 0);
                long count = *end == ':' ? std::strtol(end + 1, &end, 0) : 1;
                if (*end == '\0' && id > 1 && id < 180 && count >= 0)
                    s_debug.boxItems.emplace_back(static_cast<int>(id), static_cast<int>(count));
                else
                    biorand::Log("debug: bad box_items entry '%s'", tok);
            }
            s_debug.boxItemsSet = true;
        }
        else if (biorand::bot::ParseBotIniOption(key, value, s_debug.bot))
        {
            if (_stricmp(key, "bot") == 0)
                biorand::Log("debug: bot=%s", s_debug.bot.botEnabled ? "1" : "0");
            else if (_stricmp(key, "bot_speed") == 0 && s_debug.bot.speedEnabled)
                biorand::Log("debug: bot_speed=%.2fx", s_debug.bot.initialSpeed);
            else if (_stricmp(key, "bot_pipe") == 0)
                biorand::Log("debug: bot_pipe=%s", s_debug.bot.pipeName);
        }
        else
        {
            biorand::Log("debug: unknown option '%s'", key);
        }
    }

    // The seed's start, from the mods' mod.ini files (start.ini before biorand/re0#147):
    //   start=<room>:<entry>          where a new game starts (door randomizer)
    //   partner=0|1                   0: Solo, Billy does not join at the start (default 1)
    //   partner_join=<room>:<entry>   Solo: Billy joins the first time this room is reached
    // Part of a seed, not a debug option, so it is read whether or not biorand-debug.ini exists.
    void LoadStartConfig()
    {
        // mod.ini (biorand/re0#147): the start keys all come from the mod that gives start, so two seeds
        // can't mix. A seed made before #147 has start.ini instead; it is only read when no mod has a
        // mod.ini at all (an old seed left in mods\ can't change a new one).
        std::string config;
        std::string start;
        const wchar_t* modName = nullptr;
        if (biorand::FindModSettingInGroup("start", "start", start, &modName))
        {
            biorand::LogW(L"start: start, partner, partner_join from the mod.ini of %s", modName);
            config = "start=" + start + "\n";
            for (const char* key : {"partner", "partner_join"})
            {
                std::string value;
                if (biorand::FindModSettingInGroup("start", key, value))
                    config += std::string(key) + "=" + value + "\n";
            }
        }
        else if (!biorand::AnyModIni())
        {
            wchar_t path[MAX_PATH * 2];
            if (!biorand::FindModFile(L"start.ini", path, &modName))
                return;
            biorand::LogW(L"start: start.ini from %s (a seed made before mod.ini)", modName);
            HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
            if (f == INVALID_HANDLE_VALUE)
                return;
            char buffer[4096];
            DWORD read = 0;
            BOOL ok = ReadFile(f, buffer, sizeof(buffer), &read, nullptr);
            CloseHandle(f);
            if (!ok)
                return;
            config.assign(buffer, read);
        }
        else
        {
            return;
        }
        std::vector<char> text(config.begin(), config.end());
        text.push_back('\0');

        char* next = nullptr;
        for (char* line = strtok_s(text.data(), "\r\n", &next); line != nullptr; line = strtok_s(nullptr, "\r\n", &next))
        {
            Trim(line);
            if (_strnicmp(line, "partner=", 8) == 0)
            {
                s_startPartner = atoi(line + 8) != 0;
                biorand::Log("start: partner=%d", s_startPartner ? 1 : 0);
                continue;
            }
            if (_strnicmp(line, "partner_join=", 13) == 0)
            {
                Warp join;
                char joinCode[16];
                if (!ParseWarp(line + 13, join) || biorand::WarpRoomProblem(join.room) != nullptr)
                {
                    biorand::Log("start: bad partner_join '%s'", line + 13);
                }
                else
                {
                    s_partnerJoinSet = true;
                    s_partnerJoin = join;
                    RoomCode(join.room, joinCode);
                    biorand::Log("start: the partner joins in %s:%d", joinCode, join.entry);
                }
                continue;
            }
            if (_strnicmp(line, "start=", 6) != 0)
                continue;
            Warp warp;
            char code[16];
            if (!ParseWarp(line + 6, warp))
            {
                biorand::Log("start: bad start '%s' (expected <room>:<entry>)", line + 6);
            }
            else if (const char* problem = biorand::WarpRoomProblem(warp.room))
            {
                biorand::Log("start: bad start '%s' (%s)", line + 6, problem);
            }
            else
            {
                s_startSet = true;
                s_start = warp;
                RoomCode(warp.room, code);
                biorand::Log("start: a new game starts in %s:%d", code, warp.entry);
            }
        }
    }

    bool HasPartner()
    {
        auto players = Read<uint8_t*>(kPlayerManager);
        return players != nullptr && *reinterpret_cast<void**>(players + kPlayerPartner) != nullptr;
    }

    // Warps to pl0f:0 (Billy joins); OnStartRoom then goes on to target.
    bool JoinThenWarp(const Warp& target)
    {
        if (biorand::RequestRoomWarp(kPartnerJoinRoom, 0))
        {
            s_joinTarget = target;
            s_startStep = StartStep::Joining;
            return true;
        }
        biorand::Log("start: warp to pl0f failed");
        return false;
    }

    // A new game reaching tr07: warp to pl0f:0 (Billy joins), then to the start room; solo, straight
    // to the start room. Solo, Rebecca reaching the partner_join room without a partner: through pl0f
    // and back. Returns true if it asked for a warp.
    //
    // tr07 counts as a new game only when it was not loaded by a loader warp (a debug or bot warp into
    // tr07, #124). A join that never reached pl0f, or that the player left (title, Load Game) before
    // pl0f was playable, is dropped when another room loads, so the next new game or join starts over
    // (#165). A warp that fails is tried again after the delay.
    bool OnStartRoom(int room)
    {
        if (!s_startSet)
            return false;
        LONG load = s_loadCount;
        bool byLoaderWarp = load == s_warpLoad;
        // Until the warp's room load starts (load == s_warpLoad - 1) the room we left may still be playable.
        if (s_startStep == StartStep::Joining && load >= s_warpLoad && !(byLoaderWarp && room == kPartnerJoinRoom))
        {
            char code[16];
            RoomCode(room, code);
            biorand::Log("start: the partner join was left (%s loaded instead of pl0f); starting over", code);
            s_startStep = StartStep::Idle;
        }
        bool newGame = room == kNewGameRoom && !byLoaderWarp && s_startStep == StartStep::Idle;
        bool joined = s_startStep == StartStep::Joining && room == kPartnerJoinRoom;
        bool joinRoom = s_partnerJoinSet && !s_startPartner && s_startStep == StartStep::Idle &&
                        biorand::BaseRoom(room) == s_partnerJoin.room && !HasPartner();
        if (!newGame && !joined && !joinRoom)
        {
            s_startPlayableSince = 0;
            return false;
        }
        ULONGLONG now = GetTickCount64();
        if (s_startPlayableSince == 0)
            s_startPlayableSince = now;
        if (now - s_startPlayableSince < kStartDelayMs)
            return false;
        s_startPlayableSince = 0;

        char code[16];
        if (newGame && s_startPartner)
        {
            biorand::Log("start: new game, warping to pl0f:0 to bring Billy into the party");
            return JoinThenWarp(s_start);
        }
        if (joinRoom)
        {
            RoomCode(room, code);
            biorand::Log("start: solo, %s reached without a partner, warping to pl0f:0 to bring Billy into the party", code);
            return JoinThenWarp(s_partnerJoin);
        }

        const Warp& target = newGame ? s_start : s_joinTarget;
        RoomCode(target.room, code);
        biorand::Log(newGame ? "start: new game, solo, warping to %s:%d" : "start: warping to %s:%d", code, target.entry);
        if (!biorand::RequestRoomWarp(target.room, target.entry))
        {
            biorand::Log("start: warp to %s:%d failed; trying again", code, target.entry);
            return false;
        }
        s_startStep = StartStep::Idle;
        return true;
    }

    // key=value lines; '#' and ';' start comments; [sections] are ignored.
    void LoadDebugConfig()
    {
        wchar_t path[MAX_PATH * 2];
        DWORD n = GetEnvironmentVariableW(L"BIORAND_DEBUG_INI", path, MAX_PATH * 2);
        if (n == 0 || n >= MAX_PATH * 2)
        {
            if (!biorand::FormatPath(path, L"%s\\biorand-debug.ini", biorand::GameDir()))
                return;
        }
        HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (f == INVALID_HANDLE_VALUE)
            return;
        std::vector<char> text(64 * 1024);
        DWORD read = 0;
        ReadFile(f, text.data(), static_cast<DWORD>(text.size() - 1), &read, nullptr);
        CloseHandle(f);
        text[read] = '\0';

        s_debug.enabled = true;
        biorand::LogW(L"debug: options from %s", path);
        char* next = nullptr;
        for (char* line = strtok_s(text.data(), "\r\n", &next); line != nullptr; line = strtok_s(nullptr, "\r\n", &next))
        {
            Trim(line);
            if (line[0] == '\0' || line[0] == '#' || line[0] == ';' || line[0] == '[')
                continue;
            char* eq = std::strchr(line, '=');
            if (eq == nullptr)
            {
                biorand::Log("debug: ignored line '%s'", line);
                continue;
            }
            *eq = '\0';
            char* key = line;
            char* value = eq + 1;
            Trim(key);
            Trim(value);
            ApplyOption(key, value);
        }

        char code[16];
        if (s_debug.warpSet)
        {
            RoomCode(s_debug.warp.room, code);
            biorand::Log("debug: warp=%s:%d (room %d) after %d ms in the first room", code, s_debug.warp.entry,
                         s_debug.warp.room, s_debug.warpDelayMs);
        }
        for (const auto& w : s_debug.warpList)
        {
            RoomCode(w.room, code);
            biorand::Log("debug: warp_list %s:%d (key 0x%02X)", code, w.entry, s_debug.warpKey);
        }
        for (const auto& g : s_debug.give)
            biorand::Log("debug: give item %d x%d", g.first, g.second);
        if (s_debug.boxItemsSet)
            biorand::Log("debug: box_items: %zu items", s_debug.boxItems.size());
        if (s_debug.spawnLog)
            biorand::Log("debug: spawn log %d ms after each room is playable", s_debug.spawnLogDelayMs);
    }

    bool RequestWarp(const Warp& warp)
    {
        return biorand::RequestRoomWarp(warp.room, warp.entry);
    }

    void GiveItems()
    {
        auto items = Read<uint8_t*>(kItemManager);
        if (items == nullptr)
        {
            biorand::Log("debug: give skipped (no sItem)");
            return;
        }
        auto slots = reinterpret_cast<int32_t*>(items + kRebeccaBagSlots);
        for (const auto& g : s_debug.give)
        {
            if (IsTwoSlotItem(g.first))
            {
                int slot = reinterpret_cast<BagAddFn>(kBagAddItem)(items + kRebeccaBag, g.first, g.second);
                if (slot < 0)
                    biorand::Log("debug: give item %d skipped (no two free slots in a row)", g.first);
                else
                    biorand::Log("debug: gave item %d x%d (Rebecca's bag slots %d-%d)", g.first, g.second, slot, slot + 1);
                continue;
            }
            int i = 0;
            while (i < kBagSlots && slots[i * 2] != 0)
                i++;
            if (i == kBagSlots)
            {
                biorand::Log("debug: give item %d skipped (bag full)", g.first);
                continue;
            }
            slots[i * 2] = g.first;
            slots[i * 2 + 1] = g.second;
            biorand::Log("debug: gave item %d x%d (Rebecca's bag slot %d)", g.first, g.second, i);
        }
    }

    bool GameHasFocus()
    {
        DWORD pid = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &pid);
        return pid == GetCurrentProcessId();
    }

    // Runs on the game thread after each cRoomPhaseMain::update.
    void OnRoomPhaseMain(void* phase)
    {
        auto roomControl = Read<uint8_t*>(kRoomControl);
        if (roomControl == nullptr)
            return;
        int state = *reinterpret_cast<int*>(static_cast<uint8_t*>(phase) + kRoomPhaseMainState);
        // A phase change (door, event) was asked for during this update: leave it alone.
        bool pending = *reinterpret_cast<int*>(roomControl + kRoomControlPendingPhase) != -1;
        bool playable = state == kRoomPhaseMainPlaying && !pending;
        if (!playable)
        {
            s_playingSince = 0;
            s_lastPlayTick = 0;
            if (biorand::BotEnabled())
                biorand::BotOnRoomPhaseMain(phase, false);
            return;
        }

        int room = *reinterpret_cast<int*>(roomControl + kRoomControlRoom);
        LONG load = s_loadCount;
        if (load != s_loggedLoad)
        {
            s_loggedLoad = load;
            s_roomPlayMs = 0;
            char code[16];
            RoomCode(room, code);
            biorand::Log("room=%s", code);
        }

        biorand::coop::OnRoomPlayable();

        // The seed's start room (door randomizer), on a new game.
        if (OnStartRoom(room))
        {
            if (biorand::BotEnabled())
                biorand::BotOnRoomPhaseMain(phase, false);
            return;
        }

        // The F5 debug menu is always installed; its queued actions run here whether or not
        // biorand-debug.ini exists.
        if (s_debug.menu && biorand::DebugMenuOnPlayable())
        {
            if (biorand::BotEnabled())
                biorand::BotOnRoomPhaseMain(phase, false);
            return;
        }

        if (biorand::BotEnabled())
            biorand::BotOnRoomPhaseMain(phase, true);

        if (!s_debug.enabled)
            return;
        ULONGLONG now = GetTickCount64();
        if (s_playingSince == 0)
            s_playingSince = now;

        // Spawn log: once per room load, after the room has been playable for a while, so that
        // enemies a room script turns on at entry are there too.
        if (s_lastPlayTick != 0)
            s_roomPlayMs += now - s_lastPlayTick;
        s_lastPlayTick = now;
        if (s_debug.spawnLog && s_spawnLoggedLoad != load &&
            s_roomPlayMs >= static_cast<ULONGLONG>(s_debug.spawnLogDelayMs))
        {
            s_spawnLoggedLoad = load;
            biorand::LogRoomSpawns(room);
        }

        if (!s_firstRoomDone && now - s_playingSince >= static_cast<ULONGLONG>(s_debug.warpDelayMs))
        {
            s_firstRoomDone = true;
            if (!s_debug.give.empty())
                GiveItems();
            if (s_debug.boxItemsSet)
                biorand::ItemBoxDebugFill(s_debug.boxItems);
            if (s_debug.warpSet && RequestWarp(s_debug.warp))
                return;
        }

        if (!s_debug.warpList.empty() && s_debug.warpKey > 0)
        {
            bool down = (GetAsyncKeyState(s_debug.warpKey) & 0x8000) != 0 && GameHasFocus();
            if (down && !s_keyWasDown)
            {
                const Warp& w = s_debug.warpList[s_warpListNext];
                s_warpListNext = (s_warpListNext + 1) % s_debug.warpList.size();
                RequestWarp(w);
            }
            s_keyWasDown = down;
        }
    }

    uintptr_t __fastcall Hook_RoomPhaseMainUpdate(void* self, void* /*edx*/, int arg)
    {
        uintptr_t result = s_realRoomPhaseMainUpdate(self, arg);
        OnRoomPhaseMain(self);
        return result;
    }

    // Calls one of the bgchange.bct2 lookups: 0x61FE90 (base room -> active variant, reads sFlag) or
    // 0x61FF70 (variant -> base room). Leaves room as is while the table isn't loaded.
    // The raw reads and the call run under biorand::Guarded. Keep C++ objects with destructors out of
    // the guarded lambda: a fault jumps past them without running their destructors.
    bool TryBgChangeLookup(uintptr_t function, bool needsFlags, int room, int& result, unsigned& exceptionCode)
    {
        result = room;
        exceptionCode = 0;
        DWORD code = 0;
        auto ok = biorand::GuardedResult([&]
        {
            auto bgMgr = *reinterpret_cast<const uint8_t* const*>(kBgChangeManager);
            void* flagMgr = *reinterpret_cast<void* const*>(kFlagManager);
            if (bgMgr == nullptr || (needsFlags && flagMgr == nullptr))
                return true;
            auto head = *reinterpret_cast<const uint8_t* const*>(bgMgr + kBgChangeTreeHead);
            if (head == nullptr || *reinterpret_cast<const void* const*>(head + kBgChangeTreeRoot) == nullptr)
                return true;
            result = reinterpret_cast<BgChangeRoomFn>(function)(room);
            return true;
        }, &code);
        if (!ok)
        {
            exceptionCode = static_cast<unsigned>(code);
            result = room;
            return false;
        }
        return *ok;
    }

    int BgChangeLookup(uintptr_t function, bool needsFlags, int room)
    {
        if (room < 0 || room >= kWarpRoomCount)
            return room;
        int result = room;
        unsigned exceptionCode = 0;
        if (!TryBgChangeLookup(function, needsFlags, room, result, exceptionCode))
        {
            if (!s_bgChangeFaultLogged)
            {
                s_bgChangeFaultLogged = true;
                biorand::Log("error: bgchange lookup faulted (0x%08X); using the room as given", exceptionCode);
            }
            return room;
        }
        return result >= 0 && result < kWarpRoomCount ? result : room;
    }

    using SceneForRoomFn = uintptr_t(__thiscall*)(void* self, int room, unsigned flags);
    using RoomTransitionFn = uintptr_t(__thiscall*)(void* self, int room, int entry, unsigned flags);

    uintptr_t __fastcall Hook_RoomTransition(void* self, void* /*edx*/, int room, int entry, unsigned flags)
    {
        if (biorand::BotEnabled())
            biorand::BotOnRoomTransition(room, entry);
        bool coop = biorand::coop::Enabled();
        if (coop)
            biorand::coop::OnRoomTransition(room, entry, flags);
        uintptr_t result = reinterpret_cast<RoomTransitionFn>(kRoomTransition)(self, room, entry, flags);
        if (coop)
            biorand::coop::OnRoomTransitionDone();
        return result;
    }

    // Debug only. Runs inside the room transition right after the target scene is loaded, before
    // the players are placed. An entry the scene doesn't have ends the game in a bounds check
    // ("array index out of range"), so use entry 0 instead.
    // The raw reads run under biorand::Guarded (no C++ objects with destructors in the lambda: a fault
    // skips them), because a bad read must not end the transition.
    void CheckSceneEntry(uintptr_t scene, int* entry)
    {
        bool ok = biorand::Guarded([&]
        {
            int count = *reinterpret_cast<int*>(scene + kSceneEntryCount);
            if (count > 0 && count <= kMaxEntries && (*entry < 0 || *entry >= count))
            {
                char code[16];
                RoomCode(*reinterpret_cast<int*>(scene + kSceneRoom), code);
                biorand::Log("debug: entry %d out of range for %s (%d entries in the loaded scene); using entry 0",
                             *entry, code, count);
                *entry = 0;
            }
        });
        if (!ok)
        {
            biorand::Log("error: entry check in the room transition faulted; entry left as is");
        }
    }

    uintptr_t __fastcall Hook_SceneForRoom(void* self, void* /*edx*/, int room, unsigned flags)
    {
        uintptr_t scene = reinterpret_cast<SceneForRoomFn>(kSceneForRoom)(self, room, flags);
#ifdef _MSC_VER
        auto ret = static_cast<uintptr_t*>(_AddressOfReturnAddress());
#else
        // The slot below the first stack argument. Not __builtin_frame_address(0) + 1: GCC realigns
        // this frame to 16 bytes (the game calls with 4-byte alignment) and ebp+4 is then a copy of
        // the return address, away from the arguments.
        auto ret = reinterpret_cast<uintptr_t*>(&room) - 1;
        // That needs room to stay in its incoming stack slot, which no ABI promises. If a compiler
        // change moves it, say so in biorand.log rather than silently switching the check off.
        if (*ret != reinterpret_cast<uintptr_t>(__builtin_return_address(0)))
        {
            static bool s_logged = false;
            if (!s_logged)
            {
                s_logged = true;
                biorand::Log("error: entry check: the return address is not below the stack arguments; check off");
            }
            return scene;
        }
#endif
        if (scene == 0 || *ret != kSceneForRoomReturn)
            return scene;
        // Our return address, then the two stack arguments; above them is the caller's frame.
        CheckSceneEntry(scene, reinterpret_cast<int*>(reinterpret_cast<uint8_t*>(ret) + 4 + 8 + kTransitionEntryArg));
        return scene;
    }

    uintptr_t __fastcall Hook_LoadRoom(void* self, void* /*edx*/, int room)
    {
        uintptr_t result = reinterpret_cast<LoadRoomFn>(kLoadRoom)(self, room);
        InterlockedIncrement(&s_loadCount);
        char code[16], loaded[16];
        RoomCode(room, code);
        RoomCode(*reinterpret_cast<int*>(static_cast<uint8_t*>(self) + kRoomControlRoom), loaded);
        if (std::strcmp(code, loaded) == 0)
            biorand::Log("room load: %s", code);
        else
            biorand::Log("room load: %s (variant %s)", code, loaded);
        return result;
    }

    // Points a `call rel32` at hook, if it currently calls expected.
    bool PatchCall(uintptr_t site, uintptr_t expected, void* hook)
    {
        auto p = reinterpret_cast<const uint8_t*>(site);
        int32_t rel;
        std::memcpy(&rel, p + 1, sizeof(rel));
        if (p[0] != 0xE8 || site + 5 + rel != expected)
        {
            biorand::Log("error: unexpected code at 0x%08X; hook not installed", static_cast<unsigned>(site));
            return false;
        }
        uint8_t code[5] = {0xE8};
        int32_t newRel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(hook) - (site + 5));
        std::memcpy(code + 1, &newRel, sizeof(newRel));
        return biorand::WriteMemory(reinterpret_cast<void*>(site), code, sizeof(code));
    }
}

namespace biorand
{
    bool DebugEnabled()
    {
        return s_debug.enabled;
    }

    bool BotEnabled()
    {
        return s_debug.enabled && s_debug.bot.botEnabled;
    }

    bool BotSpeedEnabled()
    {
        return s_debug.enabled && s_debug.bot.botEnabled && s_debug.bot.speedEnabled;
    }

    float BotInitialSpeed()
    {
        return s_debug.bot.initialSpeed;
    }

    const char* BotPipeName()
    {
        return s_debug.bot.pipeName;
    }

    void FormatRoomCode(int room, char (&out)[16])
    {
        RoomCode(room, out);
    }

    int StageCount()
    {
        return kStageCount;
    }

    const char* StageCode(int stage)
    {
        return stage >= 0 && stage < kStageCount ? reinterpret_cast<const char* const*>(kStageCodes)[stage] : "";
    }

    void StageRooms(int stage, int& first, int& end)
    {
        auto bases = reinterpret_cast<const uint32_t*>(kStageBaseRoomIndex);
        first = static_cast<int>(bases[stage]);
        end = stage + 1 < kStageCount ? static_cast<int>(bases[stage + 1]) : kRoomCount;
    }

    int CurrentRoom()
    {
        auto roomControl = Read<uint8_t*>(kRoomControl);
        return roomControl != nullptr ? *reinterpret_cast<int*>(roomControl + kRoomControlRoom) : -1;
    }

    int ResolveRoomVariant(int room)
    {
        return BgChangeLookup(kResolveBgChangeRoom, true, room);
    }

    int BaseRoom(int room)
    {
        return BgChangeLookup(kCanonicalRoom, false, room);
    }

    int SceneEntryCount(int room)
    {
        char code[16];
        RoomCode(room, code);
        if (code[0] == '#')
            return -1;
        // The mods first, as the game's own (redirected) file lookup does.
        wchar_t rel[MAX_PATH * 2], path[MAX_PATH * 2];
        if (!FormatPath(rel, L"scene\\%hs.bscn", code) || !ResolveGameFile(rel, path))
            return -1;
        HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (f == INVALID_HANDLE_VALUE)
            return -1;
        LARGE_INTEGER size{};
        std::vector<uint8_t> data;
        if (GetFileSizeEx(f, &size) && size.QuadPart > 0 && size.QuadPart <= 4 * 1024 * 1024)
        {
            data.resize(static_cast<size_t>(size.QuadPart));
            DWORD read = 0;
            if (!ReadFile(f, data.data(), static_cast<DWORD>(data.size()), &read, nullptr) || read != data.size())
                data.clear();
        }
        CloseHandle(f);
        return scene::EntryCount(data.data(), data.size());
    }

    const char* WarpRoomProblem(int room)
    {
        if (room < 0 || room >= kWarpRoomCount)
            return "not a gameplay room: only room ids below 175 can be loaded";
        char code[16];
        RoomCode(room, code);
        // The mods first, as the game's own (redirected) file lookup does.
        wchar_t rel[MAX_PATH * 2], path[MAX_PATH * 2];
        if (FormatPath(rel, L"arc\\scene\\%hs.arc", code) && ResolveGameFile(rel, path))
        {
            DWORD attr = GetFileAttributesW(path);
            if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY))
                return nullptr;
        }
        return "no scene archive (arc\\scene\\<room>.arc)";
    }

    bool CanRequestWarp()
    {
        auto roomControl = Read<uint8_t*>(kRoomControl);
        return roomControl != nullptr && Read<void*>(kDoorLoad) != nullptr &&
               *reinterpret_cast<int*>(roomControl + kRoomControlPendingPhase) == -1;
    }

    // Asks for a room change the way a room script's door opcode (0x579010) does. Door targets are
    // always base rooms, so a bgchange variant id is mapped back to its base room first (#83). Then
    // the active variant is resolved, and WarpRoomProblem and SceneEntryCount are checked against
    // it: an entry the resolved room doesn't have would end the game (including on the same-room path).
    bool RequestRoomWarp(int room, int entry)
    {
        void* roomControl = Read<void*>(kRoomControl);
        void* doorLoad = Read<void*>(kDoorLoad);
        char code[16];
        RoomCode(room, code);
        if (roomControl == nullptr || doorLoad == nullptr)
        {
            Log("debug: warp to %s:%d skipped (no sRoomControl/sDoorLoad)", code, entry);
            return false;
        }
        // sRoomControl::changeRoom asserts base room <= 0xAE (cutscene slots cannot be warped to).
        if (room < 0 || room >= kWarpRoomCount)
        {
            Log("debug: warp to %s:%d skipped (%s)", code, entry, WarpRoomProblem(room));
            return false;
        }
        // The room transition (0x61E2C0) takes its same-room path only if the target equals the
        // loaded scene's base room (scene+0x08), which a variant id never does. Warping to the
        // variant that is already loaded then tears the scene down (0x61DDE0) and gets the same
        // scene back from 0x61E0F0 without a reload (its +0x0C already matches), and the game ends
        // in 0x401F50 (the cut index check in 0x618C10). Doors always target base rooms; with the
        // base room the game resolves the variant itself.
        int baseRoom = BaseRoom(room);
        if (baseRoom != room)
        {
            char baseCode[16];
            RoomCode(baseRoom, baseCode);
            Log("debug: %s is a bgchange variant of %s; warping to %s:%d", code, baseCode, baseCode, entry);
            room = baseRoom;
            std::memcpy(code, baseCode, sizeof(code));
        }
        int resolvedRoom = ResolveRoomVariant(room);
        bool hasVariant = resolvedRoom != room;
        char resolvedCode[16];
        RoomCode(resolvedRoom, resolvedCode);
        // Loading a room or variant without its scene archive fails in sSceneInfo (0x61B8E0).
        if (const char* problem = WarpRoomProblem(resolvedRoom))
        {
            if (hasVariant)
                Log("debug: warp to %s:%d (variant %s) skipped (%s)", code, entry, resolvedCode, problem);
            else
                Log("debug: warp to %s:%d skipped (%s)", code, entry, problem);
            return false;
        }
        // Already in this room, but a flag change since it loaded selects another variant: the
        // transition takes its same-room path (0x61E39C) and keeps the loaded scene while the other
        // variant's room arcs load. The screen stays black (#83), and an entry only the new variant
        // has would be out of range for the kept scene.
        int current = CurrentRoom();
        if (current >= 0 && current < kWarpRoomCount && current != resolvedRoom && BaseRoom(current) == room)
        {
            char currentCode[16];
            RoomCode(current, currentCode);
            if (hasVariant)
                Log("debug: warp to %s:%d (variant %s) skipped (%s is loaded as %s; warp to another room first)",
                    code, entry, resolvedCode, code, currentCode);
            else
                Log("debug: warp to %s:%d skipped (%s is loaded as %s; warp to another room first)", code, entry,
                    code, currentCode);
            return false;
        }
        int count = SceneEntryCount(resolvedRoom);
        if (count < 0)
        {
            if (hasVariant)
                Log("debug: entry count of %s (variant %s) unknown (scene\\%s.bscn not readable)", code, resolvedCode,
                    resolvedCode);
            else
                Log("debug: entry count of %s unknown (scene\\%s.bscn not readable)", code, code);
        }
        else if (entry < 0 || entry >= count)
        {
            if (hasVariant)
                Log("debug: entry %d out of range for %s (variant %s, %d entries in scene\\%s.bscn); using entry 0",
                    entry, code, resolvedCode, count, resolvedCode);
            else
                Log("debug: entry %d out of range for %s (%d entries in scene\\%s.bscn); using entry 0", entry, code,
                    count, code);
            entry = 0;
        }
        if (hasVariant)
            Log("debug: warp to %s:%d (variant %s)", code, entry, resolvedCode);
        else
            Log("debug: warp to %s:%d", code, entry);
        // Door model 0, direction 0: fade only, no door animation (like vents and the train crash).
        // Pass the canonical room so sRoomControl::changeRoom resolves bgchange as normal.
        reinterpret_cast<DoorLoadRequestFn>(kDoorLoadRequest)(doorLoad, room, entry, 0, 0);
        // The next room load is this warp's: the seed start tells a warp into tr07 from a new game.
        s_warpLoad = s_loadCount + 1;
        return true;
    }

    void InstallRoomHooks()
    {
        LoadDebugConfig();
        LoadStartConfig();

        auto slot = reinterpret_cast<void**>(kRoomPhaseMainUpdateSlot);
        if (reinterpret_cast<uintptr_t>(*slot) != kRoomPhaseMainUpdate)
        {
            Log("error: unexpected cRoomPhaseMain vtable; room hooks not installed");
            return;
        }
        for (auto site : kLoadRoomCallSites)
            PatchCall(site, kLoadRoom, reinterpret_cast<void*>(&Hook_LoadRoom));
        s_realRoomPhaseMainUpdate = reinterpret_cast<RoomPhaseUpdateFn>(*slot);
        void* hook = reinterpret_cast<void*>(&Hook_RoomPhaseMainUpdate);
        bool ok = WriteMemory(slot, &hook, sizeof(hook));
        Log("hook cRoomPhaseMain::update: %s", ok ? "ok" : "failed");

        // The F5 debug menu and the entry check its room jump relies on are always installed.
        // biorand-debug.ini can still change the key (menu_key=) or turn the menu off (menu=0).
        if (PatchCall(kSceneForRoomCallSite, kSceneForRoom, reinterpret_cast<void*>(&Hook_SceneForRoom)))
            Log("debug: entry check in the room transition: ok");
        // Co-op runs its per-frame network step from the menu's sGameTool::move hook, so the menu
        // stays installed in a co-op session even with menu=0.
        if (s_debug.menu || biorand::coop::Enabled() || biorand::coop::InvitesWanted())
        {
            if (!s_debug.menu)
                Log("debug: menu=0 ignored: co-op needs the menu's late-frame hook");
            InstallDebugMenu(s_debug.menuKey);
        }
        else
            Log("debug: menu off (menu=0)");

        if (BotEnabled() || biorand::coop::Enabled())
            EnsureCoopRoomHooks();
        if (BotEnabled())
            InstallBotChannel();
        else if (biorand::coop::Enabled() && biorand::coop::GetConfig().session)
            InstallKeyboardFocusHook(); // a passed skip vote's Esc reaches a background window
    }

    void EnsureCoopRoomHooks()
    {
        static bool s_transitionHooked;
        if (!s_transitionHooked && PatchCall(kRoomTransitionCallSite, kRoomTransition, reinterpret_cast<void*>(&Hook_RoomTransition)))
        {
            s_transitionHooked = true;
            Log("hook room transition (0x%08X, bot entry capture, co-op): ok", static_cast<unsigned>(kRoomTransitionCallSite));
        }
        if (biorand::coop::Enabled() && biorand::coop::GetConfig().session)
            InstallKeyboardFocusHook(); // a passed skip vote's Esc reaches a background window
    }
}
