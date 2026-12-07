// Room tracking and debug options for automated in-game tests.
//
// Always on: every room the game loads is logged ("room load: tr05 (5)"), and "room=tr05" is
// logged once the room is playable, so the harness can wait for it.
//
// Debug options (warp, give, spawn log) are off unless <game>\biorand\debug.ini exists, or the
// BIORAND_DEBUG_INI environment variable names an ini file. Seed zips never contain it.
//
// Game hooks (Jan 28 2025 build, see the Loader and Executable wiki pages):
//  * cRoomPhaseMain::update, vtable slot at .rdata 0xCE6BAC (0x608AD0). Runs on the game thread
//    every frame while a room is being played; sub-state +0x08 == 2 is normal play. Debug actions
//    run here, after the original update, the same way a room script's door opcode would.
//  * sRoomControl::loadRoom (0x611480), called from 0x60F7EE and 0x610047. Loads a room's arcs.

#include "hook.h"
#include "loader.h"
#include "log.h"
#include "warp_validation.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <vector>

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
    constexpr uintptr_t kBgChangeManager = 0xDCFFFC;     // bgchange.bct2 table manager (RB-tree head at +0x28)
    constexpr uintptr_t kResolveBgChangeRoom = 0x61FE90; // int __cdecl(int room)

    // sRoomControl fields.
    constexpr size_t kRoomControlPendingPhase = 0xB8 + 0x18; // requested phase, -1 when none
    constexpr size_t kRoomControlRoom = 0x114;               // room being played (after bgchange)
    // cRoomPhaseMain fields.
    constexpr size_t kRoomPhaseMainState = 0x08;
    constexpr int kRoomPhaseMainPlaying = 2;
    // sItem: Rebecca's bag at +0x20: { i32; { i32 id; i32 count; } items[6]; personal item; equipped index }
    // (see the Item IDs wiki page).
    constexpr size_t kRebeccaBagSlots = 0x20 + 4;
    constexpr int kBagSlots = 6;

    using RoomPhaseUpdateFn = uintptr_t(__thiscall*)(void* self, int arg);
    using LoadRoomFn = uintptr_t(__thiscall*)(void* self, int room);
    using DoorLoadRequestFn = void(__thiscall*)(void* self, int room, int entry, int doorModel, int doorDir);
    using ResolveBgChangeRoomFn = int(__cdecl*)(int room);

    RoomPhaseUpdateFn s_realRoomPhaseMainUpdate;

    struct DebugConfig
    {
        bool enabled;
        bool warpSet;
        biorand::WarpTarget warp;
        std::vector<biorand::WarpTarget> warpList;
        int warpDelayMs = 1500;
        int warpKey = VK_F9;
        std::vector<std::pair<int, int>> give; // item id, count
        bool spawnLog = true;
        int spawnLogDelayMs = 1000;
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

    template <typename T>
    T Read(uintptr_t address)
    {
        return *reinterpret_cast<const T*>(address);
    }

    int ResolveBgChange(int room)
    {
        const auto bgMgr = Read<const uint8_t*>(kBgChangeManager);
        void* flagMgr = Read<void*>(kFlagManager);
        if (bgMgr == nullptr || flagMgr == nullptr)
            return room;
        const auto head = *reinterpret_cast<const uint8_t* const*>(bgMgr + 0x28);
        if (head == nullptr || *reinterpret_cast<const void* const*>(head + 4) == nullptr)
            return room;
        return reinterpret_cast<ResolveBgChangeRoomFn>(kResolveBgChangeRoom)(room);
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
        biorand::WarpTarget warp;
        if (_stricmp(key, "warp") == 0)
        {
            if (!biorand::ParseWarpSpec(value, warp))
            {
                biorand::Log("debug: error: bad warp '%s' (expected <room>[:<entry>], e.g. tr05:0)", value);
                return;
            }
            const auto check = biorand::ValidateWarpStatic(warp.room, warp.entry);
            if (!check.Ok())
            {
                char reason[160];
                biorand::FormatWarpValidationError(check, reason);
                biorand::Log("debug: error: bad warp '%s' (%s)", value, reason);
                return;
            }
            s_debug.warpSet = true;
            s_debug.warp = warp;
        }
        else if (_stricmp(key, "warp_list") == 0)
        {
            char* next = nullptr;
            for (char* tok = strtok_s(value, ",", &next); tok != nullptr; tok = strtok_s(nullptr, ",", &next))
            {
                Trim(tok);
                if (!biorand::ParseWarpSpec(tok, warp))
                {
                    biorand::Log("debug: error: bad warp_list entry '%s' (expected <room>[:<entry>])", tok);
                    continue;
                }
                const auto check = biorand::ValidateWarpStatic(warp.room, warp.entry);
                if (!check.Ok())
                {
                    char reason[160];
                    biorand::FormatWarpValidationError(check, reason);
                    biorand::Log("debug: error: bad warp_list entry '%s' (%s)", tok, reason);
                    continue;
                }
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
            // Two-slot items need a filler in the next slot; not supported.
            constexpr long kTwoSlot[] = {5, 6, 7, 8, 9, 11, 12, 23, 104};
            bool twoSlot = false;
            for (long t : kTwoSlot)
                twoSlot |= id == t;
            if (*end == '\0' && id > 1 && id < 180 && count > 0 && !twoSlot)
                s_debug.give.emplace_back(static_cast<int>(id), static_cast<int>(count));
            else
                biorand::Log("debug: bad give '%s' (expected <item id>[:<count>], one-slot items only)", value);
        }
        else
        {
            biorand::Log("debug: unknown option '%s'", key);
        }
    }

    // key=value lines; '#' and ';' start comments; [sections] are ignored.
    void LoadDebugConfig()
    {
        wchar_t path[MAX_PATH * 2];
        DWORD n = GetEnvironmentVariableW(L"BIORAND_DEBUG_INI", path, MAX_PATH * 2);
        if (n == 0 || n >= MAX_PATH * 2)
        {
            if (!biorand::FormatPath(path, L"%s\\biorand\\debug.ini", biorand::GameDir()))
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
            biorand::FormatWarpRoomCode(s_debug.warp.room, code);
            biorand::Log("debug: warp=%s:%d (room %d) after %d ms in the first room", code, s_debug.warp.entry,
                         s_debug.warp.room, s_debug.warpDelayMs);
        }
        for (const auto& w : s_debug.warpList)
        {
            biorand::FormatWarpRoomCode(w.room, code);
            biorand::Log("debug: warp_list %s:%d (key 0x%02X)", code, w.entry, s_debug.warpKey);
        }
        for (const auto& g : s_debug.give)
            biorand::Log("debug: give item %d x%d", g.first, g.second);
        if (s_debug.spawnLog)
            biorand::Log("debug: spawn log %d ms after each room is playable", s_debug.spawnLogDelayMs);
    }

    // Asks for a room change the way a room script's door opcode (0x579010) does.
    bool RequestWarp(const biorand::WarpTarget& warp)
    {
        char code[16];
        biorand::FormatWarpRoomCode(warp.room, code);
        const int resolvedRoom = ResolveBgChange(warp.room);
        const auto check = biorand::ValidateWarpRuntime(warp.room, resolvedRoom, warp.entry);
        if (!check.Ok())
        {
            char reason[160];
            biorand::FormatWarpValidationError(check, reason);
            biorand::Log("debug: error: warp %s:%d skipped (%s)", code, warp.entry, reason);
            return false;
        }

        void* roomControl = Read<void*>(kRoomControl);
        void* doorLoad = Read<void*>(kDoorLoad);
        if (roomControl == nullptr || doorLoad == nullptr)
        {
            biorand::Log("debug: error: warp %s:%d skipped (no sRoomControl/sDoorLoad)", code, warp.entry);
            return false;
        }
        if (resolvedRoom != warp.room)
        {
            char variantCode[16];
            biorand::FormatWarpRoomCode(resolvedRoom, variantCode);
            biorand::Log("debug: warp to %s:%d (variant %s)", code, warp.entry, variantCode);
        }
        else
        {
            biorand::Log("debug: warp to %s:%d", code, warp.entry);
        }
        // Door model 0, direction 0: fade only, no door animation (like vents and the train crash).
        reinterpret_cast<DoorLoadRequestFn>(kDoorLoadRequest)(doorLoad, warp.room, warp.entry, 0, 0);
        return true;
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
        if (state != kRoomPhaseMainPlaying || pending)
        {
            s_playingSince = 0;
            s_lastPlayTick = 0;
            return;
        }

        int room = *reinterpret_cast<int*>(roomControl + kRoomControlRoom);
        LONG load = s_loadCount;
        if (load != s_loggedLoad)
        {
            s_loggedLoad = load;
            s_roomPlayMs = 0;
            char code[16];
            biorand::FormatWarpRoomCode(room, code);
            biorand::Log("room=%s", code);
        }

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
            if (s_debug.warpSet && RequestWarp(s_debug.warp))
                return;
        }

        if (!s_debug.warpList.empty() && s_debug.warpKey > 0)
        {
            const bool down = (GetAsyncKeyState(s_debug.warpKey) & 0x8000) != 0 && GameHasFocus();
            if (down && !s_keyWasDown)
            {
                if (Read<void*>(kDoorLoad) == nullptr)
                {
                    biorand::Log("debug: error: warp_list skipped (no sDoorLoad)");
                }
                else
                {
                    for (size_t attempts = 0; attempts < s_debug.warpList.size(); ++attempts)
                    {
                        const biorand::WarpTarget& w = s_debug.warpList[s_warpListNext];
                        s_warpListNext = (s_warpListNext + 1) % s_debug.warpList.size();
                        if (RequestWarp(w))
                            break;
                    }
                }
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

    uintptr_t __fastcall Hook_LoadRoom(void* self, void* /*edx*/, int room)
    {
        uintptr_t result = reinterpret_cast<LoadRoomFn>(kLoadRoom)(self, room);
        InterlockedIncrement(&s_loadCount);
        char code[16], loaded[16];
        biorand::FormatWarpRoomCode(room, code);
        biorand::FormatWarpRoomCode(*reinterpret_cast<int*>(static_cast<uint8_t*>(self) + kRoomControlRoom), loaded);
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
            biorand::Log("error: unexpected code at 0x%08X; room hook not installed", static_cast<unsigned>(site));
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
    void FormatRoomCode(int index, char (&out)[16])
    {
        FormatWarpRoomCode(index, out);
    }

    void InstallRoomHooks()
    {
        LoadDebugConfig();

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
    }
}
