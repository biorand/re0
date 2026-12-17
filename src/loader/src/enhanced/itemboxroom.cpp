// Item box rooms (Options > Enhanced > Item box = Boxes): an item box stands in each save room, and examining it
// opens the item box. Everything is done at runtime, with no change to the game's files:
//
//  * The box. Its model is obstacle subtype 0x9F: nativePC\arc\game\ia\ia7f\ia7f.arc (RE1HD's item box at full
//    size, with its lid animation), built into dinput8.dll (embedded.h). The room's preload
//    (sArrange::preLoadCharaResource, 0x411A70) asks for it with the room's records (sGameChara::preLoad), and the
//    resource clean-up (sGameChara::checkUnLoadResource, 0x51F7F0) keeps it while a box room is loaded: it unloads
//    what no placement record of the rooms uses (0x410540), and the box has none. When
//    the game spawns a room's placement
//    records (sSceneInfo::loadLocate, 0x61B240), the box is spawned after them the same way sArrange::loadCharRaw
//    (0x410BB0) spawns a record: sGameChara::create, the angle, the position plus the room's translation, the
//    scale, setModelVisible, the obstacle's onLoad with a record whose flags (+0x1C) are 0, then entryChara. The box
//    is not in sArrange, so nothing of it goes into a save. Its collision is the entry for 0x9F that itembox.cpp
//    adds to the game's obstacle collision table.
//  * Examining it. Each frame of play (room.cpp's room phase hook), the controlled character's examine probe is
//    tested against the box: the same three points ahead of the character as uPlayerBase::checkExtraAtari
//    (0x50A880), inside the box's footprint plus 10. Only when the game's own probe found no event zone (so the
//    room's own examine zones come first), and under the same conditions as a script's examine trigger
//    (cEventCheck::trig_SCAN_FRONT, 0x564070): not in the inventory phases, the action button pressed, and the
//    character free to act (0x4EC1E0 with 7). Then, as the box's room script did: the characters are paused, the
//    lid opens (motion 0), and when it is up the item box opens; when the box screen closes, the lid closes
//    (motion 1).
//
// The placements are in itembox_places.h. Addresses: Jan 28 2025 build, see the Item Box Model wiki page.

#include "guard.h"
#include "hook.h"
#include "itembox_places.h"
#include "loader.h"
#include "log.h"

#include <cmath>
#include <cstdint>
#include <cstring>

namespace
{
    namespace places = enhanced::itembox_places;

    // --- Game addresses (Jan 28 2025) ------------------------------------------------------------------

    constexpr uintptr_t kLoadLocate = 0x61B240; // sSceneInfo::loadLocate(SceneInfo*): __thiscall, ret 4
    constexpr uintptr_t kLoadLocateCallSites[] = {0x57FF7E, 0x60EDDE, 0x60EEAD, 0x60EFDD, 0x60FB5C, 0x61E6BB};
    // sArrange::preLoadCharaResource(int room): __thiscall, ret 4; the room's records' resources
    constexpr uintptr_t kPreload = 0x411A70;
    constexpr uintptr_t kPreloadCallSites[] = {0x552D3B, 0x58037F, 0x60F819, 0x60F84D};
    // sArrange: bool __thiscall(int roomA, int roomB, type, sub), ret 0x10: a record of type/sub is in either room.
    constexpr uintptr_t kRecordInRooms = 0x410540;
    constexpr uintptr_t kRecordInRoomsCallSite = 0x51F941; // in sGameChara::checkUnLoadResource
    constexpr uintptr_t kCharaPreload = 0x5203D0; // sGameChara::preLoad(type, sub, int): __thiscall, ret 0xC
    constexpr size_t kSceneRoom = 0x08;        // SceneInfo: the room's index (sArrange's)
    constexpr size_t kSceneTranslation = 0x20; // SceneInfo: the room's translation, f32[3]

    constexpr uintptr_t kArrange = 0xDCC010;   // sArrange*
    constexpr uintptr_t kGameChara = 0xDCC0D0; // sGameChara*
    constexpr uintptr_t kPlayer = 0xDCBF3C;    // sPlayer*
    constexpr uintptr_t kPad = 0xE2D7C8;       // sPad::mpInstance
    constexpr uintptr_t kRoomControl = 0xDCBEB4; // sRoomControl*
    constexpr uintptr_t kGameInfo = 0xDCBE9C;  // sGameInfo*
    constexpr uintptr_t kCreateFlagEmpty = 0xDCF2E4; // chara::CreateFlag::Empty (what sArrange::loadChar passes)

    // sArrange::convertRotItemData(type, sub, const MtFloat3* in, MtFloat3* out): __thiscall, ret 0x10
    constexpr uintptr_t kConvertRotItemData = 0x40F830;
    // sGameChara::create(type, sub, CreateFlag, SceneInfo*): __thiscall, ret 0x10; the unit or null
    constexpr uintptr_t kCreate = 0x51FA40;
    constexpr uintptr_t kSetAngle = 0x719F20;        // uCoord::setAngle(const MtVector4*): __thiscall
    constexpr uintptr_t kSetModelVisible = 0x6534F0; // uGameModel::setModelVisible(unsigned, bool): __thiscall
    constexpr uintptr_t kEntryChara = 0x619E30;      // sSceneInfo::entryChara(SceneInfo*, unit): __thiscall
    constexpr size_t kOnLoadSlot = 0x90;             // the unit's vtable: onLoad(ArrangeEntryData*)
    // uCharaBase::animSet(motion, AnimFlag, f32, f32): __thiscall; animIsPlaying(): bool __thiscall
    constexpr uintptr_t kAnimSet = 0x521AC0;
    constexpr uintptr_t kAnimIsPlaying = 0x521A00;
    constexpr uint32_t kAnimFlag = 0x10; // what anim_settype2's flags 0 become (0x57CEB0)
    constexpr uintptr_t kGetMain = 0x4EC780;        // sPlayer::getMain(): __thiscall
    constexpr uintptr_t kPlayerBusy = 0x4EC1E0;     // sPlayer: int __thiscall(int what); 0 = free (what 7: examine)
    constexpr uintptr_t kGetExtraAtariNo = 0x522D80; // uCharaBase::getExtraAtariNo(int): __thiscall
    constexpr uintptr_t kGetScrAtari = 0x5264A0;     // uCharaBase::getScrAtari(int): __thiscall; +0x0C radius
    constexpr uintptr_t kGetPlayerPad = 0x600630;    // sGamePad::getPlayerPad(int): __thiscall
    constexpr size_t kPadActionSlot = 0x48;          // the player pad's vtable: action pressed
    constexpr uintptr_t kGetPhase = 0x60D780;        // sRoomControl::getPhase(): __thiscall
    // The script commands, called without a script context (they take null): PlayerPause/Continue, CharPause/Continue.
    constexpr uintptr_t kPlayerPause = 0x56C620;
    constexpr uintptr_t kPlayerContinue = 0x56C700;
    constexpr uintptr_t kCharPause = 0x56C7B0;
    constexpr uintptr_t kCharContinue = 0x56C830;
    // The typewriter's own checks (save_point, 0x57AAF3): game-state flag bit 12, and the controlled character's.
    constexpr uintptr_t kGameStateFlags = 0xA885B0; // sGameInfo: uint32_t* __thiscall()
    constexpr uintptr_t kPlayerCanSave = 0x4ECAB0;  // sPlayer: bool __thiscall()

    constexpr size_t kGameCharaUnits = 0x2C;
    constexpr size_t kGameCharaUnitStride = 0x10;
    constexpr int kGameCharaUnitCount = 0x5A;

    constexpr size_t kUnitPos = 0x40;      // f32[3], then w
    constexpr size_t kUnitScale = 0x60;    // f32[3]
    constexpr size_t kUnitFront = 0xD0;    // f32[3]: the unit's forward axis
    constexpr size_t kUnitMotion = 0x4A4;  // u16: the current motion

    constexpr uint32_t kObstacleType = 0x70;
    constexpr uint32_t kBoxSubType = 0x9F;
    constexpr int kInventoryPhase = 5;
    constexpr int kPhase7 = 7;

    // The box's footprint in its own space (x along its length), and the examine zone's margin.
    constexpr float kHalfLength = 70.0f;
    constexpr float kHalfDepth = 50.0f;
    constexpr float kZoneMargin = 10.0f;
    constexpr float kZoneHeight = 100.0f;

    using FastcallHook = void(__fastcall*)(void* self, void* edx, void* scene);

    // --- State (game thread) ----------------------------------------------------------------------------

    struct Box
    {
        void* unit = nullptr;
        int room = -1; // the room index it was spawned for
        float x = 0, y = 0, z = 0;
        bool turned = false;
    };
    Box s_box;
    enum class Lid
    {
        Closed,
        Opening, // the characters wait for the lid
        Open,    // the item box screen is up
    };
    Lid s_lid = Lid::Closed;
    bool s_installed = false;
    bool s_loggedSpawnError = false;

    template <typename T>
    T Read(const void* base, size_t offset)
    {
        T value;
        std::memcpy(&value, static_cast<const uint8_t*>(base) + offset, sizeof(T));
        return value;
    }

    void* Global(uintptr_t address) { return *reinterpret_cast<void**>(address); }

    const places::Place* FindPlace(int room)
    {
        char code[16];
        enhanced::FormatRoomCode(enhanced::BaseRoom(room), code);
        for (const auto& place : places::kPlaces)
            if (std::strncmp(place.room, code, 4) == 0 && code[4] == '\0')
                return &place;
        return nullptr;
    }

    // Whether unit is one of sGameChara's live units (a room change kills the box).
    bool IsLiveUnit(const void* unit)
    {
        auto chara = static_cast<const uint8_t*>(Global(kGameChara));
        if (unit == nullptr || chara == nullptr)
            return false;
        for (int i = 0; i < kGameCharaUnitCount; i++)
            if (Read<const void*>(chara, kGameCharaUnits + i * kGameCharaUnitStride) == unit)
                return true;
        return false;
    }

    // Spawns the box of the room scene is loading, as sArrange::loadCharRaw spawns a record (see the top).
    void* SpawnBox(void* sceneInfo, void* scene, const places::Place& place)
    {
        void* chara = Global(kGameChara);
        void* arrange = Global(kArrange);
        if (chara == nullptr || arrange == nullptr)
            return nullptr;
        const uint32_t flags = *reinterpret_cast<const uint32_t*>(kCreateFlagEmpty);
        void* unit = reinterpret_cast<void*(__thiscall*)(void*, uint32_t, uint32_t, uint32_t, void*)>(kCreate)(
            chara, kObstacleType, kBoxSubType, flags, scene);
        if (unit == nullptr)
            return nullptr;
        // The record's angle, converted as sArrange::initTable converts a placement's.
        const float rotIn[3] = {0.0f, place.turned ? 1.5707964f : 0.0f, 0.0f};
        float rot[3] = {};
        reinterpret_cast<void(__thiscall*)(void*, uint32_t, uint32_t, const float*, float*)>(kConvertRotItemData)(
            arrange, kObstacleType, kBoxSubType, rotIn, rot);
        const float angle[4] = {rot[0], rot[1], rot[2], 1.0f};
        reinterpret_cast<void(__thiscall*)(void*, const float*)>(kSetAngle)(unit, angle);
        const float* translation = reinterpret_cast<const float*>(static_cast<uint8_t*>(scene) + kSceneTranslation);
        auto u = static_cast<uint8_t*>(unit);
        const float pos[4] = {place.x + translation[0], place.y + translation[1], place.z + translation[2], 0.0f};
        std::memcpy(u + kUnitPos, pos, sizeof(pos));
        const float scale[3] = {1.0f, 1.0f, 1.0f};
        std::memcpy(u + kUnitScale, scale, sizeof(scale));
        std::memset(u + 0x6C, 0, 4);
        reinterpret_cast<void(__thiscall*)(void*, unsigned, bool)>(kSetModelVisible)(unit, 1, true);
        // onLoad reads the record's flags (+0x1C, the placement's Param5): 0, so the collision comes from the table.
        alignas(4) static uint8_t record[0x54];
        std::memset(record, 0, sizeof(record));
        std::memcpy(record + 0x04, &kObstacleType, 4);
        std::memcpy(record + 0x08, &kBoxSubType, 4);
        std::memcpy(record + 0x20, pos, 12);
        std::memcpy(record + 0x2C, rot, 12);
        auto vtable = *reinterpret_cast<uintptr_t* const*>(unit);
        reinterpret_cast<void(__thiscall*)(void*, void*)>(vtable[kOnLoadSlot / 4])(unit, record);
        reinterpret_cast<void(__thiscall*)(void*, void*, void*)>(kEntryChara)(sceneInfo, scene, unit);
        s_box.x = pos[0];
        s_box.y = pos[1];
        s_box.z = pos[2];
        s_box.turned = place.turned;
        return unit;
    }

    void __fastcall Hook_Preload(void* self, void* /*edx*/, int room)
    {
        reinterpret_cast<void(__thiscall*)(void*, int)>(kPreload)(self, room);
        if (FindPlace(room) == nullptr)
            return;
        void* chara = Global(kGameChara);
        if (chara != nullptr)
            enhanced::Guarded([&] {
                reinterpret_cast<void(__thiscall*)(void*, uint32_t, uint32_t, int)>(kCharaPreload)(chara, kObstacleType,
                                                                                                   kBoxSubType, 0);
            });
    }

    bool __fastcall Hook_RecordInRooms(void* self, void* /*edx*/, int roomA, int roomB, uint32_t type, uint32_t sub)
    {
        if (reinterpret_cast<bool(__thiscall*)(void*, int, int, uint32_t, uint32_t)>(kRecordInRooms)(self, roomA, roomB,
                                                                                                    type, sub))
            return true;
        return type == kObstacleType && sub == kBoxSubType &&
               (FindPlace(roomA) != nullptr || FindPlace(roomB) != nullptr);
    }

    void __fastcall Hook_LoadLocate(void* self, void* /*edx*/, void* scene)
    {
        reinterpret_cast<void(__thiscall*)(void*, void*)>(kLoadLocate)(self, scene);
        if (scene == nullptr)
            return;
        const int room = Read<int>(scene, kSceneRoom);
        if (room != s_box.room)
        {
            s_box = {};
            s_lid = Lid::Closed;
        }
        const places::Place* place = FindPlace(room);
        if (place == nullptr)
            return;
        // loadLocate runs again in a room for some events: one box per room.
        if (s_box.room == room && IsLiveUnit(s_box.unit))
            return;
        void* unit = nullptr;
        bool ok = enhanced::Guarded([&] { unit = SpawnBox(self, scene, *place); });
        if (!ok || unit == nullptr)
        {
            if (!s_loggedSpawnError)
                enhanced::Log("itembox: error: the item box in %s could not be spawned%s", place->room,
                              ok ? "" : " (fault)");
            s_loggedSpawnError = true;
            s_box = {};
            return;
        }
        s_box.unit = unit;
        s_box.room = room;
        s_lid = Lid::Closed;
        // Its motion list (+0xEF4) is there once the model is: without it the lid can't move.
        enhanced::Log("itembox: box in %s at (%.0f, %.0f, %.0f)%s%s", place->room, s_box.x, s_box.y, s_box.z,
                      s_box.turned ? ", turned" : "", Read<void*>(unit, 0xEF4) != nullptr ? "" : " (error: no model)");
    }

    // Whether point p (world) is in the box's examine zone: its footprint plus the margin, near its floor.
    bool InZone(const float* p)
    {
        const float dx = std::fabs(p[0] - s_box.x);
        const float dz = std::fabs(p[2] - s_box.z);
        const float hx = (s_box.turned ? kHalfDepth : kHalfLength) + kZoneMargin;
        const float hz = (s_box.turned ? kHalfLength : kHalfDepth) + kZoneMargin;
        return dx <= hx && dz <= hz && std::fabs(p[1] - s_box.y) <= kZoneHeight;
    }

    // The character's examine probe (uPlayerBase::checkExtraAtari's three points) is on the box.
    bool ProbeOnBox(void* character)
    {
        auto c = static_cast<const uint8_t*>(character);
        const float* pos = reinterpret_cast<const float*>(c + kUnitPos);
        const float* front = reinterpret_cast<const float*>(c + kUnitFront);
        void* atari = reinterpret_cast<void*(__thiscall*)(void*, int)>(kGetScrAtari)(character, 0);
        const float radius = atari != nullptr ? Read<float>(atari, 0x0C) : 0.0f;
        const float reach[3] = {radius + 35.0f, radius + 25.0f, 35.0f};
        for (int i = 0; i < 3; i++)
        {
            const float p[3] = {pos[0] + front[0] * reach[i], pos[1] + (i == 0 ? front[1] * reach[i] : 0.0f),
                                pos[2] + front[2] * reach[i]};
            if (InZone(p))
                return true;
        }
        return false;
    }

    // The typewriter's own checks that don't concern the partner (save_point, 0x57AAF3).
    bool TypewriterChecks(void* player)
    {
        void* info = Global(kGameInfo);
        if (info == nullptr)
            return false;
        auto flags = reinterpret_cast<const uint32_t*(__thiscall*)(void*)>(kGameStateFlags)(info);
        if (flags != nullptr && (*flags & 0x1000) != 0)
            return false;
        return reinterpret_cast<bool(__thiscall*)(void*)>(kPlayerCanSave)(player);
    }

    void Examine()
    {
        void* player = Global(kPlayer);
        void* control = Global(kRoomControl);
        void* pad = Global(kPad);
        if (player == nullptr || control == nullptr || pad == nullptr)
            return;
        const int phase = reinterpret_cast<int(__thiscall*)(void*)>(kGetPhase)(control);
        if (phase == kInventoryPhase || phase == kPhase7)
            return;
        void* main = reinterpret_cast<void*(__thiscall*)(void*)>(kGetMain)(player);
        if (main == nullptr)
            return;
        // The room's own examine zones come first.
        if (reinterpret_cast<int(__thiscall*)(void*, int)>(kGetExtraAtariNo)(main, 1) != -1)
            return;
        void* playerPad = reinterpret_cast<void*(__thiscall*)(void*, int)>(kGetPlayerPad)(pad, 0);
        if (playerPad == nullptr)
            return;
        auto padVtable = *reinterpret_cast<uintptr_t* const*>(playerPad);
        if (!reinterpret_cast<bool(__thiscall*)(void*)>(padVtable[kPadActionSlot / 4])(playerPad))
            return;
        if (reinterpret_cast<int(__thiscall*)(void*, int)>(kPlayerBusy)(player, 7) != 0)
            return;
        if (!ProbeOnBox(main))
            return;
        if (!TypewriterChecks(player))
        {
            enhanced::Log("itembox: box examined, but the game doesn't allow the typewriter now");
            return;
        }
        reinterpret_cast<int(__cdecl*)(void*)>(kPlayerPause)(nullptr);
        reinterpret_cast<int(__cdecl*)(void*)>(kCharPause)(nullptr);
        reinterpret_cast<void(__thiscall*)(void*, uint32_t, uint32_t, float, float)>(kAnimSet)(s_box.unit, 0, kAnimFlag,
                                                                                                0.0f, 0.0f);
        s_lid = Lid::Opening;
        enhanced::Log("itembox: box examined; the lid opens");
    }

    void Tick()
    {
        // A unit of another room can have the box's old address: the room must be the box's too.
        if (s_box.unit != nullptr && enhanced::BaseRoom(enhanced::CurrentRoom()) != enhanced::BaseRoom(s_box.room))
            s_box = {};
        if (!IsLiveUnit(s_box.unit))
        {
            s_box.unit = nullptr;
            s_lid = Lid::Closed;
            return;
        }
        switch (s_lid)
        {
        case Lid::Closed:
            Examine();
            break;
        case Lid::Opening:
            if (reinterpret_cast<bool(__thiscall*)(void*)>(kAnimIsPlaying)(s_box.unit))
                break;
            reinterpret_cast<int(__cdecl*)(void*)>(kCharContinue)(nullptr);
            reinterpret_cast<int(__cdecl*)(void*)>(kPlayerContinue)(nullptr);
            {
                const char* reason = "";
                if (enhanced::ItemBoxOpen("examined", &reason))
                    s_lid = Lid::Open;
                else
                {
                    enhanced::Log("itembox: the box didn't open: %s", reason);
                    reinterpret_cast<void(__thiscall*)(void*, uint32_t, uint32_t, float, float)>(kAnimSet)(
                        s_box.unit, 1, kAnimFlag, 0.0f, 0.0f);
                    s_lid = Lid::Closed;
                }
            }
            break;
        case Lid::Open:
            if (enhanced::ItemBoxIsOpen())
                break;
            reinterpret_cast<void(__thiscall*)(void*, uint32_t, uint32_t, float, float)>(kAnimSet)(s_box.unit, 1,
                                                                                                    kAnimFlag, 0.0f, 0.0f);
            s_lid = Lid::Closed;
            break;
        }
    }
}

namespace enhanced
{
    bool InstallItemBoxRooms()
    {
        for (uintptr_t site : kPreloadCallSites)
        {
            if (!BranchGoesTo(site, kCallRel32, kPreload))
            {
                Log("itembox: error: unexpected code at 0x%08X (the room's preload); no item boxes in rooms",
                    static_cast<unsigned>(site));
                return false;
            }
        }
        if (!BranchGoesTo(kRecordInRoomsCallSite, kCallRel32, kRecordInRooms))
        {
            Log("itembox: error: unexpected code at 0x%08X (the resource clean-up); no item boxes in rooms",
                static_cast<unsigned>(kRecordInRoomsCallSite));
            return false;
        }
        for (uintptr_t site : kLoadLocateCallSites)
        {
            if (!BranchGoesTo(site, kCallRel32, kLoadLocate))
            {
                Log("itembox: error: unexpected code at 0x%08X (the room's placement spawn); no item boxes in rooms",
                    static_cast<unsigned>(site));
                return false;
            }
        }
        RedirectBranch(kRecordInRoomsCallSite, kCallRel32, kRecordInRooms, CodeAddress(&Hook_RecordInRooms));
        for (uintptr_t site : kPreloadCallSites)
            RedirectBranch(site, kCallRel32, kPreload, CodeAddress(&Hook_Preload));
        for (uintptr_t site : kLoadLocateCallSites)
            RedirectBranch(site, kCallRel32, kLoadLocate, CodeAddress(&Hook_LoadLocate));
        s_installed = true;
        Log("itembox: item boxes in %zu save rooms", sizeof(places::kPlaces) / sizeof(places::kPlaces[0]));
        return true;
    }

    void ItemBoxRoomTick()
    {
        if (!s_installed)
            return;
        bool ok = Guarded([] { Tick(); });
        if (!ok)
        {
            Log("itembox: error: fault in the item box room code; boxes are off until the next room");
            s_box = {};
            s_lid = Lid::Closed;
        }
    }
}
