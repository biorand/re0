// In-game debug menu (F5, or Select/Back on an XInput pad), always installed: room jump, save anywhere,
// invincibility and an inventory editor. Nothing in the game changes until the menu is opened and used, except that
// the game doesn't see the pad's Select while the menu is installed (it is the menu's button).
//
// Game hooks and functions (Jan 28 2025 build, see the Debug Menu and Loader wiki pages):
//  * sGameTool (vtable 0xCB4CB4) is created by sGameMain and called every frame, but all its
//    virtuals are empty stubs. Slot +0x24 (move, __thiscall, no arguments) is called from
//    sGameMain::frame (0x67CD37) on the game thread. The menu's input and layout run there.
//  * Changes to the game state run from the cRoomPhaseMain::update hook (room.cpp) while the room
//    is playable and no phase change is pending, the same point at which room scripts run.
//  * Drawing: debugdraw.cpp. Input to the game is held back while the menu is open by wrapping
//    the DirectInput device's GetDeviceState/GetDeviceData and XInputGetState.

#include "coop/coop.h"
#include "debugdraw.h"
#include "debugnames.h"
#include "game/area/aGame.h"
#include "game/area/aInGameStart.h"
#include "game/area/aTitle.h"
#include "game/chara/player/sPlayer.h"
#include "game/item/sItem.h"
#include "game/room/sRoomControl.h"
#include "game/save/sSaveManager.h"
#include "guard.h"
#include "hook.h"
#include "loader.h"
#include "log.h"
#include "mt/sArea.h"

#include <objbase.h>
#include <xinput.h>

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <vector>

namespace
{
    using enhanced::debugdraw::Line;
    using enhanced::debugdraw::Style;

    // Game addresses.
    constexpr uintptr_t kGameToolMoveSlot = 0xCB4CB4 + 0x24; // sGameTool vtable, move()
    constexpr uintptr_t kEmptyStub = 0x9E2AC0;              // shared `ret`
    constexpr uintptr_t kPlayerManager = 0xDCBF3C;          // sPlayer*
    constexpr size_t kPlayerControlled = 0x2C;
    constexpr size_t kPlayerPartner = 0x3C;
    constexpr uintptr_t kOnPlayerFlag = 0x512E90;   // uPlayerBase: __thiscall(unit, bits): unit+0x68C4 |= bits, ret 4
    constexpr uintptr_t kOffPlayerFlag = 0x512050;  // uPlayerBase: __thiscall(unit, bits): unit+0x68C4 &= ~bits, ret 4
    constexpr size_t kUnitFlags = 0x68C4;
    constexpr size_t kUnitPosition = 0x40;          // float[3], world units
    constexpr size_t kUnitHealth = 0x1030;          // i32 (150 at the start of a game; 0 = dead)
    constexpr uint32_t kInvincible = 0x4000;        // set by the PlayerMutekiSet opcode (0x117)
    // Enemy attacks change the player's HP with these two directly; neither checks kInvincible
    // (zombie bites still hurt with it set), so invincibility replaces both while the menu is on.
    // HP loss: __thiscall(unit, amount), ret 4: unit+0x1030 -= |amount| (also poison).
    constexpr uintptr_t kGiveDamage = 0x526880; // uCharaBase
    constexpr uint8_t kGiveDamageCode[] = {0x8B, 0x44, 0x24, 0x04, 0x99, 0x56, 0x8B, 0xF0, 0x8B, 0x81,
                                           0x30, 0x10, 0x00, 0x00, 0x33, 0xF2, 0x2B, 0xF2, 0x2B, 0xC6,
                                           0x89, 0x81, 0x30, 0x10, 0x00, 0x00, 0x5E, 0xC2, 0x04, 0x00};
    // HP set: __thiscall(unit, hp), ret 4: unit+0x1030 = hp (bites, grabs, heals; 200+ callers).
    constexpr uintptr_t kSetLife = 0x529310; // uCharaBase
    constexpr uint8_t kSetLifeCode[] = {0x8B, 0x44, 0x24, 0x04, 0x89, 0x81, 0x30, 0x10, 0x00, 0x00, 0xC2, 0x04, 0x00};
    constexpr uintptr_t kItemManager = 0xDCBF44;    // sItem*
    constexpr size_t kBagOffsets[] = {0x20, 0x60};  // Rebecca, Billy
    constexpr size_t kBagItems = 0x04;              // { i32 id; i32 count; } items[6]
    constexpr int kBagSlots = 6;
    constexpr uintptr_t kGetItem = 0x4DB4C0;        // cBaggage: int __thiscall(bag*, id, count), ret 8: slot or -1
    constexpr uintptr_t kTwoSlotItems = 0xCE20C8;   // u32[8]
    constexpr int kTwoSlotItemCount = 8;
    constexpr int kFillerItem = 180;                // second slot of a two-slot item
    constexpr int kMinItem = 2;
    constexpr int kMaxItem = 179;
    constexpr int kMaxAmount = 999;
    constexpr int kPhaseSave = 6;

    using VoidFn = void(__thiscall*)(void* self);
    using UnitFlagsFn = void(__thiscall*)(void* unit, uint32_t bits);
    using BagAddFn = int(__thiscall*)(void* bag, int id, int count);

    const char* const kCharacters[] = {"Rebecca", "Billy"};
    // Co-op desync test: a flag no setter or script is known to use (gap 0x2CF..0x2D1).
    constexpr int kDesyncTestFlag = 0x2D0;

    // --- State ----------------------------------------------------------------------------------

    enum class Page
    {
        Main,
        Room,
        Inventory,
        Item,
    };

    enum class Action
    {
        None,
        Warp,
        Save,
        OpenItemBox,
        ItemAdd,
        ItemSet,
        ItemRemove,
    };

    struct Pending
    {
        Action action = Action::None;
        int room = 0, entry = 0;
        int character = 0, slot = 0, item = 0, count = 0;
        ULONGLONG queuedAt = 0;
    };

    // How long a save waits for the room to be playable (the menu closing, a message) before it is dropped: a save
    // the player asked for in one place must not open seconds later somewhere else.
    constexpr ULONGLONG kSaveWaitMs = 3000;

    struct Key
    {
        int vk;
        bool repeat;
        bool down;
        ULONGLONG next;
    };

    int s_menuKey = VK_F5;
    bool s_installed;
    VoidFn s_realMove;

    bool s_open;
    volatile LONG s_blockInput;
    bool s_blockUntilReleased;
    bool s_linesShown;
    Page s_page = Page::Main;
    int s_row[4];

    // Room jump.
    int s_stage;
    int s_roomPos;
    int s_entry;
    std::vector<int> s_stageRooms[16];
    bool s_stageRoomsBuilt[16];
    std::vector<int> s_entryCounts; // per room; -2 = not read yet
    std::vector<int8_t> s_roomAvailable; // per room; -1 = not checked yet

    // Inventory.
    int s_character;
    int s_editSlot; // -1 = add
    int s_editItem = 43;
    int s_editCount = 1;

    // Shared with DebugMenuOnPlayable (game thread too; locked for safety).
    CRITICAL_SECTION s_lock;
    bool s_lockInitialized;
    std::vector<Pending> s_pending;
    bool s_invincible;
    bool s_clearInvincible;
    bool s_healPending; // the menu turned invincibility on: full health at the next playable frame
    bool s_inputHooksEnabled;
    bool s_botXInputHooksInstalled;
    bool s_invincibilityHooksInstalled;
    char s_status[96] = "";

    void EnsureLock()
    {
        if (!s_lockInitialized)
        {
            InitializeCriticalSection(&s_lock);
            s_lockInitialized = true;
        }
    }

    Key s_keys[] = {
        {VK_F5, false}, {VK_UP, true},     {VK_DOWN, true},  {VK_LEFT, true},  {VK_RIGHT, true},
        {VK_RETURN, false}, {VK_ESCAPE, false}, {VK_BACK, false}, {VK_PRIOR, true}, {VK_NEXT, true},
    };
    enum KeyIndex
    {
        kKeyMenu,
        kKeyUp,
        kKeyDown,
        kKeyLeft,
        kKeyRight,
        kKeyEnter,
        kKeyEsc,
        kKeyBack,
        kKeyPageUp,
        kKeyPageDown,
        kKeyCount,
    };

    // The pad: what Hook_XInputGetState saw on each controller at the game's own polls, before the menu holds the pad
    // back from the game. The stick counts as the D-pad. s_padLatch keeps a press shorter than a frame.
    constexpr uint16_t kPadMenuButton = XINPUT_GAMEPAD_BACK;
    constexpr uint16_t kPadKeys[kKeyCount] = {
        kPadMenuButton,
        XINPUT_GAMEPAD_DPAD_UP,
        XINPUT_GAMEPAD_DPAD_DOWN,
        XINPUT_GAMEPAD_DPAD_LEFT,
        XINPUT_GAMEPAD_DPAD_RIGHT,
        XINPUT_GAMEPAD_A,
        XINPUT_GAMEPAD_B,
        0, // Backspace: B is the pad's back
        XINPUT_GAMEPAD_LEFT_SHOULDER,
        XINPUT_GAMEPAD_RIGHT_SHOULDER,
    };
    volatile LONG s_padHeld[XUSER_MAX_COUNT];
    volatile LONG s_padLatch;

    uint16_t StickAsDPad(const XINPUT_GAMEPAD& pad, uint16_t before)
    {
        // On at 20000 of 32767, off again under 14000, so a stick held near the threshold doesn't flicker.
        auto on = [before](int value, uint16_t button) { return value > ((before & button) != 0 ? 14000 : 20000); };
        uint16_t out = 0;
        if (on(pad.sThumbLY, XINPUT_GAMEPAD_DPAD_UP))
            out |= XINPUT_GAMEPAD_DPAD_UP;
        if (on(-pad.sThumbLY, XINPUT_GAMEPAD_DPAD_DOWN))
            out |= XINPUT_GAMEPAD_DPAD_DOWN;
        if (on(-pad.sThumbLX, XINPUT_GAMEPAD_DPAD_LEFT))
            out |= XINPUT_GAMEPAD_DPAD_LEFT;
        if (on(pad.sThumbLX, XINPUT_GAMEPAD_DPAD_RIGHT))
            out |= XINPUT_GAMEPAD_DPAD_RIGHT;
        return out;
    }

    void NotePad(DWORD user, const XINPUT_GAMEPAD* pad)
    {
        if (user >= XUSER_MAX_COUNT)
            return;
        auto before = static_cast<uint16_t>(s_padHeld[user]);
        uint16_t now = pad != nullptr ? static_cast<uint16_t>(pad->wButtons | StickAsDPad(*pad, before)) : 0;
        InterlockedExchange(&s_padHeld[user], now);
        if ((now & ~before) != 0)
            InterlockedOr(&s_padLatch, now & ~before);
    }

    // The buttons held on any controller, or pressed since the last call.
    uint16_t TakePadButtons()
    {
        LONG buttons = InterlockedExchange(&s_padLatch, 0);
        for (volatile LONG& held : s_padHeld)
            buttons |= held;
        return static_cast<uint16_t>(buttons);
    }

    template <typename T>
    T Read(uintptr_t address)
    {
        return *reinterpret_cast<const T*>(address);
    }

    void SetStatus(const char* fmt, ...)
    {
        char text[sizeof(s_status)];
        va_list args;
        va_start(args, fmt);
        _vsnprintf_s(text, _TRUNCATE, fmt, args);
        va_end(args);
        EnterCriticalSection(&s_lock);
        std::memcpy(s_status, text, sizeof(text));
        LeaveCriticalSection(&s_lock);
        enhanced::Log("debug menu: %s", text);
    }

    bool GameHasFocus()
    {
        DWORD pid = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &pid);
        return pid == GetCurrentProcessId();
    }

    // --- Game data ------------------------------------------------------------------------------

    const char* ItemName(int id)
    {
        if (id >= 0 && id < enhanced::kItemNameCount && enhanced::kItemNames[id][0] != '\0')
            return enhanced::kItemNames[id];
        return "?";
    }

    const char* RoomName(int room)
    {
        for (const auto& r : enhanced::kRoomNames)
            if (r.index == room)
                return r.name;
        return "";
    }

    bool IsTwoSlot(int id)
    {
        auto ids = reinterpret_cast<const uint32_t*>(kTwoSlotItems);
        for (int i = 0; i < kTwoSlotItemCount; i++)
            if (ids[i] == static_cast<uint32_t>(id))
                return true;
        return false;
    }

    int32_t* BagSlots(int character)
    {
        auto items = Read<uint8_t*>(kItemManager);
        if (items == nullptr || character < 0 || character > 1)
            return nullptr;
        return reinterpret_cast<int32_t*>(items + kBagOffsets[character] + kBagItems);
    }

    void* Bag(int character)
    {
        auto items = Read<uint8_t*>(kItemManager);
        return items != nullptr ? items + kBagOffsets[character] : nullptr;
    }

    // Rooms of a stage that RequestRoomWarp accepts: gameplay rooms (id < 175) with a scene archive.
    // The cutscene stages (dt, ds, dd, dc, dp) have none, so the stage row skips them.
    const std::vector<int>& StageRoomList(int stage)
    {
        if (!s_stageRoomsBuilt[stage])
        {
            s_stageRoomsBuilt[stage] = true;
            int first, end;
            enhanced::StageRooms(stage, first, end);
            for (int room = first; room < end; room++)
                if (enhanced::WarpRoomProblem(room) == nullptr)
                    s_stageRooms[stage].push_back(room);
        }
        return s_stageRooms[stage];
    }

    // The next stage in direction step (+1/-1) that has a room to jump to; stage itself if none.
    int NextStage(int stage, int step)
    {
        int count = enhanced::StageCount();
        for (int i = 1; i <= count; i++)
        {
            int next = ((stage + step * i) % count + count) % count;
            if (!StageRoomList(next).empty())
                return next;
        }
        return stage;
    }

    int SelectedRoom()
    {
        const auto& rooms = StageRoomList(s_stage);
        return rooms.empty() ? -1 : rooms[s_roomPos % rooms.size()];
    }

    int EntryCount(int room)
    {
        if (room < 0 || room >= 0xAF)
            return -1;
        if (s_entryCounts.size() <= static_cast<size_t>(room))
            s_entryCounts.resize(static_cast<size_t>(room) + 1, -2);
        if (s_entryCounts[room] == -2)
            s_entryCounts[room] = enhanced::SceneEntryCount(room);
        return s_entryCounts[room];
    }

    bool RoomAvailable(int room)
    {
        if (room < 0 || room >= 0xAF)
            return false;
        if (s_roomAvailable.size() <= static_cast<size_t>(room))
            s_roomAvailable.resize(static_cast<size_t>(room) + 1, -1);
        if (s_roomAvailable[room] < 0)
            s_roomAvailable[room] = enhanced::WarpRoomProblem(room) == nullptr ? 1 : 0;
        return s_roomAvailable[room] != 0;
    }

    // Where a jump to room goes: RequestRoomWarp replaces a bgchange variant id with its base room,
    // and the game then loads that room's active variant.
    struct JumpTarget
    {
        int base;
        int resolved;
    };

    JumpTarget ResolveJump(int room)
    {
        if (room < 0)
            return {-1, -1};
        int base = enhanced::BaseRoom(room);
        return {base, enhanced::ResolveRoomVariant(base)};
    }

    // " (as tr07, variant tr1f)", " (as tr07)", " (variant tr1f)" or "" for the status line.
    void DescribeJump(int room, const JumpTarget& t, char (&out)[48])
    {
        char base[16], resolved[16];
        enhanced::FormatRoomCode(t.base, base);
        enhanced::FormatRoomCode(t.resolved, resolved);
        if (t.base != room && t.resolved != t.base)
            sprintf_s(out, " (as %s, variant %s)", base, resolved);
        else if (t.base != room)
            sprintf_s(out, " (as %s)", base);
        else if (t.resolved != room)
            sprintf_s(out, " (variant %s)", resolved);
        else
            out[0] = '\0';
    }

    // Typewriter save point id for the save screen: the room's own, else one in the same stage.
    int SavePointFor(int room)
    {
        static const struct
        {
            int savePoint;
            int rooms[4];
        } kRooms[] = {
            {1, {4, 28}},       {2, {36, 46, 77}},     {3, {47, 70, 71, 72}}, {4, {89}},
            {5, {114}},         {6, {104, 122, 123, 124}}, {7, {112}},        {8, {136}},
            {9, {142, 167}},    {10, {148}},           {11, {173}},           {13, {91}},
        };
        for (const auto& r : kRooms)
            for (int i : r.rooms)
                if (i == room && i != 0)
                    return r.savePoint;
        char code[16];
        enhanced::FormatRoomCode(room, code);
        static const struct
        {
            const char* stage;
            int savePoint;
        } kStages[] = {{"tr", 1}, {"sh", 2}, {"dm", 4}, {"ch", 5}, {"bt", 8}, {"pl", 9}};
        for (const auto& s : kStages)
            if (_strnicmp(code, s.stage, 2) == 0)
                return s.savePoint;
        return 1;
    }

    // --- Actions (game thread, room playable) ----------------------------------------------------

    void ApplyInvincibility()
    {
        auto players = Read<uint8_t*>(kPlayerManager);
        if (players == nullptr)
            return;
        for (size_t offset : {kPlayerControlled, kPlayerPartner})
        {
            void* unit = *reinterpret_cast<void**>(players + offset);
            if (unit == nullptr)
                continue;
            if (s_invincible)
            {
                if ((*reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(unit) + kUnitFlags) & kInvincible) == 0)
                    reinterpret_cast<UnitFlagsFn>(kOnPlayerFlag)(unit, kInvincible);
            }
            else if (s_clearInvincible)
            {
                reinterpret_cast<UnitFlagsFn>(kOffPlayerFlag)(unit, kInvincible);
            }
        }
        s_clearInvincible = false;
    }

    // Full health with the game's own recovery item code, as a Green+Red+Blue mix: the life to the character's maximum
    // and the poison off, then the condition (Fine) and its motions, as the inventory does after a heal. A dead unit
    // stays dead. In co-op only the own player: the partner's life is the other PC's.
    void FullHealPlayers()
    {
        constexpr int32_t kFullHealAndCure = 0x33;
        auto players = game::chara::sPlayer::m_instance;
        auto items = game::chara::sItem::m_instance;
        if (players == nullptr || items == nullptr)
            return;
        bool session = enhanced::coop::GetConfig().session;
        for (auto unit : {players->mpControlled, session ? nullptr : players->mpPartner})
        {
            if (unit == nullptr || unit->mLife <= 0)
                continue;
            int before = unit->mLife;
            uint32_t condition = unit->mCondition;
            items->mBags[0].UseRecoveryItem(unit, kFullHealAndCure);
            if (unit->checkCondition() != condition)
                unit->updateCondition();
            enhanced::Log("debug menu: full health for the %s player (life %d -> %d, condition %u -> %u)",
                          unit == players->mpControlled ? "controlled" : "partner", before, static_cast<int>(unit->mLife),
                          condition, unit->mCondition);
        }
    }

    bool IsInvinciblePlayer(const uint8_t* unit)
    {
        if (!s_invincible)
            return false;
        auto players = Read<uint8_t*>(kPlayerManager);
        return players != nullptr && (unit == *reinterpret_cast<uint8_t**>(players + kPlayerControlled) ||
                                      unit == *reinterpret_cast<uint8_t**>(players + kPlayerPartner));
    }

    // Replace kGiveDamage / kSetLife: the same, except that an invincible player's HP
    // never goes down.
    void __fastcall Hook_UnitLoseHealth(uint8_t* unit, void* /*edx*/, int amount)
    {
        if (!IsInvinciblePlayer(unit))
            *reinterpret_cast<int32_t*>(unit + kUnitHealth) -= amount < 0 ? -amount : amount;
    }

    void __fastcall Hook_UnitSetHealth(uint8_t* unit, void* /*edx*/, int hp)
    {
        auto health = reinterpret_cast<int32_t*>(unit + kUnitHealth);
        if (hp >= *health || !IsInvinciblePlayer(unit))
            *health = hp;
    }

    // Jumps from a small game function to a replacement that does the same, if the code is as expected.
    void ReplaceFunction(uintptr_t address, const uint8_t* code, size_t size, void* hook, const char* what)
    {
        if (std::memcmp(reinterpret_cast<const void*>(address), code, size) != 0)
        {
            enhanced::Log("error: unexpected code at 0x%08X; %s not hooked", static_cast<unsigned>(address), what);
            return;
        }
        uint8_t jump[5] = {0xE9};
        int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(hook) - (address + 5));
        std::memcpy(jump + 1, &rel, sizeof(rel));
        bool ok = enhanced::WriteMemory(reinterpret_cast<void*>(address), jump, sizeof(jump));
        enhanced::Log("debug menu: hook %s (0x%08X): %s", what, static_cast<unsigned>(address), ok ? "ok" : "failed");
    }

    // The slot an edit applies to: a filler slot belongs to the two-slot item before it.
    int MainSlot(const int32_t* slots, int slot)
    {
        return slot > 0 && slots[slot * 2] == kFillerItem ? slot - 1 : slot;
    }

    void RunItemAction(const Pending& p)
    {
        int32_t* slots = BagSlots(p.character);
        if (slots == nullptr)
        {
            SetStatus("No inventory (sItem) yet");
            return;
        }
        const char* who = kCharacters[p.character];
        if (p.action == Action::ItemAdd)
        {
            int slot = reinterpret_cast<BagAddFn>(kGetItem)(Bag(p.character), p.item, p.count);
            if (slot < 0)
                SetStatus("%s's bag has no room for %s", who, ItemName(p.item));
            else
                SetStatus("Added %s x%d to %s's bag (slot %d)", ItemName(p.item), p.count, who, slot + 1);
            return;
        }

        int slot = MainSlot(slots, p.slot);
        int old = slots[slot * 2];
        bool oldTwoSlot = IsTwoSlot(old) && slot + 1 < kBagSlots && slots[(slot + 1) * 2] == kFillerItem;
        if (p.action == Action::ItemRemove)
        {
            slots[slot * 2] = 0;
            slots[slot * 2 + 1] = 0;
            if (oldTwoSlot)
                slots[(slot + 1) * 2] = slots[(slot + 1) * 2 + 1] = 0;
            SetStatus("Removed %s from %s's slot %d", ItemName(old), who, slot + 1);
            return;
        }

        // ItemSet.
        if (IsTwoSlot(p.item))
        {
            bool nextFree = slot + 1 < kBagSlots &&
                            (oldTwoSlot || slots[(slot + 1) * 2] == 0 || slots[(slot + 1) * 2] == kFillerItem);
            if (slot % 2 != 0 || !nextFree)
            {
                SetStatus("%s needs two slots: an odd slot (1, 3, 5) with the next one empty", ItemName(p.item));
                return;
            }
            // The game's own add function leaves 1 as the filler's count.
            slots[(slot + 1) * 2] = kFillerItem;
            slots[(slot + 1) * 2 + 1] = 1;
        }
        else if (oldTwoSlot)
        {
            slots[(slot + 1) * 2] = slots[(slot + 1) * 2 + 1] = 0;
        }
        slots[slot * 2] = p.item;
        slots[slot * 2 + 1] = p.count;
        SetStatus("Set %s's slot %d to %s x%d", who, slot + 1, ItemName(p.item), p.count);
    }

    // Room phases (sRoomControl's cRoomPhaseManager; the Bot Channel wiki page lists them).
    constexpr int kPhaseMain = 1;
    constexpr int kPhaseDoorLoad = 4;
    constexpr int kPhaseSubScreen = 5;
    constexpr int kPhaseUpCut = 7;
    constexpr int kPhaseChange = 9;
    constexpr int kPhaseEventDemo = 10;
    constexpr int kPhaseMap = 11;
    constexpr int kPhaseMovie = 12;
    constexpr int kPhaseEvent = 13;
    constexpr int kPhaseDead = 14;

    // Why the save screen can't be opened now, or nullptr. Reads only; game thread, or any thread under Guarded.
    const char* SaveRefusalNow()
    {
        // The game's areas, from the top of the stack: system areas sit above aGame (seen: two of them), so the first
        // of aGame, aInGameStart and aTitle decides.
        auto areas = mt::sArea::mpInstance;
        uint32_t count = areas != nullptr && areas->mCount <= 8 ? areas->mCount : 0;
        uintptr_t found = 0;
        for (uint32_t i = count; i-- > 0 && found == 0;)
        {
            void* area = areas->mpAreas[i];
            uintptr_t vt = area != nullptr ? *static_cast<uintptr_t*>(area) : 0;
            if (vt == game::area::aGame::kVtable || vt == game::area::aInGameStart::kVtable ||
                vt == game::area::aTitle::kVtable)
                found = vt;
        }
        if (found != game::area::aGame::kVtable)
            return "not in a game";
        auto room = game::room::sRoomControl::m_instance;
        auto saves = game::save::sSaveManager::m_instance;
        if (room == nullptr || saves == nullptr || saves->mpSave == nullptr || enhanced::CurrentRoom() < 0)
            return "not in a game";
        int phase = room->mPhases.mPhase, pending = room->mPhases.mPending;
        auto either = [&](std::initializer_list<int> phases) {
            for (int x : phases)
                if (phase == x || pending == x)
                    return true;
            return false;
        };
        if (either({kPhaseDead}))
            return "game over";
        if (either({kPhaseDoorLoad, kPhaseChange}))
            return "during a door or room change";
        if (either({kPhaseUpCut, kPhaseEventDemo, kPhaseMovie, kPhaseEvent}))
            return "during an event";
        if (either({kPhaseSave}))
            return "the save screen is already open";
        if (either({kPhaseSubScreen, kPhaseMap}))
            return "close the inventory or map first";
        if (phase != kPhaseMain || pending != -1)
            return "the room is not playable";
        if (saves->mpSave->mOp != 0 || saves->mpSave->mStep != 0)
            return "a save or load is running";
        auto players = Read<uint8_t*>(kPlayerManager);
        auto unit = players != nullptr ? *reinterpret_cast<const uint8_t**>(players + kPlayerControlled) : nullptr;
        if (unit == nullptr)
            return "no player";
        if (*reinterpret_cast<const int32_t*>(unit + kUnitHealth) <= 0)
            return "game over";
        return nullptr;
    }

    const char* SaveRefusal()
    {
        return enhanced::GuardedOr<const char*>("the game state could not be read", [] { return SaveRefusalNow(); });
    }

    // Opens the game's save screen without an Ink Ribbon: what the typewriter opcode (0x57A9D0) does after its
    // "use an Ink Ribbon?" prompt. Only from the cRoomPhaseMain hook (DebugMenuOnPlayable), with the room playable.
    bool RunSave()
    {
        if (const char* why = SaveRefusal())
        {
            SetStatus("Save not possible: %s", why);
            return false;
        }
        auto room = game::room::sRoomControl::m_instance;
        auto saves = game::save::sSaveManager::m_instance;
        int savePoint = SavePointFor(enhanced::CurrentRoom());
        saves->mSavePoint = static_cast<uint8_t>(savePoint);
        room->pushPhase(kPhaseSave);
        SetStatus("Opened the save screen in room %d (save point %d)", enhanced::CurrentRoom(), savePoint);
        return true;
    }

    // --- Menu -----------------------------------------------------------------------------------

    void Queue(const Pending& p)
    {
        EnterCriticalSection(&s_lock);
        // A short queue: edits made while the room isn't playable (e.g. over the inventory screen) wait.
        if (s_pending.size() < 16)
            s_pending.push_back(p);
        LeaveCriticalSection(&s_lock);
    }

    // The main page's rows: the co-op ones only in a session. Players invite from Steam's friends list. The co-op test
    // rows (desync, drop, network cut) only with enhanced-debug.ini: a player shouldn't break their own session from F5.
    enum class MainRow
    {
        RoomJump,
        Save,
        Invincible,
        Inventory,
        ItemBox,
        Resync,
        Desync,
        Drop,
        NetCut,
        Close,
    };

    int MainRows(MainRow (&out)[16])
    {
        int n = 0;
        for (MainRow r : {MainRow::RoomJump, MainRow::Save, MainRow::Invincible, MainRow::Inventory, MainRow::ItemBox})
            out[n++] = r;
        if (enhanced::coop::GetConfig().session)
        {
            out[n++] = MainRow::Resync;
            if (enhanced::DebugEnabled())
                for (MainRow r : {MainRow::Desync, MainRow::Drop, MainRow::NetCut})
                    out[n++] = r;
        }
        out[n++] = MainRow::Close;
        return n;
    }

    // For the open log: the main page's row count, and whether the co-op test rows are on it.
    void LogMenuOpen(const char* how)
    {
        MainRow rows[16];
        int n = MainRows(rows);
        bool tests = false;
        for (int i = 0; i < n; i++)
            tests = tests || rows[i] == MainRow::Desync;
        enhanced::Log("debug menu: open%s (%d rows%s)", how, n, tests ? ", the co-op test rows" : "");
    }

    int RowCount(Page page)
    {
        MainRow rows[16];
        switch (page)
        {
        case Page::Main:
            return MainRows(rows);
        case Page::Room:
            return 4;
        case Page::Inventory:
            return 1 + kBagSlots + 1;
        case Page::Item:
            return s_editSlot < 0 ? 3 : 4;
        }
        return 1;
    }

    int Wrap(int value, int count)
    {
        return count <= 0 ? 0 : ((value % count) + count) % count;
    }

    int Clamp(int value, int lo, int hi)
    {
        return value < lo ? lo : value > hi ? hi : value;
    }

    void OpenRoomPage()
    {
        int room = enhanced::CurrentRoom();
        s_stage = 0;
        s_roomPos = 0;
        for (int st = 0; st < enhanced::StageCount() && room >= 0; st++)
        {
            int first, end;
            enhanced::StageRooms(st, first, end);
            if (room < first || room >= end)
                continue;
            s_stage = st;
            const auto& rooms = StageRoomList(st);
            for (size_t i = 0; i < rooms.size(); i++)
                if (rooms[i] == room)
                    s_roomPos = static_cast<int>(i);
        }
        s_entry = 0;
        s_page = Page::Room;
    }

    void OpenItemPage(int slot)
    {
        s_editSlot = slot;
        if (slot >= 0)
        {
            if (const int32_t* slots = BagSlots(s_character))
            {
                int main = MainSlot(slots, slot);
                s_editSlot = main;
                if (slots[main * 2] >= kMinItem && slots[main * 2] <= kMaxItem)
                {
                    s_editItem = slots[main * 2];
                    s_editCount = Clamp(slots[main * 2 + 1], 0, kMaxAmount);
                }
            }
        }
        s_row[static_cast<int>(Page::Item)] = 0;
        s_page = Page::Item;
    }

    // Left/Right (and Page Up/Down for x10) on a value row.
    void ChangeValue(int delta)
    {
        int row = s_row[static_cast<int>(s_page)];
        switch (s_page)
        {
        case Page::Room:
            if (row == 0)
            {
                s_stage = NextStage(s_stage, delta > 0 ? 1 : -1);
                s_roomPos = 0;
                s_entry = 0;
            }
            else if (row == 1)
            {
                s_roomPos = Wrap(s_roomPos + delta, static_cast<int>(StageRoomList(s_stage).size()));
                s_entry = 0;
            }
            else if (row == 2)
            {
                // All 16 slots the engine allows, so an invalid entry can be tried on purpose.
                s_entry = Wrap(s_entry + delta, 16);
            }
            break;
        case Page::Inventory:
            if (row == 0)
                s_character = Wrap(s_character + 1, 2);
            break;
        case Page::Item:
            if (row == 0)
                s_editItem = kMinItem + Wrap(s_editItem - kMinItem + delta, kMaxItem - kMinItem + 1);
            else if (row == 1)
                s_editCount = Clamp(s_editCount + delta, 0, kMaxAmount);
            break;
        default:
            break;
        }
    }

    void Back()
    {
        switch (s_page)
        {
        case Page::Main:
            s_open = false;
            break;
        case Page::Room:
        case Page::Inventory:
            s_page = Page::Main;
            break;
        case Page::Item:
            s_page = Page::Inventory;
            break;
        }
    }

    void Select()
    {
        int row = s_row[static_cast<int>(s_page)];
        Pending p;
        switch (s_page)
        {
        case Page::Main:
        {
            MainRow rows[16];
            MainRow r = row < MainRows(rows) ? rows[row] : MainRow::Close;
            if (r == MainRow::RoomJump)
                OpenRoomPage();
            else if (r == MainRow::Save)
            {
                if (const char* why = SaveRefusal())
                {
                    SetStatus("Save not possible: %s", why);
                }
                else
                {
                    p.action = Action::Save;
                    p.queuedAt = GetTickCount64();
                    Queue(p);
                    s_open = false;
                }
            }
            else if (r == MainRow::Invincible)
            {
                EnterCriticalSection(&s_lock);
                s_invincible = !s_invincible;
                s_clearInvincible = !s_invincible;
                s_healPending = s_invincible;
                LeaveCriticalSection(&s_lock);
                SetStatus("Invincibility %s", s_invincible ? "on" : "off");
            }
            else if (r == MainRow::Inventory)
            {
                s_page = Page::Inventory;
            }
            else if (r == MainRow::ItemBox)
            {
                p.action = Action::OpenItemBox;
                Queue(p);
                s_open = false;
            }
            else if (r == MainRow::Resync)
            {
                enhanced::coop::SyncRequestResync();
                SetStatus("Co-op: asked the host for its game");
                s_open = false;
            }
            else if (r == MainRow::Desync && enhanced::DebugEnabled())
            {
                enhanced::coop::SyncDesyncTest(kDesyncTestFlag);
                SetStatus("Co-op: flag 0x%03X flipped on this PC only", kDesyncTestFlag);
            }
            else if (r == MainRow::Drop && enhanced::DebugEnabled())
            {
                enhanced::coop::SyncDropTest();
                SetStatus("Co-op: drop test queued");
            }
            else if (r == MainRow::NetCut && enhanced::DebugEnabled())
            {
                enhanced::coop::NetDebugCut(15000);
                SetStatus("Co-op: network cut for 15 s (the connection times out after 10 s)");
                s_open = false;
            }
            else
            {
                s_open = false;
            }
            break;
        }
        case Page::Room:
            if (row == 3)
            {
                p.action = Action::Warp;
                p.room = SelectedRoom();
                p.entry = s_entry;
                if (p.room >= 0)
                {
                    Queue(p);
                    s_open = false;
                }
            }
            break;
        case Page::Inventory:
            if (row >= 1 && row <= kBagSlots)
                OpenItemPage(row - 1);
            else if (row == kBagSlots + 1)
                OpenItemPage(-1);
            break;
        case Page::Item:
            p.character = s_character;
            p.slot = s_editSlot;
            p.item = s_editItem;
            p.count = s_editCount;
            if (row == 2)
                p.action = s_editSlot < 0 ? Action::ItemAdd : Action::ItemSet;
            else if (row == 3)
                p.action = Action::ItemRemove;
            if (p.action != Action::None)
            {
                Queue(p);
                s_page = Page::Inventory;
            }
            break;
        }
    }

    void HandleInput()
    {
        ULONGLONG now = GetTickCount64();
        bool focus = GameHasFocus();
        uint16_t pad = TakePadButtons();
        if (!focus && !(enhanced::BotEnabled() && enhanced::BotWantsInput()))
            pad = 0; // XInput reports the pad to a background window too
        bool fired[kKeyCount] = {};
        bool anyDown = false;
        for (int i = 0; i < kKeyCount; i++)
        {
            Key& k = s_keys[i];
            bool down = (focus && (GetAsyncKeyState(k.vk) & 0x8000) != 0) || (pad & kPadKeys[i]) != 0;
            if (down && !k.down)
            {
                fired[i] = true;
                k.next = now + 400;
            }
            else if (down && k.repeat && now >= k.next)
            {
                fired[i] = true;
                k.next = now + 70;
            }
            k.down = down;
            anyDown |= down;
        }

        if (fired[kKeyMenu])
        {
            s_open = !s_open;
            if (s_open)
            {
                s_page = Page::Main;
                LogMenuOpen("");
            }
        }
        else if (s_open)
        {
            // (The modulo is a no-op; without it GCC 13 -Warray-bounds misreads the index range.)
            int& row = s_row[static_cast<size_t>(s_page) % std::size(s_row)];
            int rows = RowCount(s_page);
            if (fired[kKeyUp])
                row = Wrap(row - 1, rows);
            if (fired[kKeyDown])
                row = Wrap(row + 1, rows);
            if (fired[kKeyLeft])
                ChangeValue(-1);
            if (fired[kKeyRight])
                ChangeValue(1);
            if (fired[kKeyPageUp])
                ChangeValue(-10);
            if (fired[kKeyPageDown])
                ChangeValue(10);
            if (fired[kKeyEnter])
                Select();
            else if (fired[kKeyEsc] || fired[kKeyBack])
                Back();
            s_row[static_cast<int>(s_page)] = Wrap(s_row[static_cast<int>(s_page)], RowCount(s_page));
        }

        static bool wasOpen;
        if (wasOpen && !s_open)
        {
            enhanced::Log("debug menu: close");
            // Keep the keys and buttons that closed the menu (Esc, Enter, F5, A, B) away from the game.
            s_blockUntilReleased = true;
        }
        wasOpen = s_open;
        if (s_blockUntilReleased && !anyDown)
            s_blockUntilReleased = false;
        InterlockedExchange(&s_blockInput, s_open || s_blockUntilReleased ? 1 : 0);
    }

    // --- Layout ---------------------------------------------------------------------------------

    struct Builder
    {
        Line lines[enhanced::debugdraw::kMaxLines];
        int count = 0;

        void Add(Style style, const char* fmt, ...)
        {
            if (count >= enhanced::debugdraw::kMaxLines)
                return;
            Line& line = lines[count++];
            va_list args;
            va_start(args, fmt);
            _vsnprintf_s(line.text, _TRUNCATE, fmt, args);
            va_end(args);
            line.style = style;
        }

        // A selectable row: "> text" when selected.
        void Row(int index, const char* fmt, ...)
        {
            if (count >= enhanced::debugdraw::kMaxLines)
                return;
            char text[sizeof(Line::text)];
            va_list args;
            va_start(args, fmt);
            _vsnprintf_s(text, _TRUNCATE, fmt, args);
            va_end(args);
            bool selected = s_row[static_cast<int>(s_page)] == index;
            Add(selected ? Style::Selected : Style::Normal, "%s %s", selected ? ">" : " ", text);
        }
    };

    void FormatSlot(char (&out)[64], const int32_t* slots, int i)
    {
        int id = slots[i * 2], count = slots[i * 2 + 1];
        if (id == 0)
            sprintf_s(out, "-");
        else if (id == kFillerItem)
            sprintf_s(out, "  (second slot)");
        else
            sprintf_s(out, "%-22.22s x%d  [%d]", ItemName(id), count, id);
    }

    void BuildLines()
    {
        Builder b;
        char code[16];
        int current = enhanced::CurrentRoom();
        switch (s_page)
        {
        case Page::Main:
        {
            b.Add(Style::Title, "Enhanced debug menu");
            if (current >= 0)
            {
                enhanced::FormatRoomCode(current, code);
                b.Add(Style::Dim, "Room %s  %.40s", code, RoomName(current));
            }
            else
            {
                b.Add(Style::Dim, "Not in a room");
            }
            auto players = Read<uint8_t*>(kPlayerManager);
            auto unit = players != nullptr ? *reinterpret_cast<uint8_t**>(players + kPlayerControlled) : nullptr;
            if (unit != nullptr)
            {
                auto pos = reinterpret_cast<const float*>(unit + kUnitPosition);
                b.Add(Style::Dim, "Player HP %d  pos %.0f, %.0f, %.0f", *reinterpret_cast<const int32_t*>(unit + kUnitHealth),
                      pos[0], pos[1], pos[2]);
            }
            bool invincible;
            EnterCriticalSection(&s_lock);
            invincible = s_invincible;
            LeaveCriticalSection(&s_lock);
            MainRow rows[16];
            int n = MainRows(rows);
            for (int i = 0; i < n; i++)
                switch (rows[i])
                {
                case MainRow::RoomJump: b.Row(i, "Room jump..."); break;
                case MainRow::Save: b.Row(i, "Save game"); break;
                case MainRow::Invincible: b.Row(i, "Invincible: %s", invincible ? "ON" : "OFF"); break;
                case MainRow::Inventory: b.Row(i, "Inventory..."); break;
                case MainRow::ItemBox: b.Row(i, "Open item box"); break;

                case MainRow::Resync: b.Row(i, "Co-op: resync from the host"); break;
                case MainRow::Desync: b.Row(i, "Co-op: desync test (flag 0x%03X here only)", kDesyncTestFlag); break;
                case MainRow::Drop: b.Row(i, "Co-op: drop test item here"); break;
                case MainRow::NetCut: b.Row(i, "Co-op: cut the network for 15 s"); break;
                case MainRow::Close: b.Row(i, "Close"); break;
                }
            break;
        }
        case Page::Room:
        {
            b.Add(Style::Title, "Room jump");
            int room = SelectedRoom();
            JumpTarget target = ResolveJump(room);
            int resolved = target.resolved;
            bool hasVariant = resolved >= 0 && resolved != room;
            char resolvedCode[16], baseCode[16];
            enhanced::FormatRoomCode(resolved, resolvedCode);
            enhanced::FormatRoomCode(target.base, baseCode);
            enhanced::FormatRoomCode(room, code);
            b.Row(0, "Stage  < %s >", enhanced::StageCode(s_stage));
            if (room >= 0 && target.base != room && target.resolved != target.base)
                b.Row(1, "Room   < %s (base %s -> %s) >  %.20s", code, baseCode, resolvedCode, RoomName(room));
            else if (room >= 0 && target.base != room)
                b.Row(1, "Room   < %s (base %s) >  %.24s", code, baseCode, RoomName(room));
            else if (room >= 0 && hasVariant)
                b.Row(1, "Room   < %s -> %s >  %.28s", code, resolvedCode, RoomName(room));
            else if (room >= 0)
                b.Row(1, "Room   < %s >  %.36s", code, RoomName(room));
            else
                b.Row(1, "Room   < none >");
            if (room >= 0 && !RoomAvailable(resolved))
            {
                b.Row(2, "Entry  < %d >  UNAVAILABLE (%s has no scene)", s_entry, hasVariant ? resolvedCode : code);
            }
            else
            {
                int entries = EntryCount(resolved);
                if (entries < 0)
                    b.Row(2, "Entry  < %d >  (entry count unknown)", s_entry);
                else if (s_entry < entries)
                    b.Row(2, "Entry  < %d >  (%s has %d)", s_entry, hasVariant ? resolvedCode : "room", entries);
                else
                    b.Row(2, "Entry  < %d >  NOT IN %s (has %d): uses 0", s_entry, hasVariant ? resolvedCode : "ROOM",
                          entries);
            }
            b.Row(3, "Jump");
            break;
        }
        case Page::Inventory:
        {
            b.Add(Style::Title, "Inventory");
            b.Row(0, "Character  < %s >", kCharacters[s_character]);
            const int32_t* slots = BagSlots(s_character);
            for (int i = 0; i < kBagSlots; i++)
            {
                char text[64] = "?";
                if (slots != nullptr)
                    FormatSlot(text, slots, i);
                b.Row(1 + i, "%d  %s", i + 1, text);
            }
            b.Row(kBagSlots + 1, "Add item...");
            break;
        }
        case Page::Item:
        {
            if (s_editSlot < 0)
                b.Add(Style::Title, "Add item to %s's bag", kCharacters[s_character]);
            else
                b.Add(Style::Title, "%s's slot %d", kCharacters[s_character], s_editSlot + 1);
            b.Row(0, "Item    < %3d %s >%s", s_editItem, ItemName(s_editItem), IsTwoSlot(s_editItem) ? " (2 slots)" : "");
            b.Row(1, "Amount  < %d >", s_editCount);
            b.Row(2, s_editSlot < 0 ? "Add" : "Apply");
            if (s_editSlot >= 0)
                b.Row(3, "Remove");
            break;
        }
        }
        char status[sizeof(s_status)];
        bool waiting;
        EnterCriticalSection(&s_lock);
        std::memcpy(status, s_status, sizeof(status));
        waiting = !s_pending.empty();
        LeaveCriticalSection(&s_lock);
        b.Add(Style::Normal, "");
        if (waiting)
            b.Add(Style::Status, "Waiting for the room to be playable...");
        else if (status[0] != '\0')
            b.Add(Style::Status, "%.60s", status);
        b.Add(Style::Dim, "Up/Down select  Left/Right change  PgUp/PgDn or LB/RB x10");
        b.Add(Style::Dim, "Enter or A OK  Esc or B back  F5 or Select close");
        enhanced::debugdraw::SetLines(b.lines, b.count);
    }

    // A save that waited too long for a playable room is dropped (see kSaveWaitMs).
    void DropStaleSave()
    {
        bool dropped = false;
        EnterCriticalSection(&s_lock);
        if (!s_pending.empty() && s_pending.front().action == Action::Save &&
            GetTickCount64() - s_pending.front().queuedAt > kSaveWaitMs)
        {
            s_pending.erase(s_pending.begin());
            dropped = true;
        }
        LeaveCriticalSection(&s_lock);
        if (dropped)
        {
            const char* why = SaveRefusal();
            SetStatus("Save cancelled: %s", why != nullptr ? why : "the room did not become playable");
        }
    }

    void __fastcall Hook_GameToolMove(void* self, void* /*edx*/)
    {
        s_realMove(self);
        bool coop = enhanced::coop::Enabled();
        if (s_installed || coop)
            enhanced::debugdraw::TryInstall(); // the menu, the co-op status line
        if (coop)
            enhanced::coop::OnLateFrame();
        enhanced::coop::InviteOnLateFrame(); // #176: Steam invites (single-player until someone joins)
        enhanced::coop::SyncSlotTick();      // a save slot a join load borrowed goes back, session or not
        if (!s_installed)
            return; // menu=0: only co-op's late-frame step uses this hook
        DropStaleSave();
        HandleInput();
        if (s_open)
        {
            BuildLines();
            s_linesShown = true;
        }
        else if (s_linesShown)
        {
            enhanced::debugdraw::SetLines(nullptr, 0);
            s_linesShown = false;
        }
    }

    // --- Input to the game ----------------------------------------------------------------------

    using CreateDeviceFn = HRESULT(STDMETHODCALLTYPE*)(void* self, REFGUID guid, void** device, IUnknown* outer);
    using AcquirePollFn = HRESULT(STDMETHODCALLTYPE*)(void* self);
    using GetDeviceStateFn = HRESULT(STDMETHODCALLTYPE*)(void* self, DWORD size, void* data);
    using GetDeviceDataFn = HRESULT(STDMETHODCALLTYPE*)(void* self, DWORD objectSize, void* data, DWORD* count,
                                                        DWORD flags);
    using XInputGetStateFn = DWORD(WINAPI*)(DWORD user, XINPUT_STATE* state);
    using XInputSetStateFn = DWORD(WINAPI*)(DWORD user, XINPUT_VIBRATION* vibration);
    using XInputGetCapabilitiesFn = DWORD(WINAPI*)(DWORD user, DWORD flags, XINPUT_CAPABILITIES* capabilities);

    // IDirectInput8 / IDirectInputDevice8 vtable indices.
    constexpr int kCreateDeviceIndex = 3;
    constexpr int kAcquireIndex = 7;
    constexpr int kGetDeviceStateIndex = 9;
    constexpr int kGetDeviceDataIndex = 10;
    constexpr int kPollIndex = 25;
    // The game imports xinput1_3.dll by ordinal; GetState=2, SetState=3, GetCapabilities=4.
    constexpr WORD kXInputGetStateOrdinal = 2;
    constexpr WORD kXInputSetStateOrdinal = 3;
    constexpr WORD kXInputGetCapabilitiesOrdinal = 4;

    struct VtableHooks
    {
        void** vtable;
        void* real[5]; // 0=CreateDevice, 1=GetDeviceState, 2=GetDeviceData, 3=Acquire, 4=Poll
    };
    VtableHooks s_vtables[8];
    int s_vtableCount;
    XInputGetStateFn s_realXInputGetState;
    XInputSetStateFn s_realXInputSetState;
    XInputGetCapabilitiesFn s_realXInputGetCapabilities;

    void* RealFor(void* self, int which)
    {
        void** vtable = *static_cast<void***>(self);
        for (int i = 0; i < s_vtableCount; i++)
            if (s_vtables[i].vtable == vtable)
                return s_vtables[i].real[which];
        return nullptr;
    }

    HRESULT STDMETHODCALLTYPE Hook_Acquire(void* self)
    {
        auto real = reinterpret_cast<AcquirePollFn>(RealFor(self, 3));
        HRESULT hr = real != nullptr ? real(self) : E_FAIL;
        if (FAILED(hr) && ((enhanced::BotEnabled() && enhanced::BotWantsInput()) || enhanced::coop::StoryInjectingInput()))
            return S_OK;
        return hr;
    }

    HRESULT STDMETHODCALLTYPE Hook_Poll(void* self)
    {
        auto real = reinterpret_cast<AcquirePollFn>(RealFor(self, 4));
        HRESULT hr = real != nullptr ? real(self) : E_FAIL;
        if (FAILED(hr) && ((enhanced::BotEnabled() && enhanced::BotWantsInput()) || enhanced::coop::StoryInjectingInput()))
            return S_OK;
        return hr;
    }

    HRESULT STDMETHODCALLTYPE Hook_GetDeviceState(void* self, DWORD size, void* data)
    {
        auto real = reinterpret_cast<GetDeviceStateFn>(RealFor(self, 1));
        HRESULT hr = real != nullptr ? real(self, size, data) : E_FAIL;
        if (data != nullptr && s_blockInput)
        {
            if (SUCCEEDED(hr))
            {
                auto bytes = static_cast<uint8_t*>(data);
                if (size == 256 || size == 16 || size == 20)
                {
                    // Keyboard, DIMOUSESTATE, DIMOUSESTATE2.
                    std::memset(data, 0, size);
                }
                else if (size == 80 || size == 272)
                {
                    // DIJOYSTATE(2): POV hats centred, buttons up. Axes are left alone (their
                    // range is set by the game).
                    std::memset(bytes + 32, 0xFF, 16);
                    std::memset(bytes + 48, 0, size == 80 ? 32 : 128);
                }
            }
        }
        else if (data != nullptr && enhanced::BotEnabled())
        {
            enhanced::BotApplyGetDeviceState(size, data, hr);
        }
        if (data != nullptr && !s_blockInput && FAILED(hr) && size == 256 && enhanced::coop::StoryInjectingInput())
        {
            // A background window: the skip's Esc still goes in.
            std::memset(data, 0, size);
            hr = S_OK;
        }
        if (data != nullptr && !s_blockInput && SUCCEEDED(hr))
            enhanced::coop::StoryFilterKeyboardState(size, data);
        return hr;
    }

    HRESULT STDMETHODCALLTYPE Hook_GetDeviceData(void* self, DWORD objectSize, void* data, DWORD* count, DWORD flags)
    {
        auto real = reinterpret_cast<GetDeviceDataFn>(RealFor(self, 2));
        DWORD cap = count != nullptr ? *count : 0;
        HRESULT hr = real != nullptr ? real(self, objectSize, data, count, flags) : E_FAIL;
        if (s_blockInput)
        {
            if (SUCCEEDED(hr) && count != nullptr)
                *count = 0;
        }
        else if (enhanced::BotEnabled())
        {
            enhanced::BotApplyGetDeviceData(objectSize, data, count, flags, hr);
        }
        if (!s_blockInput && FAILED(hr) && count != nullptr && enhanced::coop::StoryInjectingInput())
        {
            *count = 0;
            hr = S_OK;
        }
        if (!s_blockInput && SUCCEEDED(hr))
            enhanced::coop::StoryFilterKeyboardData(objectSize, data, count, cap, flags);
        return hr;
    }

    VtableHooks* HookVtable(void** vtable)
    {
        for (int i = 0; i < s_vtableCount; i++)
            if (s_vtables[i].vtable == vtable)
                return nullptr;
        if (s_vtableCount == _countof(s_vtables))
            return nullptr;
        VtableHooks& h = s_vtables[s_vtableCount];
        h.vtable = vtable;
        return &h;
    }

    HRESULT STDMETHODCALLTYPE Hook_CreateDevice(void* self, REFGUID guid, void** device, IUnknown* outer)
    {
        auto real = reinterpret_cast<CreateDeviceFn>(RealFor(self, 0));
        HRESULT hr = real != nullptr ? real(self, guid, device, outer) : E_FAIL;
        if (SUCCEEDED(hr) && device != nullptr && *device != nullptr)
        {
            void** vtable = *static_cast<void***>(*device);
            if (VtableHooks* h = HookVtable(vtable))
            {
                h->real[1] = vtable[kGetDeviceStateIndex];
                h->real[2] = vtable[kGetDeviceDataIndex];
                h->real[3] = vtable[kAcquireIndex];
                h->real[4] = vtable[kPollIndex];
                s_vtableCount++;
                void* state = reinterpret_cast<void*>(&Hook_GetDeviceState);
                void* data = reinterpret_cast<void*>(&Hook_GetDeviceData);
                bool ok = enhanced::WriteMemory(&vtable[kGetDeviceStateIndex], &state, sizeof(state)) &&
                          enhanced::WriteMemory(&vtable[kGetDeviceDataIndex], &data, sizeof(data));
                // The bot's input and co-op's skip (StoryInjectingInput) also work in a background
                // window.
                if (enhanced::BotEnabled() || enhanced::coop::Enabled() || enhanced::coop::InvitesWanted())
                {
                    void* acquire = reinterpret_cast<void*>(&Hook_Acquire);
                    void* poll = reinterpret_cast<void*>(&Hook_Poll);
                    ok = ok && enhanced::WriteMemory(&vtable[kAcquireIndex], &acquire, sizeof(acquire)) &&
                         enhanced::WriteMemory(&vtable[kPollIndex], &poll, sizeof(poll));
                }
                enhanced::Log("debug menu: hook DirectInput device input: %s", ok ? "ok" : "failed");
            }
        }
        return hr;
    }

    DWORD WINAPI Hook_XInputGetState(DWORD user, XINPUT_STATE* state)
    {
        DWORD result = s_realXInputGetState != nullptr ? s_realXInputGetState(user, state) : ERROR_DEVICE_NOT_CONNECTED;
        if (state != nullptr && enhanced::BotEnabled())
            enhanced::BotApplyXInputGetState(user, state, result);
        if (s_installed)
            NotePad(user, result == ERROR_SUCCESS && state != nullptr ? &state->Gamepad : nullptr);
        if (state == nullptr || result != ERROR_SUCCESS)
            return result;
        if (s_blockInput)
        {
            std::memset(&state->Gamepad, 0, sizeof(state->Gamepad));
            return result;
        }
        if (s_installed)
            state->Gamepad.wButtons = static_cast<WORD>(state->Gamepad.wButtons & ~kPadMenuButton);
        enhanced::coop::StoryFilterPadButtons(user, &state->Gamepad.wButtons);
        return result;
    }

    DWORD WINAPI Hook_XInputSetState(DWORD user, XINPUT_VIBRATION* vibration)
    {
        DWORD result =
            s_realXInputSetState != nullptr ? s_realXInputSetState(user, vibration) : ERROR_DEVICE_NOT_CONNECTED;
        if (result != ERROR_SUCCESS && enhanced::BotEnabled() && enhanced::BotHasVirtualPad(user))
            return ERROR_SUCCESS;
        return result;
    }

    DWORD WINAPI Hook_XInputGetCapabilities(DWORD user, DWORD flags, XINPUT_CAPABILITIES* capabilities)
    {
        DWORD result = s_realXInputGetCapabilities != nullptr
                           ? s_realXInputGetCapabilities(user, flags, capabilities)
                           : ERROR_DEVICE_NOT_CONNECTED;
        if (capabilities != nullptr && enhanced::BotEnabled())
            enhanced::BotApplyXInputGetCapabilities(user, flags, capabilities, result);
        return result;
    }
}

namespace enhanced
{
    void EnsureInputHooksInstalled()
    {
        EnsureLock();
        if (s_inputHooksEnabled)
            return;
        s_inputHooksEnabled = true;
        s_realXInputGetState = reinterpret_cast<XInputGetStateFn>(HookImport(
            GetModuleHandleW(nullptr), "xinput1_3.dll", "XInputGetState", reinterpret_cast<void*>(&Hook_XInputGetState),
            kXInputGetStateOrdinal));
        Log("input hooks: XInputGetState: %s", s_realXInputGetState != nullptr ? "ok" : "not imported");
    }

    void EnsureBotXInputHooksInstalled()
    {
        EnsureLock();
        if (s_botXInputHooksInstalled || !BotEnabled())
            return;
        s_botXInputHooksInstalled = true;
        s_realXInputGetCapabilities = reinterpret_cast<XInputGetCapabilitiesFn>(
            HookImport(GetModuleHandleW(nullptr), "xinput1_3.dll", "XInputGetCapabilities",
                       reinterpret_cast<void*>(&Hook_XInputGetCapabilities), kXInputGetCapabilitiesOrdinal));
        s_realXInputSetState = reinterpret_cast<XInputSetStateFn>(
            HookImport(GetModuleHandleW(nullptr), "xinput1_3.dll", "XInputSetState",
                       reinterpret_cast<void*>(&Hook_XInputSetState), kXInputSetStateOrdinal));
        Log("bot: hook XInputGetCapabilities: %s; XInputSetState: %s",
            s_realXInputGetCapabilities != nullptr ? "ok" : "not imported",
            s_realXInputSetState != nullptr ? "ok" : "not imported");
    }

    void EnsureInvincibilityHooksInstalled()
    {
        EnsureLock();
        if (s_invincibilityHooksInstalled)
            return;
        s_invincibilityHooksInstalled = true;
        ReplaceFunction(kGiveDamage, kGiveDamageCode, sizeof(kGiveDamageCode),
                        reinterpret_cast<void*>(&Hook_UnitLoseHealth), "unit HP loss");
        ReplaceFunction(kSetLife, kSetLifeCode, sizeof(kSetLifeCode),
                        reinterpret_cast<void*>(&Hook_UnitSetHealth), "unit HP set");
    }

    bool IsInvincible()
    {
        if (!s_lockInitialized)
            return false;
        EnterCriticalSection(&s_lock);
        bool value = s_invincible;
        LeaveCriticalSection(&s_lock);
        return value;
    }

    void SetInvincible(bool enabled)
    {
        EnsureInvincibilityHooksInstalled();
        EnterCriticalSection(&s_lock);
        if (s_invincible && !enabled)
            s_clearInvincible = true;
        s_invincible = enabled;
        ApplyInvincibility();
        LeaveCriticalSection(&s_lock);
    }

    void TickInvincibility()
    {
        if (!s_lockInitialized || (!s_invincible && !s_clearInvincible))
            return;
        EnterCriticalSection(&s_lock);
        ApplyInvincibility();
        LeaveCriticalSection(&s_lock);
    }

    int SavePointForRoom(int room)
    {
        return SavePointFor(room);
    }

    void InstallDebugMenu(int menuKey, bool menu)
    {
        EnsureLock();
        s_menuKey = menuKey > 0 && menuKey < 256 ? menuKey : VK_F5;
        s_keys[kKeyMenu].vk = s_menuKey;

        auto slot = reinterpret_cast<void**>(kGameToolMoveSlot);
        if (reinterpret_cast<uintptr_t>(*slot) != kEmptyStub)
        {
            Log("error: unexpected sGameTool vtable; debug menu not installed");
            return;
        }
        s_realMove = reinterpret_cast<VoidFn>(*slot);
        void* hook = reinterpret_cast<void*>(&Hook_GameToolMove);
        if (!WriteMemory(slot, &hook, sizeof(hook)))
        {
            Log("error: could not hook sGameTool::move; debug menu not installed");
            return;
        }
        // The input hooks pass everything through unless the menu is open or co-op presses a key
        // (a passed skip vote's Esc): the game creates its devices once, at start, so they go in now.
        EnsureInputHooksInstalled();
        if (!menu)
        {
            Log("debug menu: off (menu=0); hook sGameTool::move for co-op's late-frame step: ok");
            return;
        }
        s_installed = true;
        EnsureInvincibilityHooksInstalled();
        Log("debug menu: on (key 0x%02X); hook sGameTool::move: ok", s_menuKey);
    }

    void OnDirectInputCreated(void* directInput)
    {
        if (!s_installed && !s_inputHooksEnabled)
            return;
        void** vtable = *static_cast<void***>(directInput);
        if (VtableHooks* h = HookVtable(vtable))
        {
            h->real[0] = vtable[kCreateDeviceIndex];
            s_vtableCount++;
            void* hook = reinterpret_cast<void*>(&Hook_CreateDevice);
            bool ok = WriteMemory(&vtable[kCreateDeviceIndex], &hook, sizeof(hook));
            Log("debug menu: hook IDirectInput8::CreateDevice: %s", ok ? "ok" : "failed");
        }
    }

    const char* DebugSaveRefusal()
    {
        return SaveRefusal();
    }

    bool DebugOpenSaveScreen()
    {
        return RunSave();
    }

    bool DebugMenuTestOpen(bool open)
    {
        if (!s_installed)
            return false;
        // As F5 does (HandleInput, on the game thread's late frame): the page, the log line, and the game's keyboard
        // blocked from the next frame on while it is open.
        EnterCriticalSection(&s_lock);
        if (open != s_open)
        {
            s_open = open;
            if (open)
            {
                s_page = Page::Main;
                LogMenuOpen(" (bot CoopTest 42)");
            }
            else
                enhanced::Log("debug menu: close (bot CoopTest 42)");
        }
        LeaveCriticalSection(&s_lock);
        return true;
    }

    bool DebugMenuOnPlayable()
    {
        if (!s_installed)
            return false;
        EnterCriticalSection(&s_lock);
        ApplyInvincibility();
        bool heal = s_healPending && s_invincible;
        s_healPending = false;
        LeaveCriticalSection(&s_lock);
        if (heal)
            FullHealPlayers();

        // In the order they were chosen; a warp or save ends the frame (it starts a phase change).
        for (;;)
        {
            Pending p;
            EnterCriticalSection(&s_lock);
            if (!s_pending.empty())
                p = s_pending.front();
            LeaveCriticalSection(&s_lock);
            if (p.action == Action::None)
                return false;
            bool phaseChange = p.action == Action::Warp || p.action == Action::Save || p.action == Action::OpenItemBox;
            if (phaseChange && !CanRequestWarp())
                return false;
            EnterCriticalSection(&s_lock);
            s_pending.erase(s_pending.begin());
            LeaveCriticalSection(&s_lock);

            switch (p.action)
            {
            case Action::Warp:
            {
                JumpTarget target = ResolveJump(p.room);
                char code[16], resolvedCode[16], how[48];
                FormatRoomCode(p.room, code);
                FormatRoomCode(target.resolved, resolvedCode);
                DescribeJump(p.room, target, how);
                if (!RequestRoomWarp(p.room, p.entry))
                {
                    SetStatus("Jump to %s:%d%s not possible (see enhanced.log)", code, p.entry, how);
                    break;
                }
                int count = SceneEntryCount(target.resolved);
                if (count >= 0 && (p.entry < 0 || p.entry >= count))
                    SetStatus("Jump to %s:%d%s: %s has %d entries; using entry 0", code, p.entry, how, resolvedCode,
                              count);
                else
                    SetStatus("Jump to %s:%d%s", code, p.entry, how);
                return true;
            }
            case Action::Save:
                if (RunSave())
                    return true;
                break;
            case Action::OpenItemBox:
            {
                const char* reason = "";
                if (enhanced::ItemBoxDebugOpen(&reason))
                {
                    SetStatus("Opened the item box");
                    return true;
                }
                SetStatus("Item box not opened: %s", reason);
                break;
            }
            default:
                RunItemAction(p);
                break;
            }
        }
    }
}
