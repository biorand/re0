// Co-op M5 (issue #139): enemies and combat in game. Drives enemy::EnemySync (enemy_sync.h) from
// the game: the room owner runs the enemies' AI and sends their states; on the other PC the same
// units are puppets (their AI routine is skipped and the owner's state is written instead). Hits
// are routed to the PC that decides them: a player's hit on an enemy to the room owner (EnemyHit),
// an owned enemy's hit on the remote player to that player's PC (PlayerHit). Shots of the remote
// player are replayed on its puppet (cosmetic; the puppet's own hits and ammo use are dropped).
// Only with role=, sync on and enemies on (the session default). Log prefix "coop: enemy".
//
// Threading: everything runs on the game thread. Messages are queued by OnLateFrame and handled
// on playable frames (EnemyOnPlayable, from SyncOnPlayable once the shared state is synced) and on
// the frames of an inventory or map that doesn't pause the game (SyncOnLiveMenu, M16).
//
// Game addresses (Jan 28 2025 build), see the Co-op wiki page "M5: enemies".

#include "../coop/coop.h"
#include "../coop/enemy_sync.h"
#include "../coop/enemy_target.h"
#include "../coop/transport.h"
#include "../guard.h"
#include "../hook.h"
#include "../loader.h"
#include "../log.h"
#include "../x86emit.h"

#include <cmath>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <set>
#include <vector>

namespace
{
    namespace enemy = enhanced::coop::enemy;
    namespace combat = enhanced::coop::combat;
    namespace net = enhanced::coop::net;
    namespace sync = enhanced::coop::sync;
    using enhanced::x86::Emitter;
    using enemy::EnemyNetId;
    using enemy::EnemyState;

    // Managers.
    constexpr uintptr_t kPlayerManager = 0xDCBF3C;   // sPlayer*: +0x2C controlled, +0x3C partner
    constexpr uintptr_t kGameChara = 0xDCC0D0;       // sGameChara*: units at +0x2C, stride 0x10, 90 entries
    constexpr uintptr_t kArrange = 0xDCC010;         // sArrange*: nodes at +0x28, 0x5C each (record at +8)
    constexpr uintptr_t kItemManager = 0xDCBF44;     // sItem*: bags at +0x20 + c*0x40
    constexpr uintptr_t kBillyVtMain = 0xCCF5A0, kBillyVtDemo = 0xCCFA50;

    // Unit fields (uCharaBase / uEnemyBase).
    constexpr size_t kUnitPos = 0x40, kUnitQuat = 0x50;
    constexpr size_t kUnitMeshBits = 0x110;          // u32[2]
    constexpr size_t kUnitMotion0 = 0x4A4, kUnitFrame0 = 0x4EC, kUnitLast0 = 0x4F4;
    constexpr size_t kUnitMotion1 = 0x5E4, kUnitFrame1 = 0x62C;
    constexpr size_t kUnitArrangeSlot = 0xFF0, kUnitScene = 0xFF4;
    constexpr size_t kUnitSpeed = 0x1004;
    constexpr size_t kUnitLife = 0x1030;
    constexpr size_t kUnitCollision = 0x16EC;        // bit 0x1: not solid
    constexpr uint32_t kCollisionNoPush = 0x8;       // +0x16EC bit 3: no push with the characters (Marcus's grab)
    constexpr size_t kEnemyRoutine = 0x67A4, kEnemySub = 0x67A8, kEnemyStep = 0x67AC, kEnemyArg = 0x67B0;
    constexpr size_t kEnemyPose = 0x67C8;
    constexpr size_t kEnemyVelocity = 0x6810;        // float[4]
    constexpr size_t kEnemyAttr = 0x6840;            // u32[4]
    constexpr size_t kEnemyLastAttacker = 0x6860, kEnemyLastWeapon = 0x6864;
    constexpr size_t kEnemyState = 0x6A0C;
    // Marcus's leech form (type 0x43): the visible body is a child unit (type 0x44, made in the
    // start 0x4B05B0). Its motions are set by the parent's routines only (e.g. 0x4A0ABD: motion 0x24
    // on the body while the parent keeps its own), and the update 0x4B0C40 just advances them. A
    // puppet skips the routines, so the body stood in its bind pose. The parent never uses layer 1
    // (it clears it with 0x521B00(1, 0xFFFF)), so the body's layer 0 travels in motion1 / frame1.
    constexpr int kMarcusType = 0x43;
    constexpr size_t kMarcusBody = 0x6B0C;           // uUnit* (type 0x44)
    // Its 18 leech pieces (0x45) are placed by 0x4A8CC0 (in the update, after the routine) from a
    // per-piece state machine whose states only routine code sets (LeechPieces in enemy_format.h).
    constexpr size_t kMarcusPieceState = 0x6F90;     // u32[18]
    constexpr size_t kMarcusPieceFlags = 0x6AB8;     // u32[18]
    constexpr size_t kMarcusPieceMatrix = 0x6B10;    // float[4][4] x 18
    // Its children: the body, piece 0, pieces 1..17 (stride 0x10) and one 0x41 leech.
    constexpr size_t kMarcusPiece0 = 0x728C, kMarcusPieces = 0x729C, kMarcusLeech = 0x73AC;
    constexpr int kMarcusBodyType = 0x44, kMarcusPieceType = 0x45, kMarcusLeechType = 0x41;
    // A chara's model and motion banks come from its chara resource: sGameChara::create (0x51FA40)
    // binds it through 0x51F570, which calls unit vtable +0xB0 (0x5291A0) with the resource. That
    // takes the resource's model (+0x630) and motion lists only once they are loaded (+0x50 bit 0),
    // and nothing binds them again later. The resources are in sGameChara: a map (+0x5C0, key
    // (type, id) -> resource at node +0x18) and the dependency vector (+0x5C8..+0x5CC) that holds
    // Marcus's children (0x41/0x44/0x45 are dependencies of the 0x43 resource).
    constexpr size_t kUnitModel = 0xF0;              // rModel*
    constexpr size_t kUnitResourceId = 0xFE8;        // the id passed to sGameChara::create (0x529110)
    constexpr size_t kGameCharaResMap = 0x5C0, kGameCharaResDeps = 0x5C8;
    constexpr size_t kResourceId = 0x1AE0, kResourceModel = 0x630, kResourceLoaded = 0x50;
    constexpr size_t kVtResourceType = 0x18;         // __thiscall(res) -> chara type
    constexpr size_t kVtApplyResource = 0xB0;        // __thiscall(unit, res): model (vtable +0x54) and motion banks
    // The Queen Leech (type 0x47, vtable 0xCC3710): its update (vtable +0xA4, 0x4C21E0) runs its
    // AI itself (routine 1: sub table 0xD85338, 16 subs, after 0x4C43B0 picks the target), not
    // through the five routine thunks, so a puppet's AI is skipped by hooking the update. Its HP
    // never goes below 1 (the damage entry 0x4C17B0 clamps it; with flags 0x40 hits only add to
    // +0x6A5C), and pl18 T2's EventProcWait 23 (0x583ED0) waits for HP < 2. Its spit attack is a
    // second state machine in 0x4C2D20 (mode +0x6AA0, step +0x6AA4, timer +0x6A78; layer-1 motions
    // 0x11..0x16), outside the routine; it returns at once while the players +0x6A10 (Billy) /
    // +0x6A14 (Rebecca), which only the AI fills (0x4C1540), are null. Co-op M10.
    constexpr int kQueenLeechType = 0x47;
    constexpr uintptr_t kQueenLeechVtable = 0xCC3710, kQueenLeechUpdate = 0x4C21E0;
    constexpr size_t kVtUpdate = 0xA4;
    constexpr size_t kQlBilly = 0x6A10, kQlRebecca = 0x6A14, kQlFlags = 0x6A18, kQlTarget = 0x6A1C;
    constexpr size_t kQlMotionIndex = 0x6A24, kQlSoundIndex = 0x6A48;
    // M12: its sub-model motions (vtable +0xC4) and its spit machine 0x4C2D20 (__fastcall(unit), called
    // by the update; returns at once unless both players are set): state +0x6AA0 (0 idle, 1 attack,
    // 2 range check), sub +0x6AA4 (attack: 0 mouth motion 0x11, 1 wait, 2 spawn the globs, 3..5),
    // timer +0x6A78; four glob records at +0x6B10 + i*0x40 (+0x00 / +0x04 the two effects, +0x10
    // velocity, +0x20 last position, +0x30 frame counter mod 4; hit tests every 4th frame).
    constexpr uintptr_t kQlSubMotion = 0x4C05F0, kQlHitTest = 0x4C0C80, kQlSpitMachine = 0x4C2D20;
    constexpr uintptr_t kQlSubMotionArg = 0xDCF33C; // the update's a3 for its sub-model idles
    constexpr size_t kVtSubMotion = 0xC4, kVtHitTest = 0x100;
    constexpr size_t kQlSpitState = 0x6AA0, kQlSpitSub = 0x6AA4, kQlSpitTimer = 0x6A78;
    constexpr size_t kQlGlobs = 0x6B10, kQlGlobSize = 0x40;
    constexpr uint32_t kQlLocalFlags = 0x1 | 0x10 | 0x200; // a pending motion; bits the update works out
    // Its sounds by motion frame (0x4C1670): 0xCC36A0[motion index] = first entry in 0xD84C58
    // (8 bytes: f32 frame, u16 SE, u8 volume), ended by frame -1. Indexes 0..25.
    constexpr uintptr_t kQlSoundStart = 0xCC36A0, kQlSoundTable = 0xD84C58;
    constexpr uint32_t kQlMotionCount = 26;
    constexpr size_t kZombieVariant = 0x6AB0, kZombieTarget = 0x6B80;
    constexpr size_t kProjectileShooter = 0x67B4;    // chara 0x72 (getShooter 0x533900)
    constexpr size_t kSceneRoom = 0x0C;
    // Player fields.
    constexpr size_t kPlayerThink = 0x67B8;          // cPlayerThinkBase*: +0x08 state, +0x0C sub, +0x10 step
    constexpr size_t kPlayerWeapon = 0x6950, kPlayerAimDir = 0x6954;

    // Functions.
    constexpr uintptr_t kSetYaw = 0x71AC90;          // __thiscall(unit, float), ret 4
    constexpr uintptr_t kSetMotion0 = 0x521AC0;      // __thiscall(unit, packed, flag, float interp, float start), ret 0x10
    constexpr uintptr_t kSetMotionLayer = 0x521B00;  // __thiscall(unit, layer, packed, flags, interp, start), ret 0x14
    constexpr uintptr_t kSetSolidOff = 0x528EE0;     // __thiscall(unit, bits): +0x16EC |= bits
    constexpr uintptr_t kSetSolidOn = 0x528EC0;      // __thiscall(unit, bits): +0x16EC &= ~bits
    constexpr uintptr_t kPlayerDamage = 0x512570;    // uPlayerBase::damage (vtable +0x88)
    constexpr uintptr_t kChangeState = 0x4FB2A0;     // __thiscall(think, state, sub, step), ret 0xC
    constexpr uintptr_t kGrabPhase = 0x517340;       // __thiscall(player, phase), ret 4: +0x69CC = phase
    constexpr uintptr_t kBagUseAmmo = 0x4DB9C0;      // __thiscall(Bag*, unit, n) -> rounds left, ret 8
    constexpr uintptr_t kBagReload = 0x4DB6B0;       // __thiscall(Bag*) -> 1 if reloaded
    constexpr size_t kVtSetAction = 0xFC;            // __thiscall(unit, routine, sub, step, arg), ret 0x10
    constexpr size_t kVtDamage = 0x8C;               // __thiscall(unit, attacker, vec4* hitPos, HitInfo*), ret 0xC

    // The five AI routine thunks every enemy update calls through its routine table
    // (`mov eax,[ecx]; jmp [eax+0x104+r*4]`).
    constexpr uintptr_t kRoutineThunks[5] = {0x4A01CD, 0x4449A9, 0x4CCC28, 0x4BFFAD, 0x4A01D5};

    // Enemy vtables and their damage entry (+0x8C), from Enemy IDs "uEnemy* vtable table".
    struct DamageSlot
    {
        uintptr_t vtable;
        uintptr_t damage;
    };
    std::vector<DamageSlot> EnemyDamageSlots()
    {
        std::vector<DamageSlot> v = {
            {0xCBDCD8, 0x4200C0}, {0xCC3FE8, 0x4D7120}, {0xCBF0D0, 0x438B00}, {0xCBF5F8, 0x442A60},
            {0xCBF9A0, 0x44D240}, {0xCBFBC8, 0x453150}, {0xCBFE58, 0x45A910}, {0xCC01A8, 0x460B10},
            {0xCC0458, 0x46CC30}, {0xCC08C0, 0x475330}, {0xCC5AE8, 0x475330}, {0xCC0CB0, 0x480570},
            {0xCC13D8, 0x487600}, {0xCC5C60, 0x487600}, {0xCC18E8, 0x491070}, {0xCC1CE8, 0x49F230},
            {0xCC1E60, 0x49F230}, {0xCC1FD8, 0x49F230}, {0xCC25D8, 0x4AF1F0}, {0xCC3248, 0x4BAF40},
            {0xCC3710, 0x4C17B0},
        };
        for (uintptr_t vt = 0xCC4F28; vt <= 0xCC5970; vt += 0x178) // uEnemy11..1a
            v.push_back({vt, 0x4200C0});
        for (uintptr_t vt = 0xCC5DD8; vt <= 0xCC6530; vt += 0x178) // uEnemy50..
            v.push_back({vt, 0x4200C0});
        return v;
    }

    using SetYawFn = void(__thiscall*)(void* unit, float yaw);
    using SetMotion0Fn = void(__thiscall*)(void* unit, uint32_t packed, uint32_t flag, float interp, float start);
    using SetMotionLayerFn = void(__thiscall*)(void* unit, uint32_t layer, uint32_t packed, uint32_t flags, float interp,
                                               float start);
    using BitsFn = void(__thiscall*)(void* unit, uint32_t bits);
    using ResourceTypeFn = int(__thiscall*)(void* res);
    using ApplyResourceFn = void(__thiscall*)(void* unit, void* res);
    using SetActionFn = void(__thiscall*)(void* unit, uint32_t routine, uint32_t sub, uint32_t step, uint32_t arg);
    using EnemyDamageFn = uint32_t(__thiscall*)(void* unit, void* attacker, float* hitPos, void* info);
    using PlayerDamageFn = uint32_t(__thiscall*)(void* unit, void* attacker, float* hitPos, uint32_t group, uint32_t index,
                                                 uint32_t extra);
    using ChangeStateFn = void(__thiscall*)(void* think, int state, int sub, int step);
    using GrabPhaseFn = void(__thiscall*)(void* unit, uint32_t phase);
    using BagUseAmmoFn = uint32_t(__thiscall*)(void* bag, void* unit, uint32_t n);
    using BagReloadFn = uint32_t(__thiscall*)(void* bag);
    using BloodFn = void(__thiscall*)(void* enemy, float* hitPos, int part, uint32_t weapon);
    constexpr uintptr_t kHitBlood = 0x4C8B80;        // __thiscall(enemy, vec4* hitPos, part, weapon), ret 0xC: hit effect by weapon

    template <class T>
    T ReadAt(const void* base, size_t offset)
    {
        T v;
        std::memcpy(&v, static_cast<const uint8_t*>(base) + offset, sizeof(T));
        return v;
    }
    template <class T>
    void WriteAt(void* base, size_t offset, T v)
    {
        std::memcpy(static_cast<uint8_t*>(base) + offset, &v, sizeof(T));
    }
    template <class T>
    T* Global(uintptr_t address)
    {
        return *reinterpret_cast<T**>(address);
    }

    const enhanced::coop::GameOptions& Opt() { return enhanced::coop::GetConfig().game; }
    bool IsHost() { return enhanced::coop::GetConfig().role == net::Role::Host; }
    uint8_t LocalChar() { return Opt().character == enhanced::coop::PlayerCharacter::Billy ? enemy::kBilly : enemy::kRebecca; }
    uint8_t PeerChar() { return LocalChar() == enemy::kBilly ? enemy::kRebecca : enemy::kBilly; }

    LARGE_INTEGER s_qpcFreq;
    uint32_t NowMs()
    {
        if (s_qpcFreq.QuadPart == 0)
            QueryPerformanceFrequency(&s_qpcFreq);
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        return static_cast<uint32_t>(now.QuadPart * 1000 / s_qpcFreq.QuadPart);
    }

    uint8_t* PlayerUnit(size_t slot)
    {
        auto players = Global<uint8_t>(kPlayerManager);
        return players != nullptr ? ReadAt<uint8_t*>(players, slot) : nullptr;
    }
    uint8_t* LocalUnit() { return PlayerUnit(0x2C); }
    constexpr uintptr_t kCharIdOf = 0x522AF0;        // __thiscall(unit) -> char id: 1..3 Rebecca, 5 and 7 Billy
    using CharIdFn = uint32_t(__thiscall*)(void* unit);
    uint32_t LocalCharId(uint8_t* unit) { return reinterpret_cast<CharIdFn>(kCharIdOf)(unit); }
    // The remote player's puppet (the partner, while the network drives it).
    uint8_t* PuppetUnit() { return enhanced::coop::PuppetDriven() ? PlayerUnit(0x3C) : nullptr; }

    int UnitRoom(const uint8_t* unit)
    {
        auto scene = ReadAt<const uint8_t*>(unit, kUnitScene);
        return scene != nullptr ? ReadAt<int32_t>(scene, kSceneRoom) : -1;
    }

    // The arrange record type of a unit (its chara id), or -1.
    int UnitType(const uint8_t* unit)
    {
        int32_t slot = ReadAt<int32_t>(unit, kUnitArrangeSlot);
        auto arrange = Global<uint8_t>(kArrange);
        if (arrange == nullptr || slot < 0 || slot >= enemy::kArrangeSlots)
            return -1;
        return ReadAt<int32_t>(arrange, sync::kArrangeNodeBase + slot * sync::kNodeSize + 0x0C);
    }
    bool IsEnemyType(int t) { return t >= 0x10 && t <= 0x6F && t != 0x3B; }
    bool IsZombieType(int t) { return (t >= 0x10 && t <= 0x1A) || (t >= 0x50 && t <= 0x6B); }

    // An enemy unit spawned from the arrange table: its net id (room from its scene).
    bool EnemyIdOf(const uint8_t* unit, EnemyNetId& id, int* type = nullptr)
    {
        if (unit == nullptr)
            return false;
        int t = UnitType(unit);
        int room = UnitRoom(unit);
        if (!IsEnemyType(t) || room < 0 || room >= sync::kRoomCount)
            return false;
        id = EnemyNetId::Arranged(static_cast<uint16_t>(room), static_cast<uint16_t>(ReadAt<int32_t>(unit, kUnitArrangeSlot)));
        if (type != nullptr)
            *type = t;
        return true;
    }

    template <class F>
    void ForEachEnemy(int room, F f)
    {
        auto gc = Global<uint8_t>(kGameChara);
        if (gc == nullptr)
            return;
        for (int i = 0; i < 0x5A; i++)
        {
            auto unit = ReadAt<uint8_t*>(gc, 0x2C + i * 0x10);
            EnemyNetId id;
            int type = 0;
            if (unit == nullptr || !EnemyIdOf(unit, id, &type) || (room >= 0 && id.room != room))
                continue;
            f(unit, id, type);
        }
    }

    // The loaded chara resource of (type, id), as 0x51F570 finds it: the map entry's, else the
    // dependency whose type and id match. Null while it isn't there or its model isn't loaded.
    void* FindCharaResource(int type, uint32_t id)
    {
        auto gc = Global<uint8_t>(kGameChara);
        if (gc == nullptr)
            return nullptr;
        void* res = nullptr;
        auto head = ReadAt<const uint8_t*>(gc, kGameCharaResMap);
        auto node = head != nullptr ? ReadAt<const uint8_t*>(head, 4) : nullptr; // the root
        for (int depth = 0; node != nullptr && node != head && node[0xD] == 0 && depth < 64; depth++)
        {
            int32_t k0 = ReadAt<int32_t>(node, 0x10);
            uint32_t k1 = ReadAt<uint32_t>(node, 0x14);
            if (k0 == type && k1 == id)
            {
                res = ReadAt<void*>(node, 0x18);
                break;
            }
            bool less = k0 < type || (k0 == type && k1 < id);
            node = ReadAt<const uint8_t*>(node, less ? 8 : 0);
        }
        if (res == nullptr)
        {
            auto it = ReadAt<void* const*>(gc, kGameCharaResDeps);
            auto end = ReadAt<void* const*>(gc, kGameCharaResDeps + 4);
            for (size_t n = 0; it != nullptr && it != end && n < 256; ++it, n++)
            {
                void* r = *it;
                if (r == nullptr || ReadAt<uint32_t>(r, kResourceId) != id)
                    continue;
                auto vt = ReadAt<const uintptr_t*>(r, 0);
                if (reinterpret_cast<ResourceTypeFn>(vt[kVtResourceType / 4])(r) == type)
                {
                    res = r;
                    break;
                }
            }
        }
        if (res == nullptr)
            return nullptr;
        auto model = ReadAt<const uint8_t*>(res, kResourceModel);
        return model != nullptr && (ReadAt<uint32_t>(model, kResourceLoaded) & 1) != 0 ? res : nullptr;
    }

    // Leech-form Marcus: a child made before its resource was loaded has no model (+0xF0) and no
    // motion banks, so it's never drawn and refuses every motion. That happened on the non-owner
    // (M6e: the body and all 18 pieces, while the 0x44/0x45 resources were loaded). Bind the
    // resource the way sGameChara::create does (vtable +0xB0) once it's loaded.
    uint32_t s_childBinds;
    std::set<const void*> s_bindFailed; // children the bind didn't give a model: not tried again
    void BindMarcusChildren(uint8_t* unit, uint16_t slot)
    {
        auto bind = [&](size_t offset, int type, int index)
        {
            auto child = ReadAt<uint8_t*>(unit, offset);
            if (child == nullptr || ReadAt<void*>(child, kUnitModel) != nullptr || s_bindFailed.count(child) != 0)
                return;
            void* res = FindCharaResource(type, ReadAt<uint32_t>(child, kUnitResourceId));
            if (res == nullptr)
                return;
            auto vt = ReadAt<const uintptr_t*>(child, 0);
            reinterpret_cast<ApplyResourceFn>(vt[kVtApplyResource / 4])(child, res);
            s_childBinds++;
            bool ok = ReadAt<void*>(child, kUnitModel) != nullptr;
            if (!ok)
                s_bindFailed.insert(child);
            enhanced::Log("coop: enemy: marcus slot %u: child 0x%02X #%d had no model; bound its resource (model %s)", slot, type,
                         index, ok ? "set" : "still null");
        };
        bind(kMarcusBody, kMarcusBodyType, 0);
        bind(kMarcusPiece0, kMarcusPieceType, 0);
        for (int i = 0; i < 17; i++)
            bind(kMarcusPieces + i * 0x10, kMarcusPieceType, i + 1);
        bind(kMarcusLeech, kMarcusLeechType, 0);
    }

    uint8_t* FindEnemy(uint16_t room, uint16_t slot)
    {
        uint8_t* found = nullptr;
        ForEachEnemy(room, [&](uint8_t* unit, const EnemyNetId& id, int) { if (id.slot == slot) found = unit; });
        return found;
    }

    float YawOf(const uint8_t* unit)
    {
        return 2.0f * std::atan2(ReadAt<float>(unit, kUnitQuat + 4), ReadAt<float>(unit, kUnitQuat + 12));
    }

    uint8_t CharOfUnit(const void* p)
    {
        if (p == nullptr)
            return enemy::kNoCharacter;
        if (p == LocalUnit())
            return LocalChar();
        if (p == PlayerUnit(0x3C))
            return PeerChar();
        return enemy::kOtherAttacker;
    }

    float Finite(float v) { return std::isfinite(v) ? v : 0.0f; }

    void ReadState(const uint8_t* unit, const EnemyNetId& id, int type, EnemyState& s)
    {
        s = EnemyState{};
        s.id = id;
        s.type = static_cast<uint8_t>(type);
        uint32_t collision = ReadAt<uint32_t>(unit, kUnitCollision);
        s.flags = static_cast<uint8_t>(((collision & 1) ? enemy::kEnemyNoCollision : 0) | ((collision & kCollisionNoPush) ? enemy::kEnemyNoCharaPush : 0));
        uint32_t routine = ReadAt<uint32_t>(unit, kEnemyRoutine);
        s.routine = static_cast<uint8_t>(routine > 4 ? 4 : routine);
        s.sub = static_cast<uint8_t>(ReadAt<uint32_t>(unit, kEnemySub));
        for (int i = 0; i < 3; i++)
            s.pos[i] = Finite(ReadAt<float>(unit, kUnitPos + i * 4));
        s.yaw = Finite(YawOf(unit));
        s.motion0 = ReadAt<uint16_t>(unit, kUnitMotion0);
        s.motion1 = ReadAt<uint16_t>(unit, kUnitMotion1);
        s.frame0 = Finite(ReadAt<float>(unit, kUnitFrame0));
        s.frame1 = Finite(ReadAt<float>(unit, kUnitFrame1));
        if (type == kMarcusType)
        {
            auto body = ReadAt<const uint8_t*>(unit, kMarcusBody);
            s.motion1 = body != nullptr ? ReadAt<uint16_t>(body, kUnitMotion0) : 0xFFFF;
            s.frame1 = body != nullptr ? Finite(ReadAt<float>(body, kUnitFrame0)) : 0.0f;
        }
        s.speed = Finite(ReadAt<float>(unit, kUnitSpeed));
        int32_t hp = ReadAt<int32_t>(unit, kUnitLife);
        s.hp = static_cast<int16_t>(hp < -32768 ? -32768 : hp > 32767 ? 32767 : hp);
        if (IsZombieType(type))
        {
            s.target = CharOfUnit(ReadAt<void*>(unit, kZombieTarget));
            if (s.target == enemy::kOtherAttacker)
                s.target = enemy::kNoCharacter;
            s.variant = ReadAt<uint8_t>(unit, kZombieVariant);
        }
        for (int i = 0; i < 4; i++)
            s.attr[i] = ReadAt<uint32_t>(unit, kEnemyAttr + i * 4);
        s.state = ReadAt<uint32_t>(unit, kEnemyState) & ~enemy::kStateNoCopy;
        s.meshBits[0] = ReadAt<uint32_t>(unit, kUnitMeshBits);
        s.meshBits[1] = ReadAt<uint32_t>(unit, kUnitMeshBits + 4);
        s.arg = ReadAt<uint32_t>(unit, kEnemyArg);
        s.pose = static_cast<uint8_t>(ReadAt<uint32_t>(unit, kEnemyPose));
        s.lastAttacker = CharOfUnit(ReadAt<void*>(unit, kEnemyLastAttacker));
        s.lastWeapon = static_cast<uint16_t>(ReadAt<uint32_t>(unit, kEnemyLastWeapon));
    }

    // Plays the owner's layer-0 motion on a unit: a new motion blends in, the same one is only
    // corrected when its frame is more than 8 frames off.
    void PlayLayer0(uint8_t* unit, uint16_t motion, float frame)
    {
        if (motion == 0xFFFF)
            return;
        if (ReadAt<uint16_t>(unit, kUnitMotion0) != motion)
        {
            if (enhanced::coop::RemoteMotionOk(unit, motion, "enemy puppet"))
                reinterpret_cast<SetMotion0Fn>(kSetMotion0)(unit, motion, 0, 4.0f, frame);
            return;
        }
        float length = ReadAt<float>(unit, kUnitLast0) + 1.0f;
        float d = std::fabs(ReadAt<float>(unit, kUnitFrame0) - frame);
        if (length > 1.0f && d > length * 0.5f)
            d = length - d; // the shorter way round a looping motion
        if (d > 8.0f)
            reinterpret_cast<SetMotion0Fn>(kSetMotion0)(unit, motion, 0, 2.0f, frame);
    }

    // The owner's attr words can force a target by character (a grab or an attack, enemy_target.h).
    // Its unit can be missing here: a resync or mid-game join whose record spawned no Billy (the
    // puppet's arrange node in another room's list, see FixPlayerNodes in sync_glue.cpp) left the
    // guest with Rebecca controlled and no partner, and the zombie's target choice read NULL+0x44 at
    // 0x421D27. Those bits are left out of the written attr, so the class picks the nearer player,
    // until a state is written while the unit is there.
    uint32_t s_targetLeftOut, s_targetLeftOutLogMs;

    void LeaveOutMissingTarget(uint8_t* unit, const EnemyState& s)
    {
        enemy::TargetRule rule;
        if (!enemy::TargetRuleOf(s.type, rule) || (s.attr[rule.word] & rule.forced) == 0)
            return;
        uint8_t* controlled = LocalUnit();
        uint8_t* partner = PlayerUnit(0x3C);
        uint32_t charId = controlled != nullptr ? LocalCharId(controlled) : 0;
        uint32_t attr = s.attr[rule.word];
        uint32_t drop = enemy::ForcedBitsToDrop(rule, attr, charId, controlled != nullptr, partner != nullptr);
        if (drop == 0)
            return;
        WriteAt<uint32_t>(unit, kEnemyAttr + rule.word * 4, attr & ~drop);
        s_targetLeftOut++;
        uint32_t now = NowMs();
        if (s_targetLeftOutLogMs == 0 || now - s_targetLeftOutLogMs >= 2000)
        {
            s_targetLeftOutLogMs = now;
            enhanced::Log("coop: enemy: puppet slot %u (type 0x%02X, routine %u/%u) is forced onto %s by the owner, who has no unit here "
                         "(controlled %s, %s): its target bits 0x%X left out until there is one (%u so far)",
                         s.id.slot, s.type, s.routine, s.sub, (attr & rule.rebecca) ? "Rebecca" : "Billy",
                         controlled == nullptr ? "none" : enemy::IsRebeccaCharId(charId) ? "Rebecca" : "Billy",
                         partner == nullptr ? "no partner" : "a partner", drop, s_targetLeftOut);
        }
    }

    // Writes an owner state into a unit. `takeover`: also the fields only a takeover needs.
    void WriteState(uint8_t* unit, const EnemyState& s, bool takeover)
    {
        for (int i = 0; i < 3; i++)
            WriteAt<float>(unit, kUnitPos + i * 4, s.pos[i]);
        reinterpret_cast<SetYawFn>(kSetYaw)(unit, s.yaw);
        PlayLayer0(unit, s.motion0, s.frame0);
        if (s.type == kMarcusType)
        {
            if (auto body = ReadAt<uint8_t*>(unit, kMarcusBody))
            {
                // Without its model and motion banks (BindMarcusChildren) the body refuses every
                // motion (0x653560 -> 0x73E650, 0x73EC00).
                PlayLayer0(body, s.motion1, s.frame1);
            }
        }
        else if (s.motion1 != 0xFFFF && ReadAt<uint16_t>(unit, kUnitMotion1) != s.motion1 &&
                 enhanced::coop::RemoteMotionOk(unit, s.motion1, "enemy puppet layer 1"))
            reinterpret_cast<SetMotionLayerFn>(kSetMotionLayer)(unit, 1, s.motion1, 0, 4.0f, s.frame1);
        WriteAt<int32_t>(unit, kUnitLife, s.hp);
        // The variant is rolled on each PC at the first spawn (0..2); the puppet keeps the owner's,
        // so the room node saved when this PC leaves matches the owner's (tr08 node 45 was 2 vs 1).
        if (IsZombieType(s.type) && enhanced::coop::game::ValidZombieVariant(s.variant))
            WriteAt<uint8_t>(unit, kZombieVariant, s.variant);
        for (int i = 0; i < 4; i++)
            WriteAt<uint32_t>(unit, kEnemyAttr + i * 4, s.attr[i]);
        LeaveOutMissingTarget(unit, s);
        uint32_t st = ReadAt<uint32_t>(unit, kEnemyState);
        WriteAt<uint32_t>(unit, kEnemyState, (st & enemy::kStateNoCopy) | (s.state & ~enemy::kStateNoCopy));
        WriteAt<uint32_t>(unit, kUnitMeshBits, s.meshBits[0]);
        WriteAt<uint32_t>(unit, kUnitMeshBits + 4, s.meshBits[1]);
        WriteAt<uint32_t>(unit, kEnemyRoutine, s.routine);
        WriteAt<uint32_t>(unit, kEnemySub, s.sub);
        uint32_t collision = ReadAt<uint32_t>(unit, kUnitCollision);
        bool notSolid = (collision & 1) != 0;
        if ((s.flags & enemy::kEnemyNoCollision) && !notSolid)
            reinterpret_cast<BitsFn>(kSetSolidOff)(unit, 1);
        else if (!(s.flags & enemy::kEnemyNoCollision) && notSolid)
            reinterpret_cast<BitsFn>(kSetSolidOn)(unit, 1); // the owner's unit got back up
        // The owner's no-push bit (Marcus's grab): without it the puppet was pushed out of the
        // grabbed character after every write (M12: 8-13 units, the "~8 units off" of M7/M11).
        bool noPush = (collision & kCollisionNoPush) != 0;
        if ((s.flags & enemy::kEnemyNoCharaPush) && !noPush)
            reinterpret_cast<BitsFn>(kSetSolidOff)(unit, kCollisionNoPush);
        else if (!(s.flags & enemy::kEnemyNoCharaPush) && noPush)
            reinterpret_cast<BitsFn>(kSetSolidOn)(unit, kCollisionNoPush);
        float zero[4] = {};
        std::memcpy(unit + kEnemyVelocity, zero, sizeof(zero));
        if (takeover)
        {
            WriteAt<uint32_t>(unit, kEnemyArg, s.arg);
            WriteAt<uint32_t>(unit, kEnemyPose, s.pose);
        }
    }

    // Owner: the piece states, flags and matrices of a leech-form Marcus.
    void ReadLeechPieces(const uint8_t* unit, enemy::LeechPieces& m)
    {
        m.pieces.resize(enemy::kLeechPieces);
        for (size_t i = 0; i < enemy::kLeechPieces; i++)
        {
            auto& p = m.pieces[i];
            p.state = ReadAt<uint32_t>(unit, kMarcusPieceState + i * 4);
            p.flags = ReadAt<uint32_t>(unit, kMarcusPieceFlags + i * 4);
            for (size_t row = 0; row < 4; row++)
                for (size_t k = 0; k < 3; k++)
                    p.m[row * 3 + k] = ReadAt<float>(unit, kMarcusPieceMatrix + i * 0x40 + row * 0x10 + k * 4);
        }
    }

    // Puppet: writes them before its update, so 0x4A8CC0 goes on from the owner's piece states and
    // places, and 0x4AE760 copies the matrices into the pieces. Exact places may still differ (per-
    // piece timers), but the pieces leave the root.
    void WriteLeechPieces(uint8_t* unit, const enemy::LeechPieces& m)
    {
        for (size_t i = 0; i < m.pieces.size() && i < enemy::kLeechPieces; i++)
        {
            const auto& p = m.pieces[i];
            WriteAt<uint32_t>(unit, kMarcusPieceState + i * 4, p.state);
            WriteAt<uint32_t>(unit, kMarcusPieceFlags + i * 4, p.flags);
            for (size_t row = 0; row < 4; row++)
                for (size_t k = 0; k < 3; k++)
                    WriteAt<float>(unit, kMarcusPieceMatrix + i * 0x40 + row * 0x10 + k * 4, p.m[row * 3 + k]);
        }
    }

    // --- Session state ------------------------------------------------------------------------


    std::unique_ptr<enemy::EnemySync> s_es;
    // Received enemy messages waiting for a playable frame (none come in cutscenes and paused menus;
    // a running menu's frames take them in too, M16: SyncOnLiveMenu).
    // Bounded: the oldest unreliable batches go first; past that the connection is dropped.
    net::Inbox s_inbox{4096, 4 * 1024 * 1024};
    enemy::EnemyOutbox s_out;
    enemy::EnemyApply s_apply;
    uint16_t s_localRoom = enemy::kNoRoom, s_peerRoom = enemy::kNoRoom;
    std::set<uint32_t> s_dyingCopied;     // puppets whose death state was copied (their routines run now)
    // The LeechPieces per Marcus slot, played back as far behind as the puppet's EnemyState, on its
    // clock (enemy::DelayedLatest, keyed by the owner's time).
    std::map<uint16_t, enemy::DelayedLatest<enemy::LeechPieces>> s_leech;
    uint32_t s_leechLastSendMs, s_leechSent, s_leechReceived, s_leechApplied;
    // The BossState per boss slot, played back as far behind as the puppet's EnemyState.
    std::map<uint16_t, enemy::DelayedLatest<enemy::BossState>> s_boss;
    uint32_t s_bossLastSendMs, s_bossSent, s_bossReceived, s_bossApplied, s_bossPuppetFrames;
    // The Queen Leech's cosmetic extras (M12): its sub-model motions (vtable +0xC4, the head and
    // tentacle idles) and its spit. Owner: what it chose, per boss slot; puppet: what was applied.
    constexpr int kQlSubLayers = 7; // 0x4C05F0 asserts layer < 7
    struct QlOwnerSync
    {
        uint16_t sub[kQlSubLayers] = {};
        uint8_t seq[kQlSubLayers] = {};
        uint32_t spitSeq = 0;
    };
    struct QlPuppetSync
    {
        uint16_t sub[kQlSubLayers] = {};
        uint32_t spitSeq = 0;
        bool haveSpit = false;
        bool spitPending = false;
    };
    std::map<uint16_t, QlOwnerSync> s_qlOwner;
    std::map<uint16_t, QlPuppetSync> s_qlPuppet;
    bool s_qlPuppetUpdate;  // inside a puppet Queen Leech's update: its own sub-motion choices are swallowed
    bool s_qlPuppetSpit;    // inside our replay of the owner's spit: its globs hit no one here
    uint32_t s_qlSubsSent, s_qlSubsApplied, s_qlSubsSwallowed, s_qlSpitsSent, s_qlSpitsPlayed;
    using UnitUpdateFn = void(__thiscall*)(void* unit);
    using QlSubMotionFn = void(__thiscall*)(void* unit, uint32_t layer, uint32_t motion, uint32_t a3, float interp, uint32_t a5);
    using QlHitTestFn = uint32_t(__thiscall*)(void* unit, void* player, float* pos, float radius);
    bool s_fromNetwork;                   // applying a received hit: the damage hooks let it through
    uint8_t s_lastThinkState = 0xFF, s_lastThinkSub = 0xFF;
    uint32_t s_lastThinkStep;
    char s_status[48] = "";
    uint32_t s_lastLogMs;
    // Statistics.
    uint32_t s_dyingRecopies, s_corpseSnaps; // M13: dying puppets pulled back to the owner's death
    uint32_t s_eventFrames; // M14: event/movie frames that still exchanged states (EnemyOnEventFrame)
    std::map<uint32_t, uint32_t> s_dyingMismatchSince; // dying puppet -> since when its routine differs from the owner's
    std::map<uint32_t, uint32_t> s_motionMismatchSince; // M14: dying puppet -> since when its motion differs from the owner's
    std::set<uint32_t> s_corpseDriven;                  // M14: corpses driven from the owner's state (DyingFix::Settle)
    std::map<uint32_t, uint32_t> s_dyingCopiedAt;       // M14: dying puppet -> when its death was copied
    uint32_t s_corpsesSettled;
    std::set<uint32_t> s_corpseSnapped;               // corpses moved to the owner's once
    uint32_t s_puppetFrames, s_holdFrames, s_dyingCopies, s_hitsDropped, s_hitsToOwner, s_hitsApplied,
        s_playerHitsSent, s_playerHitsApplied, s_shotsSent, s_shotsPlayed, s_ammoBlocked;

    std::map<uintptr_t, EnemyDamageFn> s_damageOrig; // enemy vtable -> its +0x8C

    void Flush()
    {
        for (auto& m : s_out.reliable)
            if (!net::SendReliable(m.type, m.payload.data(), m.payload.size()))
                enhanced::Log("coop: enemy: send 0x%03X (%zu bytes) failed", m.type, m.payload.size());
        for (auto& m : s_out.unreliable)
            net::SendUnreliable(m.type, m.payload.data(), m.payload.size());
        s_out.Clear();
    }

    const char* ModeName(enemy::RoomMode m)
    {
        switch (m)
        {
        case enemy::RoomMode::None: return "-";
        case enemy::RoomMode::Owner: return "me";
        case enemy::RoomMode::Puppet: return "peer";
        case enemy::RoomMode::AwaitingHandoff: return "hand-off";
        }
        return "?";
    }

    enemy::Actor Classify(const uint8_t* unit)
    {
        if (unit == nullptr)
            return enemy::Actor::Other;
        if (unit == LocalUnit())
            return enemy::Actor::LocalPlayer;
        auto puppet = PuppetUnit();
        if (puppet != nullptr && unit == puppet)
            return enemy::Actor::Puppet;
        // A projectile (chara 0x72) is the attacker of its own hits: its shooter is at +0x67B4.
        EnemyNetId id;
        if (!EnemyIdOf(unit, id))
        {
            const uint8_t* shooter = nullptr;
            enhanced::Guarded([&] { shooter = ReadAt<const uint8_t*>(unit, kProjectileShooter); });
            if (shooter != nullptr && shooter == LocalUnit())
                return enemy::Actor::LocalPlayer;
            if (shooter != nullptr && puppet != nullptr && shooter == puppet)
                return enemy::Actor::Puppet;
        }
        return enemy::Actor::Other;
    }

    uint32_t CallEnemyDamage(uint8_t* unit, void* attacker, float* hitPos, void* info)
    {
        auto it = s_damageOrig.find(ReadAt<uintptr_t>(unit, 0));
        if (it == s_damageOrig.end())
            return 0;
        return it->second(unit, attacker, hitPos, info);
    }

    // Owner: a hit the other player's PC sent, applied with our puppet of the shooter as attacker.
    void ApplyEnemyHit(const combat::EnemyHit& h)
    {
        auto unit = FindEnemy(h.target.room, h.target.slot);
        if (unit == nullptr)
        {
            enhanced::Log("coop: enemy: hit on slot %u: no such unit here; dropped", h.target.slot);
            return;
        }
        auto attacker = PlayerUnit(0x3C);
        uint8_t info[0x18] = {};
        WriteAt<int32_t>(info, 0x00, h.level);
        WriteAt<uint32_t>(info, 0x04, h.weapon);
        WriteAt<uint32_t>(info, 0x08, h.extra1);
        WriteAt<uint32_t>(info, 0x0C, h.extra2);
        WriteAt<void*>(info, 0x10, attacker);
        WriteAt<uint8_t>(info, 0x14, h.source == combat::HitSource::Melee ? 1 : 0); // as 0x528F50 builds it
        float pos[4] = {ReadAt<float>(unit, kUnitPos) + h.hitPos[0], ReadAt<float>(unit, kUnitPos + 4) + h.hitPos[1],
                        ReadAt<float>(unit, kUnitPos + 8) + h.hitPos[2], 0.0f};
        int32_t before = ReadAt<int32_t>(unit, kUnitLife);
        s_fromNetwork = true;
        CallEnemyDamage(unit, attacker, pos, info);
        s_fromNetwork = false;
        s_hitsApplied++;
        enhanced::Log("coop: enemy: applied %s's hit #%u on slot %u (weapon %u level %d): hp %d -> %d", h.attacker == 2 ? "Billy" : "Rebecca",
                     h.seq, h.target.slot, h.weapon, h.level, before, ReadAt<int32_t>(unit, kUnitLife));
    }

    // Target's PC: an owned enemy's hit on our player, with our puppet of that enemy as attacker.
    void ApplyPlayerHit(const combat::PlayerHit& h)
    {
        auto local = LocalUnit();
        auto enemyUnit = FindEnemy(h.enemy.room, h.enemy.slot);
        if (local == nullptr || enemyUnit == nullptr)
        {
            enhanced::Log("coop: enemy: player hit from slot %u: %s; dropped", h.enemy.slot, local == nullptr ? "no player" : "no such enemy here");
            return;
        }
        float pos[4] = {h.hitPos[0], h.hitPos[1], h.hitPos[2], h.hitPos[3]};
        int32_t before = ReadAt<int32_t>(local, kUnitLife);
        s_fromNetwork = true;
        reinterpret_cast<PlayerDamageFn>(kPlayerDamage)(local, enemyUnit, pos, h.group, h.index,
                                                        static_cast<uint32_t>(reinterpret_cast<uintptr_t>(enemyUnit)));
        s_fromNetwork = false;
        s_playerHitsApplied++;
        enhanced::Log("coop: enemy: hit #%u from slot %u (type 0x%02X) applied to our player: group %u index %u hp %d -> %d", h.seq,
                     h.enemy.slot, h.enemyType, h.group, h.index, before, ReadAt<int32_t>(local, kUnitLife));
    }

    void ApplyGrab(const combat::GrabEvent& g)
    {
        auto local = LocalUnit();
        if (local == nullptr)
            return;
        reinterpret_cast<GrabPhaseFn>(kGrabPhase)(local, g.phase);
        if (g.damage != 0)
            WriteAt<int32_t>(local, kUnitLife, ReadAt<int32_t>(local, kUnitLife) - g.damage);
        enhanced::Log("coop: enemy: grab #%u from slot %u: phase %u damage %d", g.seq, g.enemy.slot, g.phase, g.damage);
    }

    void PlayShots(const enemy::ShotReplay& r)
    {
        auto puppet = PuppetUnit();
        auto local = LocalUnit();
        if (puppet == nullptr || local == nullptr || UnitRoom(puppet) != UnitRoom(local) || r.shot.room != UnitRoom(local))
            return;
        auto think = ReadAt<uint8_t*>(puppet, kPlayerThink);
        if (think == nullptr)
            return;
        int sub = r.shot.kind == combat::ShotKind::Reload ? 6 : 5;
        WriteAt<uint32_t>(puppet, kPlayerAimDir, r.shot.aimDir);
        for (int i = 0; i < r.count; i++)
            reinterpret_cast<ChangeStateFn>(kChangeState)(think, 1, sub, 0);
        s_shotsPlayed += static_cast<uint32_t>(r.count);
        enhanced::Log("coop: enemy: puppet %s x%d (weapon %u)", sub == 5 ? "fires" : "reloads", r.count, r.shot.weapon);
    }

    void ApplyAll()
    {
        uint32_t now = NowMs();
        for (const auto& t : s_apply.takeovers)
        {
            int n = 0, actions = 0;
            for (const auto& s : t.states)
            {
                auto unit = FindEnemy(t.room, s.id.slot);
                if (unit == nullptr)
                    continue;
                enhanced::Log("coop: enemy: take over slot %u: (%.0f, %.0f) -> (%.0f, %.0f) routine %u/%u hp %d", s.id.slot,
                             ReadAt<float>(unit, kUnitPos), ReadAt<float>(unit, kUnitPos + 8), s.pos[0], s.pos[2], s.routine, s.sub,
                             s.hp);
                WriteState(unit, s, true);
                auto a = enemy::ChooseTakeoverAction(s);
                if (a.setAction)
                {
                    auto vt = ReadAt<void**>(unit, 0);
                    reinterpret_cast<SetActionFn>(vt[kVtSetAction / 4])(unit, a.routine, a.sub, 0, a.arg);
                    actions++;
                }
                n++;
            }
            char code[16];
            enhanced::FormatRoomCode(t.room, code);
            enhanced::Log("coop: enemy: took over %s: %d/%zu units (%s), %d setAction, %zu unacked hits", code, n, t.states.size(),
                         t.fromHandoff ? "from the hand-off" : "from the last batch", actions, t.unackedHits.size());
            for (const auto& h : t.unackedHits)
                ApplyEnemyHit(h);
        }
        for (auto room : s_apply.becamePuppets)
        {
            char code[16];
            enhanced::FormatRoomCode(room, code);
            enhanced::Log("coop: enemy: %s: the other PC runs the enemies now", code);
        }
        for (const auto& h : s_apply.enemyHits)
            ApplyEnemyHit(h);
        for (const auto& h : s_apply.playerHits)
            ApplyPlayerHit(h);
        for (const auto& g : s_apply.grabs)
            ApplyGrab(g);
        for (const auto& d : s_apply.deaths)
            enhanced::Log("coop: enemy: the owner reports slot %u dead (routine %u sub %u)", d.id.slot, d.routine, d.sub);
        for (const auto& r : s_apply.shots)
            PlayShots(r);
        for (auto room : s_apply.rosterChanged)
        {
            std::vector<enemy::LocalEnemy> local;
            ForEachEnemy(room, [&](uint8_t*, const EnemyNetId& id, int type) { local.push_back({id, static_cast<uint8_t>(type)}); });
            auto c = s_es->CompareRoster(local);
            char code[16];
            enhanced::FormatRoomCode(room, code);
            enhanced::Log("coop: enemy: roster of %s: %zu here, missing %zu, extra %zu, type mismatch %zu%s", code, local.size(),
                         c.missingLocally.size(), c.extraLocally.size(), c.typeMismatch.size(), c.Ok() ? " (ok)" : "");
        }
        (void)now;
        s_apply.Clear();
    }

    void Reset(const char* why)
    {
        if (s_es != nullptr)
            enhanced::Log("coop: enemy: sync reset (%s)", why);
        s_es.reset();
        s_inbox.Clear();
        s_out.Clear();
        s_apply.Clear();
        s_localRoom = s_peerRoom = enemy::kNoRoom;
        s_dyingCopied.clear();
        s_dyingMismatchSince.clear();
        s_motionMismatchSince.clear();
        s_corpseDriven.clear();
        s_dyingCopiedAt.clear();
        s_corpseSnapped.clear();
        s_leech.clear();
        s_boss.clear();
        s_qlOwner.clear();
        s_qlPuppet.clear();
        s_qlPuppetUpdate = s_qlPuppetSpit = false;
        s_bindFailed.clear();
        s_lastThinkState = s_lastThinkSub = 0xFF;
        s_status[0] = '\0';
    }

    void Create()
    {
        enemy::EnemySyncConfig cfg;
        cfg.self = IsHost() ? sync::Player::Host : sync::Player::Guest;
        cfg.localCharacter = LocalChar();
        s_es = std::make_unique<enemy::EnemySync>(cfg);
        s_es->SetCollector([](uint16_t room, std::vector<EnemyState>& out)
        {
            ForEachEnemy(room, [&](uint8_t* unit, const EnemyNetId& id, int type)
            {
                EnemyState s;
                ReadState(unit, id, type, s);
                out.push_back(s);
            });
        });
        enhanced::Log("coop: enemy: sync started as %s", IsHost() ? "host" : "guest");
    }

    // The local player's weapon state machine entering (1, 5) / (1, 6): a ShotFired.
    void PollShots()
    {
        auto local = LocalUnit();
        auto think = local != nullptr ? ReadAt<const uint8_t*>(local, kPlayerThink) : nullptr;
        if (think == nullptr)
            return;
        auto state = static_cast<uint8_t>(ReadAt<int32_t>(think, 0x08));
        auto sub = static_cast<uint8_t>(ReadAt<int32_t>(think, 0x0C));
        uint32_t step = ReadAt<uint32_t>(think, 0x10);
        bool entered = state == 1 && (sub == 5 || sub == 6) &&
                       (s_lastThinkState != 1 || s_lastThinkSub != sub || step < s_lastThinkStep);
        s_lastThinkState = state;
        s_lastThinkSub = sub;
        s_lastThinkStep = step;
        if (!entered)
            return;
        combat::ShotFired shot;
        shot.kind = sub == 5 ? combat::ShotKind::Fire : combat::ShotKind::Reload;
        shot.aimDir = static_cast<uint8_t>(ReadAt<uint32_t>(local, kPlayerAimDir));
        int room = UnitRoom(local);
        shot.room = room >= 0 ? static_cast<uint16_t>(room) : enemy::kNoRoom;
        shot.weapon = ReadAt<uint32_t>(local, kPlayerWeapon);
        for (int i = 0; i < 3; i++)
            shot.pos[i] = ReadAt<float>(local, kUnitPos + i * 4);
        shot.yaw = YawOf(local);
        shot.timeMs = NowMs();
        s_es->SendShot(shot, s_out);
        s_shotsSent++;
    }

    void UpdateStatus()
    {
        if (s_es == nullptr)
        {
            s_status[0] = '\0';
            return;
        }
        int n = 0;
        if (s_localRoom != enemy::kNoRoom)
            ForEachEnemy(s_localRoom, [&](uint8_t* unit, const EnemyNetId&, int) { n += ReadAt<int32_t>(unit, kUnitLife) > 0 ? 1 : 0; });
        std::snprintf(s_status, sizeof(s_status), "AI:%s %d", ModeName(s_es->Mode()), n);
    }

    // Owner: the leech pieces of each living leech-form Marcus in our room, while the peer is there
    // too, at the batch rate (~30 Hz).
    void SendLeechPieces(uint32_t now)
    {
        if (!Opt().leechSync || s_localRoom == enemy::kNoRoom || s_peerRoom != s_localRoom ||
            s_es->Mode() != enemy::RoomMode::Owner || now - s_leechLastSendMs < 33)
            return;
        s_leechLastSendMs = now;
        ForEachEnemy(s_localRoom, [&](uint8_t* unit, const EnemyNetId& id, int type)
        {
            if (type != kMarcusType || id.IsChild() || ReadAt<int32_t>(unit, kUnitLife) <= 0)
                return;
            enemy::LeechPieces m;
            m.room = s_localRoom;
            m.slot = id.slot;
            m.ownerMs = static_cast<uint16_t>(now);
            ReadLeechPieces(unit, m);
            enemy::Post(s_out.unreliable, enemy::EnemyMessage::LeechPieces, m);
            s_leechSent++;
        });
    }

    // Owner: the own state words of each living boss in our room (BossState), while the peer is
    // there too, at the batch rate.
    void SendBossState(uint32_t now)
    {
        if (s_localRoom == enemy::kNoRoom || s_peerRoom != s_localRoom || s_es->Mode() != enemy::RoomMode::Owner ||
            now - s_bossLastSendMs < 33)
            return;
        s_bossLastSendMs = now;
        ForEachEnemy(s_localRoom, [&](uint8_t* unit, const EnemyNetId& id, int type)
        {
            if (type != kQueenLeechType || id.IsChild())
                return;
            enemy::BossState m;
            m.room = s_localRoom;
            m.slot = id.slot;
            m.type = static_cast<uint8_t>(type);
            m.ownerMs = static_cast<uint16_t>(now);
            m.words = {ReadAt<uint32_t>(unit, kQlFlags), ReadAt<uint32_t>(unit, kQlMotionIndex),
                       CharOfUnit(ReadAt<void*>(unit, kQlTarget))};
            // words 3..6: the sub-model motions, two per word (QlSubPack); word 7: the spit count.
            const QlOwnerSync& q = s_qlOwner[id.slot];
            for (int w = 0; w < 4; w++)
            {
                uint32_t lo = q.sub[w * 2];
                uint32_t hi = w * 2 + 1 < kQlSubLayers ? q.sub[w * 2 + 1] : 0;
                m.words.push_back(lo | (hi << 16));
            }
            m.words.push_back(q.spitSeq);
            enemy::Post(s_out.unreliable, enemy::EnemyMessage::BossState, m);
            s_bossSent++;
        });
    }

    // The unit of a character on this PC: our player or the partner (the other player's puppet).
    uint8_t* CharUnit(uint32_t c)
    {
        if (c == LocalChar())
            return LocalUnit();
        if (c == PeerChar())
            return PlayerUnit(0x3C);
        return nullptr;
    }

    // Puppet Queen Leech: the owner's own words, before its update. Its sound index (+0x6A48) is
    // set past the events up to the current frame when the motion index changes, as 0x4C56F0 does.
    void WriteQueenLeech(uint8_t* unit, const enemy::BossState& m)
    {
        if (m.words.size() < 3)
            return;
        uint32_t flags = ReadAt<uint32_t>(unit, kQlFlags);
        WriteAt<uint32_t>(unit, kQlFlags, (flags & kQlLocalFlags) | (m.words[0] & ~kQlLocalFlags));
        uint32_t motion = m.words[1];
        if (motion < kQlMotionCount && motion != ReadAt<uint32_t>(unit, kQlMotionIndex))
        {
            WriteAt<uint32_t>(unit, kQlMotionIndex, motion);
            float frame = ReadAt<float>(unit, kUnitFrame0);
            uint32_t base = *reinterpret_cast<const uint32_t*>(kQlSoundStart + motion * 4);
            uint32_t i = 0;
            for (; i < 32; i++)
            {
                float at = *reinterpret_cast<const float*>(kQlSoundTable + (base + i) * 8);
                if (at <= -1.0f || at > frame)
                    break;
            }
            WriteAt<uint32_t>(unit, kQlSoundIndex, i);
        }
        WriteAt<uint8_t*>(unit, kQlTarget, CharUnit(m.words[2]));
    }

    // Puppet Queen Leech, before its update: the owner's sub-model motions (BossState words 3..6, two
    // 16-bit packs a word: seq << 10 | motion) that changed since the last ones applied, and the
    // owner's spit count (word 7): a new spit is replayed after the update.
    void ApplyQueenLeechExtras(uint8_t* unit, uint16_t slot, const enemy::BossState& m)
    {
        if (m.words.size() < 8)
            return; // an M11 peer
        QlPuppetSync& q = s_qlPuppet[slot];
        uint32_t a3 = *reinterpret_cast<const uint32_t*>(kQlSubMotionArg);
        for (int layer = 0; layer < kQlSubLayers; layer++)
        {
            uint32_t w = m.words[3 + layer / 2];
            auto pack = static_cast<uint16_t>(layer % 2 == 0 ? w & 0xFFFF : w >> 16);
            if (pack == 0 || pack == q.sub[layer])
                continue;
            q.sub[layer] = pack;
            reinterpret_cast<QlSubMotionFn>(kQlSubMotion)(unit, static_cast<uint32_t>(layer), pack & 0x3FFu, a3, 5.0f, 0);
            s_qlSubsApplied++;
        }
        uint32_t spit = m.words[7];
        if (q.haveSpit && spit != q.spitSeq)
            q.spitPending = true;
        q.spitSeq = spit;
        q.haveSpit = true;
    }

    // Puppet Queen Leech, after its update: the owner's spit, played by the game's own spit machine
    // (0x4C2D20) with this PC's players lent for the call. A new spit runs its state 1 sub 2 (the
    // mouth effects, SE 0x1D19, four globs aimed at the players); the globs then fly in the machine's
    // last part, which state 0 with an unused sub (7) reaches without deciding anything. Its hit test
    // is off (Hook_QlHitTest), the globs burst on the floor or when their time runs out, and the
    // puppet's own spit words are put back, so its AI decides nothing.
    void ReplayQueenLeechSpit(uint8_t* unit, uint16_t slot)
    {
        auto it = s_qlPuppet.find(slot);
        bool pending = it != s_qlPuppet.end() && it->second.spitPending;
        bool flying = false;
        for (int i = 0; i < 4; i++)
            flying = flying || ReadAt<uint32_t>(unit, kQlGlobs + i * kQlGlobSize) != 0 || ReadAt<uint32_t>(unit, kQlGlobs + i * kQlGlobSize + 4) != 0;
        if (!pending && !flying)
            return;
        uint8_t* billy = CharUnit(enemy::kBilly);
        uint8_t* rebecca = CharUnit(enemy::kRebecca);
        if (billy == nullptr || rebecca == nullptr)
            return; // 0x4C2D20 needs both
        if (pending)
            it->second.spitPending = false;
        uint32_t saved[3] = {ReadAt<uint32_t>(unit, kQlSpitState), ReadAt<uint32_t>(unit, kQlSpitSub), ReadAt<uint32_t>(unit, kQlSpitTimer)};
        WriteAt<uint32_t>(unit, kQlSpitState, pending ? 1u : 0u);
        WriteAt<uint32_t>(unit, kQlSpitSub, pending ? 2u : 7u);
        WriteAt<uint8_t*>(unit, kQlBilly, billy);
        WriteAt<uint8_t*>(unit, kQlRebecca, rebecca);
        s_qlPuppetSpit = true;
        reinterpret_cast<UnitUpdateFn>(kQlSpitMachine)(unit);
        s_qlPuppetSpit = false;
        WriteAt<uint32_t>(unit, kQlBilly, 0);
        WriteAt<uint32_t>(unit, kQlRebecca, 0);
        WriteAt<uint32_t>(unit, kQlSpitState, saved[0]);
        WriteAt<uint32_t>(unit, kQlSpitSub, saved[1]);
        WriteAt<uint32_t>(unit, kQlSpitTimer, saved[2]);
        if (pending)
        {
            s_qlSpitsPlayed++;
            enhanced::Log("coop: enemy: Queen Leech slot %u: the owner spat; played here (no hits: they come as PlayerHit)", slot);
        }
    }

    // --- Hooks ----------------------------------------------------------------------------------

    // The Queen Leech's update (vtable 0xCC3710 +0xA4). A puppet gets the owner's state, and its
    // routine is set to 0 for the call so the update skips its AI (`if routine == 1`); the rest of
    // the update (timers, effects, sounds, motion advance) runs. Its players are kept null, so the
    // spit machine (0x4C2D20) and the effects that need both players stay off: the owner's spit
    // hits come as PlayerHit, and the head's motions as layer 1 of the EnemyState. Its own random
    // sub-model motions are swallowed (Hook_QlSubMotion) and the owner's applied instead, and the
    // owner's spit is replayed after the update without hits (ReplayQueenLeechSpit). M12.
    void __fastcall Hook_QueenLeechUpdate(uint8_t* unit)
    {
        bool puppet = false, owner = false;
        uint32_t routine = 0;
        uint16_t slot = enemy::kNoSlot;
        uint32_t spitBefore[2] = {};
        if (s_es != nullptr && unit != nullptr)
        {
            enhanced::Guarded([&]
            {
                EnemyNetId id;
                int type = 0;
                if (!EnemyIdOf(unit, id, &type) || id.IsChild())
                    return;
                slot = id.slot;
                if (!s_es->IsPuppet(id))
                {
                    owner = true;
                    spitBefore[0] = ReadAt<uint32_t>(unit, kQlSpitState);
                    spitBefore[1] = ReadAt<uint32_t>(unit, kQlSpitSub);
                    return;
                }
                // Read first: a fault below (caught by Guarded) must restore the real routine, not 0.
                routine = ReadAt<uint32_t>(unit, kEnemyRoutine);
                puppet = true;
                EnemyState st;
                auto status = s_es->Sample(id, NowMs(), st);
                if (status == enemy::PuppetStatus::Unknown)
                    s_holdFrames++;
                else
                {
                    WriteState(unit, st, false);
                    auto it = s_boss.find(id.slot);
                    uint32_t age = 0, ownerNow = 0;
                    const enemy::BossState* bs = it != s_boss.end() && s_es->OwnerNow(NowMs(), ownerNow)
                                                     ? it->second.At(ownerNow - s_es->PlaybackDelayMs(), &age)
                                                     : nullptr;
                    if (bs != nullptr && bs->room == id.room && bs->type == kQueenLeechType && age < 1000)
                    {
                        WriteQueenLeech(unit, *bs);
                        ApplyQueenLeechExtras(unit, id.slot, *bs);
                        s_bossApplied++;
                    }
                    s_puppetFrames++;
                    s_bossPuppetFrames++;
                }
                WriteAt<uint32_t>(unit, kQlBilly, 0);
                WriteAt<uint32_t>(unit, kQlRebecca, 0);
                WriteAt<uint32_t>(unit, kEnemyRoutine, 0);
            });
        }
        s_qlPuppetUpdate = puppet;
        reinterpret_cast<UnitUpdateFn>(kQueenLeechUpdate)(unit);
        s_qlPuppetUpdate = false;
        if (puppet)
        {
            WriteAt<uint32_t>(unit, kEnemyRoutine, routine);
            enhanced::Guarded([&] { ReplayQueenLeechSpit(unit, slot); });
        }
        else if (owner)
        {
            // The spit machine's sub 2 of state 1 spawns the globs and steps on to sub 3.
            if (spitBefore[0] == 1 && spitBefore[1] == 2 && ReadAt<uint32_t>(unit, kQlSpitState) == 1 &&
                ReadAt<uint32_t>(unit, kQlSpitSub) == 3)
            {
                s_qlOwner[slot].spitSeq++;
                s_qlSpitsSent++;
            }
        }
    }

    // vtable 0xCC3710 +0xC4 (0x4C05F0, __thiscall(unit, layer < 7, motion, a3, float interp, a5), ret
    // 0x14): a motion on one of the Queen Leech's sub-models (unit +0x6C18 + layer*0x20, through
    // 0x521A50). Its update calls it from random timers (+0x6AAC + layer*0x10: layer 0 every 1..3 s,
    // the others every 1..3 s, each a random motion 0..2), so the head and tentacles moved differently
    // on the two PCs (M10/M11). The owner's choices are recorded and sent in BossState; a puppet's own
    // calls from its update are swallowed and the owner's applied (ApplyQueenLeechExtras).
    void __fastcall Hook_QlSubMotion(uint8_t* unit, void* /*edx*/, uint32_t layer, uint32_t motion, uint32_t a3, float interp, uint32_t a5)
    {
        if (s_qlPuppetUpdate)
        {
            s_qlSubsSwallowed++;
            return;
        }
        if (s_es != nullptr && layer < kQlSubLayers)
        {
            enhanced::Guarded([&]
            {
                EnemyNetId id;
                int type = 0;
                if (!EnemyIdOf(unit, id, &type) || id.IsChild() || type != kQueenLeechType || s_es->IsPuppet(id))
                    return;
                QlOwnerSync& q = s_qlOwner[id.slot];
                q.seq[layer] = static_cast<uint8_t>((q.seq[layer] + 1) & 0x3F);
                if (q.seq[layer] == 0)
                    q.seq[layer] = 1;
                q.sub[layer] = static_cast<uint16_t>((q.seq[layer] << 10) | (motion & 0x3FF));
                s_qlSubsSent++;
            });
        }
        reinterpret_cast<QlSubMotionFn>(kQlSubMotion)(unit, layer, motion, a3, interp, a5);
    }

    // vtable 0xCC3710 +0x100 (0x4C0C80, __thiscall(ql, player, float* pos, float radius) -> hit part or
    // -1, ret 0xC): the spit glob's hit test (0x4C2D20). In our replay of the owner's spit nothing is
    // hit: the owner's globs hit, and those hits come as PlayerHit.
    uint32_t __fastcall Hook_QlHitTest(uint8_t* unit, void* /*edx*/, void* player, float* pos, float radius)
    {
        if (s_qlPuppetSpit)
            return 0xFFFFFFFFu;
        return reinterpret_cast<QlHitTestFn>(kQlHitTest)(unit, player, pos, radius);
    }

    // M12 measurement: where a leech-form Marcus is when its next routine runs, against where the
    // owner's state put it (puppet) or what it was (owner). Logged every 5 s while in the room; it
    // showed the puppet pushed 8-13 units after each write until kEnemyNoCharaPush.
    struct MarcusDiag
    {
        const uint8_t* unit = nullptr;
        float wrote[3] = {};
        float bodyWrote[3] = {};
        bool have = false;
        float maxDrift = 0;
        uint32_t lastLogMs = 0;
    };
    MarcusDiag s_marcusDiag;

    void MarcusDiagLog(const uint8_t* unit, uint16_t slot, bool puppet)
    {
        uint32_t now = NowMs();
        auto& d = s_marcusDiag;
        float pos[3];
        for (int i = 0; i < 3; i++)
            pos[i] = ReadAt<float>(unit, kUnitPos + i * 4);
        auto body = ReadAt<const uint8_t*>(unit, kMarcusBody);
        if (puppet && d.have && d.unit == unit)
        {
            float dx = pos[0] - d.wrote[0], dy = pos[1] - d.wrote[1], dz = pos[2] - d.wrote[2];
            float drift = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (drift > d.maxDrift)
                d.maxDrift = drift;
        }
        if (now - d.lastLogMs < 5000)
            return;
        d.lastLogMs = now;
        auto p0 = ReadAt<const uint8_t*>(unit, kMarcusPiece0);
        enhanced::Log("coop: enemy: marcus %s slot %u at %u ms: pos (%.1f, %.1f, %.1f)%s body (%.1f, %.1f, %.1f) piece0 (%.1f, %.1f, %.1f) "
                     "scene %p; after the last write it moved up to %.1f",
                     puppet ? "puppet" : "owner", slot, now, pos[0], pos[1], pos[2], puppet ? " before this write" : "",
                     body ? ReadAt<float>(body, kUnitPos) : 0.0f, body ? ReadAt<float>(body, kUnitPos + 4) : 0.0f,
                     body ? ReadAt<float>(body, kUnitPos + 8) : 0.0f, p0 ? ReadAt<float>(p0, kUnitPos) : 0.0f,
                     p0 ? ReadAt<float>(p0, kUnitPos + 4) : 0.0f, p0 ? ReadAt<float>(p0, kUnitPos + 8) : 0.0f,
                     ReadAt<const void*>(unit, kUnitScene), d.maxDrift);
        d.maxDrift = 0;
    }

    void MarcusDiagWrote(const uint8_t* unit)
    {
        auto& d = s_marcusDiag;
        d.unit = unit;
        for (int i = 0; i < 3; i++)
            d.wrote[i] = ReadAt<float>(unit, kUnitPos + i * 4);
        d.have = true;
    }

    // Routine thunk r for `unit`: nonzero = skip the AI routine (a puppet).
    int __cdecl PuppetRoutine(uint8_t* unit, int r)
    {
        if (s_es == nullptr || unit == nullptr)
            return 0;
        int skip = 0;
        enhanced::Guarded([&]
        {
            EnemyNetId id;
            int type = 0;
            if (!EnemyIdOf(unit, id, &type))
                return;
            if (!s_es->IsPuppet(id))
            {
                if (type == kMarcusType && !id.IsChild() && r == 1)
                    MarcusDiagLog(unit, id.slot, false);
                return;
            }
            EnemyState st;
            switch (s_es->Sample(id, NowMs(), st))
            {
            case enemy::PuppetStatus::Unknown:
                // No state from the owner yet: hold. The init routine runs (it only picks the
                // posture from the synced pose and leaves routine 0).
                if (r != 0)
                {
                    float zero[4] = {};
                    std::memcpy(unit + kEnemyVelocity, zero, sizeof(zero));
                    s_holdFrames++;
                    skip = 1;
                }
                break;
            case enemy::PuppetStatus::Drive:
                if (s_dyingCopied.erase(id.Key()) != 0)
                {
                    s_dyingMismatchSince.erase(id.Key());
                    s_motionMismatchSince.erase(id.Key());
                    s_corpseDriven.erase(id.Key());
                    s_dyingCopiedAt.erase(id.Key());
                    enhanced::Log("coop: enemy: puppet slot %u is alive again on the owner (hp %d): driven again", id.slot, st.hp);
                }
                if (type == kMarcusType && !id.IsChild())
                    MarcusDiagLog(unit, id.slot, true);
                WriteState(unit, st, false);
                if (type == kMarcusType && !id.IsChild())
                {
                    MarcusDiagWrote(unit);
                    auto it = s_leech.find(id.slot);
                    uint32_t age = 0, ownerNow = 0;
                    const enemy::LeechPieces* lp = it != s_leech.end() && s_es->OwnerNow(NowMs(), ownerNow)
                                                       ? it->second.At(ownerNow - s_es->PlaybackDelayMs(), &age)
                                                       : nullptr;
                    if (lp != nullptr && lp->room == id.room && age < 1000)
                    {
                        WriteLeechPieces(unit, *lp);
                        s_leechApplied++;
                    }
                }
                s_puppetFrames++;
                skip = 1;
                break;
            case enemy::PuppetStatus::Dying:
                // Copy the death state once, then the unit's own death routines play it out.
                if (s_dyingCopied.insert(id.Key()).second)
                {
                    // M14: the owner's newest state if it has moved on from the death message's (a
                    // death copied in tr06 T9's event stayed in routine 2 sub 3 through Movie 8, and
                    // the zombie only fell 1.5 s after it, by the Recopy below, lunging first).
                    EnemyState copy = st, newest;
                    if (s_es->Newest(id, newest) && newest.Dead() && newest.routine != st.routine)
                        copy = newest;
                    WriteState(unit, copy, false);
                    WriteAt<uint32_t>(unit, kEnemyStep, 0);
                    s_dyingCopiedAt[id.Key()] = NowMs();
                    s_dyingCopies++;
                    enhanced::Log("coop: enemy: puppet slot %u dies (routine %u sub %u hp %d%s)", id.slot, copy.routine, copy.sub, copy.hp,
                                 &copy != &st && copy.routine != st.routine ? ", the owner's newest" : "");
                }
                else if (!id.IsChild() && type != kMarcusType)
                {
                    // Its own routines play the death out; they must end where the owner's did.
                    EnemyState newest;
                    bool atRest = false;
                    if (!s_es->Newest(id, newest, &atRest))
                        break;
                    if (s_corpseDriven.count(id.Key()) != 0)
                    {
                        WriteState(unit, newest, false);
                        skip = 1;
                        break;
                    }
                    float pos[3] = {ReadAt<float>(unit, kUnitPos), ReadAt<float>(unit, kUnitPos + 4), ReadAt<float>(unit, kUnitPos + 8)};
                    int32_t hp = ReadAt<int32_t>(unit, kUnitLife);
                    uint32_t routine = ReadAt<uint32_t>(unit, kEnemyRoutine);
                    uint32_t mismatchMs = 0;
                    if (routine != newest.routine && newest.Dead())
                    {
                        // M14: counted from the copy at the latest: the routines don't run in a movie
                        // (tr06's Movie 8 came 10 s after a copy; the zombie fell 1.5 s after it ended).
                        auto copied = s_dyingCopiedAt.find(id.Key());
                        auto since = s_dyingMismatchSince.emplace(id.Key(), copied != s_dyingCopiedAt.end() ? copied->second : NowMs()).first;
                        mismatchMs = NowMs() - since->second;
                    }
                    else
                        s_dyingMismatchSince.erase(id.Key());
                    uint32_t motionMismatchMs = 0;
                    if (newest.Dead() && atRest && newest.motion0 != 0xFFFF && ReadAt<uint16_t>(unit, kUnitMotion0) != newest.motion0)
                    {
                        auto since = s_motionMismatchSince.emplace(id.Key(), NowMs()).first;
                        motionMismatchMs = NowMs() - since->second;
                    }
                    else
                        s_motionMismatchSince.erase(id.Key());
                    switch (enemy::CheckDyingPuppet(newest, atRest, hp, routine, ReadAt<uint32_t>(unit, kEnemySub), pos, mismatchMs,
                                                    motionMismatchMs))
                    {
                    case enemy::DyingFix::Settle:
                        if (s_corpsesSettled++ < 50)
                            enhanced::Log("coop: enemy: puppet slot %u's corpse plays motion 0x%04X (routine %u/%u step %u), the owner's "
                                         "rests in 0x%04X (routine %u/%u): driven from the owner's state from now on",
                                         id.slot, ReadAt<uint16_t>(unit, kUnitMotion0), routine, ReadAt<uint32_t>(unit, kEnemySub),
                                         ReadAt<uint32_t>(unit, kEnemyStep), newest.motion0, newest.routine, newest.sub);
                        s_corpseDriven.insert(id.Key());
                        s_motionMismatchSince.erase(id.Key());
                        WriteState(unit, newest, false);
                        skip = 1;
                        break;
                    case enemy::DyingFix::Recopy:
                        if (s_dyingRecopies++ < 50)
                            enhanced::Log("coop: enemy: puppet slot %u %s here (routine %u sub %u hp %d); the owner's is dead "
                                         "(routine %u sub %u hp %d): its death state again",
                                         id.slot, hp > 0 ? "got back up" : "is still in another routine", routine,
                                         ReadAt<uint32_t>(unit, kEnemySub), hp, newest.routine, newest.sub, newest.hp);
                        WriteState(unit, newest, false);
                        WriteAt<uint32_t>(unit, kEnemyStep, 0);
                        s_dyingMismatchSince.erase(id.Key());
                        // M14: the owner's corpse rests already: keep this one on its state (its own
                        // death routine from step 0 would play the fall again).
                        if (atRest)
                        {
                            s_corpseDriven.insert(id.Key());
                            s_motionMismatchSince.erase(id.Key());
                            skip = 1;
                        }
                        break;
                    case enemy::DyingFix::SnapPosition:
                        // Once per corpse: in game one kept drifting 60-90 units from the owner's
                        // after each move (32 moves in 10 s), which only shows as a jumping corpse.
                        if (!s_corpseSnapped.insert(id.Key()).second)
                            break;
                        if (s_corpseSnaps++ < 50)
                            enhanced::Log("coop: enemy: puppet slot %u's corpse rests at %.0f %.0f %.0f, the owner's at %.0f %.0f %.0f: "
                                         "moved there",
                                         id.slot, pos[0], pos[1], pos[2], newest.pos[0], newest.pos[1], newest.pos[2]);
                        for (int i = 0; i < 3; i++)
                            WriteAt<float>(unit, kUnitPos + i * 4, newest.pos[i]);
                        reinterpret_cast<SetYawFn>(kSetYaw)(unit, newest.yaw);
                        break;
                    case enemy::DyingFix::None:
                        break;
                    }
                }
                break;
            }
        });
        return skip;
    }

    uint32_t __fastcall Hook_EnemyDamage(uint8_t* unit, void* /*edx*/, uint8_t* attacker, float* hitPos, uint8_t* info)
    {
        // HitInfo +0x14 is set by 0x528F50 (a +0x88 hit such as the knife, 0x52EF90) and the enemy
        // still takes it, so it's routed like any other hit (and sent as source Melee).
        if (s_es == nullptr || s_fromNetwork || info == nullptr)
            return CallEnemyDamage(unit, attacker, hitPos, info);
        enemy::HitRoute route = enemy::HitRoute::ApplyLocal;
        enhanced::Guarded([&]
        {
            EnemyNetId id;
            if (!EnemyIdOf(unit, id))
                return;
            enemy::Actor a = Classify(attacker);
            route = s_es->RouteEnemyHit(id, a);
            if (route != enemy::HitRoute::SendToOwner)
            {
                if (route == enemy::HitRoute::Drop)
                    s_hitsDropped++;
                return;
            }
            combat::EnemyHit h;
            h.attacker = LocalChar();
            h.source = ReadAt<uint8_t>(info, 0x14) != 0 ? combat::HitSource::Melee
                       : attacker == LocalUnit()          ? combat::HitSource::Shot
                                                          : combat::HitSource::Projectile;
            h.target = id;
            h.level = ReadAt<int32_t>(info, 0x00);
            h.weapon = ReadAt<uint32_t>(info, 0x04);
            h.extra1 = ReadAt<uint32_t>(info, 0x08);
            h.extra2 = ReadAt<uint32_t>(info, 0x0C);
            for (int i = 0; i < 3; i++)
            {
                h.hitPos[i] = hitPos != nullptr ? hitPos[i] - ReadAt<float>(unit, kUnitPos + i * 4) : 0.0f;
                h.attackerPos[i] = attacker != nullptr ? ReadAt<float>(attacker, kUnitPos + i * 4) : 0.0f;
            }
            h.attackerYaw = attacker != nullptr ? YawOf(attacker) : 0.0f;
            s_es->SendEnemyHit(h, s_out);
            Flush();
            s_hitsToOwner++;
            // The owner decides the damage; the shooter still sees blood where the shot landed
            // (the zombie's +0x8C does the same, 0x4203D6).
            if (hitPos != nullptr)
                reinterpret_cast<BloodFn>(kHitBlood)(unit, hitPos, 0, h.weapon);
            enhanced::Log("coop: enemy: our hit on slot %u (weapon %u level %d) sent to the room owner", id.slot, h.weapon, h.level);
        });
        if (route == enemy::HitRoute::ApplyLocal)
            return CallEnemyDamage(unit, attacker, hitPos, info);
        return 0;
    }

    // Ammo and reloads of the puppet's bag are the other PC's (BagState brings them).
    uint8_t* PuppetBag()
    {
        auto puppet = PuppetUnit();
        auto items = Global<uint8_t>(kItemManager);
        if (puppet == nullptr || items == nullptr)
            return nullptr;
        auto vt = ReadAt<uintptr_t>(puppet, 0);
        int c = vt == kBillyVtMain || vt == kBillyVtDemo ? 1 : 0;
        return items + 0x20 + c * 0x40;
    }

    uint32_t __fastcall Hook_BagUseAmmo(uint8_t* bag, void* /*edx*/, void* unit, uint32_t n)
    {
        if (s_es != nullptr && bag != nullptr && bag == PuppetBag())
        {
            s_ammoBlocked++;
            int32_t eq = ReadAt<int32_t>(bag, 0x3C);
            return eq >= 0 && eq < 6 ? ReadAt<uint16_t>(bag, 0x08 + eq * 8) : 0xFFFF;
        }
        return reinterpret_cast<BagUseAmmoFn>(kBagUseAmmo)(bag, unit, n);
    }

    uint32_t __fastcall Hook_BagReload(uint8_t* bag, void* /*edx*/)
    {
        if (s_es != nullptr && bag != nullptr && bag == PuppetBag())
        {
            s_ammoBlocked++;
            return 1;
        }
        return reinterpret_cast<BagReloadFn>(kBagReload)(bag);
    }

    // The Centurion's (0x3A) update (0x487CE0) calls 0x4861C0 at 0x487F8E, which reads its motion
    // event table 0xD809B8[motion] (20 entries; motion 1 and 2 have events). A puppet's layer-0
    // motion (+0x4A4) can be outside it (0xFFFF until a motion plays: the motion setter behind
    // 0x521AC0 refuses one while the unit has no model, M6e), and the update reads the table there:
    // the Billy PC crashed there at the Centurion's spawn after sh1d T15 (M9, read 0x3E318000 at
    // 0x4862DD). The owner always plays a motion from its routines. Outside the table nothing is read.
    constexpr uintptr_t kCenturionEvents = 0x4861C0, kCenturionEventsCall = 0x487F8E;
    constexpr uint16_t kCenturionMotionCount = 20;
    using UnitFastFn = void(__fastcall*)(void* unit);
    uint32_t s_centurionGuardLogMs;

    void __fastcall Hook_CenturionEvents(uint8_t* unit)
    {
        uint16_t motion = unit != nullptr ? ReadAt<uint16_t>(unit, kUnitMotion0) : 0xFFFF;
        if (motion >= kCenturionMotionCount)
        {
            uint32_t now = NowMs();
            if (now - s_centurionGuardLogMs >= 5000)
            {
                s_centurionGuardLogMs = now;
                enhanced::Log("coop: enemy: Centurion 0x%08X has motion 0x%04X, outside its event table: its motion events skipped this frame",
                    static_cast<unsigned>(reinterpret_cast<uintptr_t>(unit)), motion);
            }
            return;
        }
        reinterpret_cast<UnitFastFn>(kCenturionEvents)(unit);
    }

    // Last-resort guard for the two target choices that read a forced target without a NULL check
    // (enemy_target.h): the zombie's 0x421B20 (__fastcall(unit), called at 0x421019 in its update
    // 0x420F70; +0x6B84 reads target+0x44) and the Plague Crawler's 0x444470 (called at 0x4436B7;
    // asserts on a NULL target). When the forced unit is missing, the choice runs with the forced bits
    // cleared (the nearer player wins) and they are put back after. A puppet's bits are already left
    // out by WriteState, so this only fires for a unit the AI runs.
    struct TargetGuard
    {
        uintptr_t call, choice;
        const char* name;
    };
    constexpr TargetGuard kTargetGuards[] = {
        {0x421019, 0x421B20, "zombie"},
        {0x4436B7, 0x444470, "Plague Crawler"},
    };
    uint32_t s_targetGuarded, s_targetGuardLogged;

    template <size_t I>
    void __fastcall Hook_TargetChoice(uint8_t* unit)
    {
        constexpr TargetGuard g = kTargetGuards[I];
        uint8_t* controlled = PlayerUnit(0x2C);
        uint8_t* partner = PlayerUnit(0x3C);
        int type = unit != nullptr ? UnitType(unit) : -1;
        enemy::TargetRule rule;
        if (unit == nullptr || controlled == nullptr || partner != nullptr || !enemy::TargetRuleOf(type, rule))
        {
            reinterpret_cast<UnitFastFn>(g.choice)(unit);
            return;
        }
        size_t at = kEnemyAttr + rule.word * 4;
        uint32_t attr = ReadAt<uint32_t>(unit, at);
        uint32_t charId = LocalCharId(controlled);
        uint32_t drop = enemy::ForcedBitsToDrop(rule, attr, charId, true, false);
        if (drop == 0)
        {
            reinterpret_cast<UnitFastFn>(g.choice)(unit);
            return;
        }
        s_targetGuarded++;
        if (s_targetGuardLogged < 20)
        {
            s_targetGuardLogged++;
            EnemyNetId id;
            bool known = EnemyIdOf(unit, id);
            enhanced::Log("coop: enemy: %s slot %d (type 0x%02X%s, routine %u/%u) forces %s (attr %u = 0x%08X), who has no unit here "
                         "(controlled char %u, no partner): it chose the nearer player instead (%u so far)",
                         g.name, known ? id.slot : -1, type, known && s_es != nullptr && s_es->IsPuppet(id) ? ", a puppet" : "",
                         ReadAt<uint32_t>(unit, kEnemyRoutine), ReadAt<uint32_t>(unit, kEnemySub),
                         (attr & rule.rebecca) ? "Rebecca" : "Billy", rule.word, attr, charId, s_targetGuarded);
        }
        WriteAt<uint32_t>(unit, at, attr & ~drop);
        reinterpret_cast<UnitFastFn>(g.choice)(unit);
        WriteAt<uint32_t>(unit, at, ReadAt<uint32_t>(unit, at) | drop);
    }

    template <size_t I>
    int PatchTargetGuard()
    {
        const TargetGuard& g = kTargetGuards[I];
        auto p = reinterpret_cast<const uint8_t*>(g.call);
        int32_t rel;
        std::memcpy(&rel, p + 1, 4);
        if (p[0] != 0xE8 || g.call + 5 + rel != g.choice)
        {
            enhanced::Log("coop: enemy: unexpected code at 0x%08X; the %s's target choice not guarded", static_cast<unsigned>(g.call), g.name);
            return 0;
        }
        uint8_t code[5] = {0xE8};
        int32_t newRel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&Hook_TargetChoice<I>) - (g.call + 5));
        std::memcpy(code + 1, &newRel, 4);
        return enhanced::WriteMemory(reinterpret_cast<void*>(g.call), code, 5) ? 1 : 0;
    }

    // Executable memory for the routine thunk trampolines.
    uint8_t* s_arena;
    size_t s_arenaUsed;

    // Patches every `call target` (E8 rel32) in the game's code to `hook`. Returns the count.
    int PatchAllCalls(uintptr_t target, void* hook)
    {
        int n = 0;
        for (uintptr_t p = 0x401000; p + 5 < 0xC50000; p++)
        {
            auto b = reinterpret_cast<const uint8_t*>(p);
            if (b[0] != 0xE8)
                continue;
            int32_t rel;
            std::memcpy(&rel, b + 1, 4);
            if (p + 5 + rel != target)
                continue;
            uint8_t code[5] = {0xE8};
            int32_t newRel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(hook) - (p + 5));
            std::memcpy(code + 1, &newRel, 4);
            if (enhanced::WriteMemory(reinterpret_cast<void*>(p), code, 5))
                n++;
            p += 4;
        }
        return n;
    }
}

namespace enhanced::coop
{
    void InstallEnemyHooks()
    {
        if (!Opt().enemies || !Opt().sync)
            return;
        s_arena = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        if (s_arena == nullptr)
            return;
        int thunks = 0;
        for (int r = 0; r < 5; r++)
        {
            uintptr_t site = kRoutineThunks[r];
            uint32_t disp = 0x104 + r * 4;
            uint8_t expect[8] = {0x8B, 0x01, 0xFF, 0xA0};
            std::memcpy(expect + 4, &disp, 4);
            if (std::memcmp(reinterpret_cast<const void*>(site), expect, 8) != 0)
            {
                Log("coop: enemy: unexpected code at routine thunk 0x%08X; not patched", static_cast<unsigned>(site));
                continue;
            }
            // push ecx; push r; push ecx; call PuppetRoutine; add esp,8; pop ecx; test eax,eax;
            // jnz skip; mov eax,[ecx]; jmp [eax+disp]; skip: ret
            Emitter e(s_arena + s_arenaUsed, 4096 - s_arenaUsed, reinterpret_cast<uintptr_t>(s_arena + s_arenaUsed));
            e.Push(enhanced::x86::Ecx);
            e.PushImm(static_cast<uint32_t>(r));
            e.Push(enhanced::x86::Ecx);
            e.Call(reinterpret_cast<uintptr_t>(&PuppetRoutine));
            e.AddEsp(8);
            e.Pop(enhanced::x86::Ecx);
            e.Test(enhanced::x86::Eax);
            size_t skip = e.JccForward(enhanced::x86::Jnz);
            e.Bytes(expect, 8);
            e.Bind(skip);
            e.Ret();
            if (e.Overflowed())
                continue;
            uintptr_t tramp = e.Start();
            s_arenaUsed += (e.Size() + 15) & ~static_cast<size_t>(15);
            FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(tramp), e.Size());
            uint8_t jump[8];
            enhanced::x86::BranchAt(jump, 8, site, tramp, false);
            thunks += WriteMemory(reinterpret_cast<void*>(site), jump, 8) ? 1 : 0;
        }
        int slots = 0, total = 0;
        for (const auto& d : EnemyDamageSlots())
        {
            total++;
            auto slot = reinterpret_cast<uintptr_t*>(d.vtable + kVtDamage);
            if (*slot != d.damage)
            {
                Log("coop: enemy: vtable 0x%08X +0x8C is 0x%08X, not 0x%08X; not hooked", static_cast<unsigned>(d.vtable),
                    static_cast<unsigned>(*slot), static_cast<unsigned>(d.damage));
                continue;
            }
            s_damageOrig[d.vtable] = reinterpret_cast<EnemyDamageFn>(d.damage);
            void* hook = reinterpret_cast<void*>(&Hook_EnemyDamage);
            slots += WriteMemory(slot, &hook, sizeof(hook)) ? 1 : 0;
        }
        int centurion = 0;
        {
            auto p = reinterpret_cast<const uint8_t*>(kCenturionEventsCall);
            int32_t rel;
            std::memcpy(&rel, p + 1, 4);
            if (p[0] == 0xE8 && kCenturionEventsCall + 5 + rel == kCenturionEvents)
            {
                uint8_t code[5] = {0xE8};
                int32_t newRel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&Hook_CenturionEvents) - (kCenturionEventsCall + 5));
                std::memcpy(code + 1, &newRel, 4);
                centurion = WriteMemory(reinterpret_cast<void*>(kCenturionEventsCall), code, 5) ? 1 : 0;
            }
            else
                Log("coop: enemy: unexpected code at 0x%08X; the Centurion's motion events not guarded", static_cast<unsigned>(kCenturionEventsCall));
        }
        int queenLeech = 0;
        {
            auto slot = reinterpret_cast<uintptr_t*>(kQueenLeechVtable + kVtUpdate);
            if (*slot == kQueenLeechUpdate)
            {
                void* hook = reinterpret_cast<void*>(&Hook_QueenLeechUpdate);
                queenLeech = WriteMemory(slot, &hook, sizeof(hook)) ? 1 : 0;
                auto sub = reinterpret_cast<uintptr_t*>(kQueenLeechVtable + kVtSubMotion);
                auto hit = reinterpret_cast<uintptr_t*>(kQueenLeechVtable + kVtHitTest);
                if (*sub == kQlSubMotion && *hit == kQlHitTest)
                {
                    void* h1 = reinterpret_cast<void*>(&Hook_QlSubMotion);
                    void* h2 = reinterpret_cast<void*>(&Hook_QlHitTest);
                    queenLeech += (WriteMemory(sub, &h1, sizeof(h1)) ? 1 : 0) + (WriteMemory(hit, &h2, sizeof(h2)) ? 1 : 0);
                }
            }
            else
                Log("coop: enemy: vtable 0x%08X +0xA4 is 0x%08X, not 0x%08X; the Queen Leech isn't puppeted", static_cast<unsigned>(kQueenLeechVtable),
                    static_cast<unsigned>(*slot), static_cast<unsigned>(kQueenLeechUpdate));
        }
        int target = PatchTargetGuard<0>() + PatchTargetGuard<1>();
        int ammo = PatchAllCalls(kBagUseAmmo, reinterpret_cast<void*>(&Hook_BagUseAmmo));
        int reload = PatchAllCalls(kBagReload, reinterpret_cast<void*>(&Hook_BagReload));
        Log("coop: enemy: routine thunks hooked %d/5, damage slots %d/%d, ammo call sites %d, reload call sites %d, Centurion motion events %d/1, "
            "Queen Leech update, sub-motions and spit hit test %d/3, target guards %d/2",
            thunks, slots, total, ammo, reload, centurion, queenLeech, target);
    }

    bool EnemyQueueMessage(uint16_t type, const std::vector<uint8_t>& payload)
    {
        if (!enemy::IsEnemyMessage(type))
            return false;
        if (Opt().enemies)
            QueueBounded(s_inbox, type,
                         !enemy::IsBatchMessage(type) && type != static_cast<uint16_t>(enemy::EnemyMessage::LeechPieces) &&
                             type != static_cast<uint16_t>(enemy::EnemyMessage::BossState),
                         payload, "enemy");
        return true;
    }

    void EnemyReset(const char* why)
    {
        if (s_es != nullptr && net::GetState() != net::State::Connected)
        {
            // Every puppet of the local room is ours again.
            s_es->OnDisconnect(NowMs(), s_apply);
            ApplyAll();
        }
        Reset(why);
    }

    // The enemy messages received so far: states, deaths, rosters (into s_es; what they change on
    // units waits in s_apply for ApplyAll), Leech pieces and the Queen Leech's state.
    void PopInbox(uint32_t now)
    {
        net::Message m;
        while (s_inbox.Pop(1, m))
        {
            if (m.type == static_cast<uint16_t>(enemy::EnemyMessage::LeechPieces))
            {
                enemy::LeechPieces lp;
                if (!enemy::Decode(m.payload, lp))
                    Log("coop: enemy: message 0x%03X (%zu bytes) malformed", m.type, m.payload.size());
                else if (Opt().leechSync)
                {
                    uint32_t ownerNow = 0;
                    if (s_es->OwnerNow(now, ownerNow))
                    {
                        uint16_t slot = lp.slot;
                        uint32_t at = enemy::ExpandOwnerStamp(lp.ownerMs, ownerNow);
                        s_leech[slot].Push(std::move(lp), at);
                    }
                    s_leechReceived++;
                }
                continue;
            }
            if (m.type == static_cast<uint16_t>(enemy::EnemyMessage::BossState))
            {
                enemy::BossState bs;
                if (!enemy::Decode(m.payload, bs))
                    Log("coop: enemy: message 0x%03X (%zu bytes) malformed", m.type, m.payload.size());
                else
                {
                    uint32_t ownerNow = 0;
                    if (s_es->OwnerNow(now, ownerNow))
                    {
                        uint16_t slot = bs.slot;
                        uint32_t at = enemy::ExpandOwnerStamp(bs.ownerMs, ownerNow);
                        s_boss[slot].Push(std::move(bs), at);
                    }
                    s_bossReceived++;
                }
                continue;
            }
            if (!s_es->OnMessage(m.type, m.payload, now, s_apply, s_out))
                Log("coop: enemy: message 0x%03X (%zu bytes) malformed", m.type, m.payload.size());
        }
    }

    int s_selfSpectateOffFrames, s_peerSpectateOffFrames; // playable frames each player hasn't spectated

    // Playable frames, while the shared state is synced (after SyncOnPlayable's own step).
    void EnemyOnPlayable(uint16_t localRoom)
    {
        if (!Opt().enemies)
            return;
        Guarded([&]
        {
            if (s_es == nullptr)
                Create();
            uint32_t now = NowMs();
            // A spectator's PC gives a shared room's AI to the player who plays in it (M10). The order
            // against the room changes matters (M10 review): a player who starts spectating also moves
            // into the watched room, so the flag goes first (or the room would go to it for a frame and
            // be handed back); one who stops goes back to its own room, so the room goes first, and the
            // flag waits until it has been off for kSpectateEndFrames playable frames (the unit swap back
            // takes a frame, and the peer's state can show the old room once more). Otherwise the
            // player still playing hands its enemies over, waits for a hand-off that never comes, and
            // the other PC can later take them over from that stale hand-off.
            constexpr int kSpectateEndFrames = 10;
            bool selfSpectating = StorySpectating(), peerSpectating = RemotePlayerSpectating();
            s_selfSpectateOffFrames = selfSpectating ? 0 : std::min(s_selfSpectateOffFrames + 1, kSpectateEndFrames);
            s_peerSpectateOffFrames = peerSpectating ? 0 : std::min(s_peerSpectateOffFrames + 1, kSpectateEndFrames);
            auto applySpectating = [&](bool starting)
            {
                bool self = starting ? selfSpectating : s_selfSpectateOffFrames < kSpectateEndFrames;
                bool peer = starting ? peerSpectating : s_peerSpectateOffFrames < kSpectateEndFrames;
                // Starting: only turn flags on. Ending: only turn them off (once the wait is over).
                bool selfNew = starting ? (s_es->Spectating(s_es->Self()) || self) : (s_es->Spectating(s_es->Self()) && self);
                bool peerNew = starting ? (s_es->Spectating(s_es->Peer()) || peer) : (s_es->Spectating(s_es->Peer()) && peer);
                if (selfNew == s_es->Spectating(s_es->Self()) && peerNew == s_es->Spectating(s_es->Peer()))
                    return;
                enemy::RoomMode before = s_es->Mode();
                s_es->SetSpectating(s_es->Self(), selfNew, now, s_out, s_apply);
                s_es->SetSpectating(s_es->Peer(), peerNew, now, s_out, s_apply);
                if (s_es->Mode() != before)
                    Log("coop: enemy: %s spectates, %s plays: the shared room's AI %s", selfNew ? "this player" : peerNew ? "the other player" : "nobody",
                        selfNew ? "the other player" : "this player", ModeName(s_es->Mode()));
            };
            applySpectating(true);
            if (localRoom != s_localRoom)
            {
                s_localRoom = localRoom;
                s_dyingCopied.clear();
        s_dyingMismatchSince.clear();
        s_motionMismatchSince.clear();
        s_corpseDriven.clear();
        s_dyingCopiedAt.clear();
        s_corpseSnapped.clear();
                s_bindFailed.clear();
                s_es->SetRoom(s_es->Self(), localRoom, now, s_out, s_apply);
            }
            int peer = RemotePlayerRoom();
            uint16_t peerRoom = peer >= 0 && peer < sync::kRoomCount ? static_cast<uint16_t>(peer) : enemy::kNoRoom;
            if (peerRoom != s_peerRoom)
            {
                s_peerRoom = peerRoom;
                s_es->SetRoom(s_es->Peer(), peerRoom, now, s_out, s_apply);
            }
            applySpectating(false);
            PopInbox(now);
            s_es->Update(now, s_out, s_apply);
            ApplyAll();
            if (s_localRoom != enemy::kNoRoom)
                ForEachEnemy(s_localRoom, [](uint8_t* unit, const EnemyNetId& id, int type)
                {
                    if (type == kMarcusType)
                        BindMarcusChildren(unit, id.slot);
                });
            SendLeechPieces(now);
            SendBossState(now);
            PollShots();
            Flush();
            UpdateStatus();
            if (now - s_lastLogMs >= 5000 && Opt().netLog)
            {
                s_lastLogMs = now;
                const auto& st = s_es->Stats();
                Log("coop: enemy: AI %s | batches sent %u received %u stale %u | puppet frames %u hold %u dying %u (again %u, corpses moved %u) | "
                    "settled %u | hits to owner %u applied %u dropped %u | player hits sent %u applied %u | shots sent %u played %u ammo blocked %u | "
                    "takeovers %u (timeouts %u) hand-offs %u | event frames %u",
                    ModeName(s_es->Mode()), st.batchesSent, st.statesReceived, st.statesStale, s_puppetFrames, s_holdFrames,
                    s_dyingCopies, s_dyingRecopies, s_corpseSnaps, s_corpsesSettled, s_hitsToOwner, s_hitsApplied, s_hitsDropped, s_playerHitsSent, s_playerHitsApplied, s_shotsSent,
                    s_shotsPlayed, s_ammoBlocked, st.takeovers, st.takeoverTimeouts, st.handoffsSent, s_eventFrames);
                if (s_leechSent + s_leechReceived != 0)
                    Log("coop: enemy: leech pieces sent %u received %u applied %u", s_leechSent, s_leechReceived, s_leechApplied);
                if (s_bossSent + s_bossReceived + s_bossPuppetFrames != 0)
                    Log("coop: enemy: boss state sent %u received %u applied %u, Queen Leech puppet frames %u; sub-motions sent %u applied %u "
                        "swallowed %u, spits sent %u played %u",
                        s_bossSent, s_bossReceived, s_bossApplied, s_bossPuppetFrames, s_qlSubsSent, s_qlSubsApplied, s_qlSubsSwallowed,
                        s_qlSpitsSent, s_qlSpitsPlayed);
            }
        });
    }

    // M14 (bug 2): frames of an event or a movie in the local room, which have no EnemyOnPlayable.
    // A kill can start a trigger in its own frame: tr06 T10 (the train's first zombies) fires with the
    // last zombie's death, and its EventProcWait 30 (0x585820) waits until the room's first three
    // arranged units are no longer alive (0x521A00). Before M14 the owner's batches stopped with the
    // playable phase, so the last death never reached the other PC: its zombie stood frozen with 1 HP,
    // the replayed T10 waited for ever and Movie 8 never played there. Now the owner still sends its
    // states and deaths and the other PC still takes them in (the puppets' routines run in events and
    // play the death out). The rest (take-overs, hits, rosters' checks) waits for the playable frame.
    void EnemyOnEventFrame(int roomPhase, uint16_t localRoom)
    {
        if (!Opt().enemies || s_es == nullptr)
            return;
        if (!enemy::ExchangeOnEventFrame(roomPhase, localRoom, s_localRoom))
            return;
        Guarded([&]
        {
            uint32_t now = NowMs();
            PopInbox(now);
            s_es->Update(now, s_out, s_apply);
            Flush();
            s_eventFrames++;
        });
    }

    // EventProc 30 (0x585820) asks the n-th (0..2) enemy arrange node of a room (0x40FE40: types
    // 0x10..0x6F but 0x3B), its unit (0x51FED0) and whether that unit is alive (0x521A00).
    constexpr uintptr_t kArrangeEnemyNode = 0x40FE40; // __thiscall(sArrange*, room, n) -> node or -1
    constexpr uintptr_t kCharaOfNode = 0x51FED0;      // __thiscall(sGameChara*, node) -> unit or null
    constexpr uintptr_t kUnitAlive = 0x521A00;        // __fastcall(unit) -> bool
    using ArrangeEnemyNodeFn = int(__thiscall*)(void*, uint32_t, int);
    using CharaOfNodeFn = uint8_t*(__thiscall*)(void*, int);
    using UnitAliveFn = uint8_t(__fastcall*)(uint8_t*);

    int EnemyEventProcDead(uint16_t room)
    {
        if (s_es == nullptr || room == enemy::kNoRoom || room != s_localRoom)
            return -1;
        int result = -1;
        Guarded([&]
        {
            auto arrange = Global<void>(kArrange);
            auto gc = Global<void>(kGameChara);
            if (arrange == nullptr || gc == nullptr)
                return;
            bool anyPuppet = false, allDead = true;
            for (int i = 0; i < 3; i++)
            {
                int node = reinterpret_cast<ArrangeEnemyNodeFn>(kArrangeEnemyNode)(arrange, room, i);
                if (node < 0)
                    continue;
                uint8_t* unit = reinterpret_cast<CharaOfNodeFn>(kCharaOfNode)(gc, node);
                EnemyNetId id;
                if (unit == nullptr || !EnemyIdOf(unit, id))
                    continue;
                EnemyState st;
                bool alive;
                if (s_es->IsPuppet(id) && s_es->Newest(id, st))
                {
                    anyPuppet = true;
                    alive = !st.Dead();
                }
                else
                    alive = reinterpret_cast<UnitAliveFn>(kUnitAlive)(unit) != 0;
                if (alive)
                    allDead = false;
            }
            if (anyPuppet)
                result = allDead ? 1 : 0;
        });
        return result;
    }

    // Player damage (+0x88) before the puppet rules: -1 = let the game (or the next rule) decide,
    // otherwise the value to return. An owned enemy's hit on the puppet goes to its PC; a hit on our
    // player by an enemy the other PC runs is dropped (it comes as PlayerHit).
    int EnemyPlayerDamage(void* unit, void* attacker, float* hitPos, uint32_t group, uint32_t index)
    {
        if (s_es == nullptr || s_fromNetwork)
            return -1;
        int result = -1;
        Guarded([&]
        {
            EnemyNetId id;
            int type = 0;
            if (!EnemyIdOf(static_cast<const uint8_t*>(attacker), id, &type))
                return;
            auto u = static_cast<uint8_t*>(unit);
            enemy::Actor target = u == LocalUnit() ? enemy::Actor::LocalPlayer
                                  : (PuppetUnit() != nullptr && u == PuppetUnit()) ? enemy::Actor::Puppet
                                                                                   : enemy::Actor::Other;
            auto route = s_es->RoutePlayerHit(id, target);
            if (route == enemy::HitRoute::ApplyLocal)
                return;
            result = 0;
            if (route != enemy::HitRoute::SendToTarget)
                return;
            combat::PlayerHit h;
            h.target = PeerChar();
            h.enemyType = static_cast<uint8_t>(type);
            h.enemy = id;
            for (int i = 0; i < 4; i++)
                h.hitPos[i] = hitPos != nullptr ? hitPos[i] : 0.0f;
            h.group = group;
            h.index = index;
            auto a = static_cast<const uint8_t*>(attacker);
            for (int i = 0; i < 3; i++)
                h.enemyPos[i] = ReadAt<float>(a, kUnitPos + i * 4);
            h.enemyYaw = YawOf(a);
            s_es->SendPlayerHit(h, s_out);
            Flush();
            s_playerHitsSent++;
            // The hit also runs on the puppet, so the enemy's attack goes on as in the game (a grab
            // only proceeds when +0x88 accepts it); the puppet keeps the remote HP. The grab phases
            // and the life the enemy takes during the grab go out from DrivePuppet (EnemyPuppetGrab).
            // Its own damage/grab state must not run, though: the puppet's motions come from the
            // remote player, and pl_damage.inl read a null pointer (0x4FD370 from 0x513570) when
            // the zombie let go of a puppet that was parked. So the think state goes back at once.
            int32_t hp = ReadAt<int32_t>(u, kUnitLife);
            auto think = ReadAt<uint8_t*>(u, kPlayerThink);
            int32_t st[3] = {};
            if (think != nullptr)
                for (int i = 0; i < 3; i++)
                    st[i] = ReadAt<int32_t>(think, 0x08 + i * 4);
            s_fromNetwork = true;
            result = static_cast<int>(reinterpret_cast<PlayerDamageFn>(kPlayerDamage)(
                u, attacker, hitPos, group, index, static_cast<uint32_t>(reinterpret_cast<uintptr_t>(attacker))));
            s_fromNetwork = false;
            WriteAt<int32_t>(u, kUnitLife, hp);
            if (think != nullptr && (ReadAt<int32_t>(think, 0x08) != st[0] || ReadAt<int32_t>(think, 0x0C) != st[1]))
                reinterpret_cast<ChangeStateFn>(kChangeState)(think, st[0], st[1], st[2]);
            Log("coop: enemy: slot %u (type 0x%02X) hit the remote player (group %u index %u, puppet result %d): sent to its PC", id.slot,
                type, group, index, result);
        });
        return result;
    }

    // Owner: our enemy changed the puppet's grab phase (+0x69CC) or took life from it.
    void EnemyPuppetGrab(void* enemyUnit, uint32_t phase, int damage)
    {
        if (s_es == nullptr)
            return;
        Guarded([&]
        {
            EnemyNetId id;
            int type = 0;
            if (!EnemyIdOf(static_cast<const uint8_t*>(enemyUnit), id, &type) || !s_es->RunsAi(id.room))
                return;
            combat::GrabEvent g;
            g.target = PeerChar();
            g.enemyType = static_cast<uint8_t>(type);
            g.enemy = id;
            g.phase = phase;
            g.damage = static_cast<int16_t>(damage);
            s_es->SendGrab(g, s_out);
            Flush();
            Log("coop: enemy: slot %u grab phase %u damage %d on the remote player: sent", id.slot, phase, damage);
        });
    }

    // A door or warp starts: we leave the local room now. If we ran its AI with the other player
    // in it, the hand-off goes out at once (its units are still loaded), not at the first playable
    // frame of the next room, which can be after the new owner's 1 s wait.
    void EnemyOnLocalLeave()
    {
        if (s_es == nullptr || s_localRoom == enemy::kNoRoom)
            return;
        Guarded([&]
        {
            uint32_t now = NowMs();
            s_localRoom = enemy::kNoRoom;
            s_dyingCopied.clear();
        s_dyingMismatchSince.clear();
        s_motionMismatchSince.clear();
        s_corpseDriven.clear();
        s_dyingCopiedAt.clear();
        s_corpseSnapped.clear();
            s_es->SetRoom(s_es->Self(), enemy::kNoRoom, now, s_out, s_apply);
            ApplyAll();
            Flush();
        });
    }

    const char* EnemyStatus() { return s_status; }

    size_t EnemyInboxCount() { return s_inbox.Count(); }

    // Test (bot CoopTest 8, M16): the nearest live enemy of this room hits a player through the player's
    // damage entry (vtable +0x88, so the co-op routing runs as for a real attack): the other player's
    // puppet (the hit goes to that player's PC as PlayerHit when this PC runs the AI) or our own player.
    // group/index pick the hit (pl_damage.inl's table 0xD8D6F8: group 0 index 0 is the zombie's bite,
    // damage type 6; group 3 index 0 a plain hit, type 1).
    void EnemyDebugHit(bool ownPlayer, int group, int index)
    {
        Guarded([&]
        {
            auto target = ownPlayer ? LocalUnit() : PlayerUnit(0x3C);
            if (target == nullptr)
            {
                Log("coop: enemy: test hit: no %s", ownPlayer ? "player" : "partner");
                return;
            }
            uint8_t* best = nullptr;
            float bestD = 0;
            ForEachEnemy(UnitRoom(target), [&](uint8_t* unit, const EnemyNetId&, int)
            {
                if (ReadAt<int32_t>(unit, kUnitLife) <= 0)
                    return;
                float dx = ReadAt<float>(unit, kUnitPos) - ReadAt<float>(target, kUnitPos);
                float dz = ReadAt<float>(unit, kUnitPos + 8) - ReadAt<float>(target, kUnitPos + 8);
                float d = dx * dx + dz * dz;
                if (best == nullptr || d < bestD)
                {
                    best = unit;
                    bestD = d;
                }
            });
            if (best == nullptr)
            {
                Log("coop: enemy: test hit: no live enemy in the room");
                return;
            }
            float pos[4] = {ReadAt<float>(target, kUnitPos), ReadAt<float>(target, kUnitPos + 4) + 150.0f, ReadAt<float>(target, kUnitPos + 8), 0};
            auto vt = ReadAt<void**>(target, 0);
            uint32_t r = reinterpret_cast<PlayerDamageFn>(vt[0x88 / 4])(target, best, pos, static_cast<uint32_t>(group), static_cast<uint32_t>(index),
                                                                     static_cast<uint32_t>(reinterpret_cast<uintptr_t>(best)));
            Log("coop: enemy: test hit: enemy at %.0f units hits %s (group %d index %d): result %u", std::sqrt(bestD),
                ownPlayer ? "our player" : "the partner", group, index, r);
        });
    }

    void EnemyHealth(char* out, size_t size)
    {
        std::snprintf(out, size, "enemy inbox %zu (drops %u/%u) dying %zu leech %zu boss %zu ql %zu/%zu bindFailed %zu",
                      s_inbox.Count(), static_cast<unsigned>(s_inbox.Stats().droppedUnreliable),
                      static_cast<unsigned>(s_inbox.Stats().overflows), s_dyingCopied.size(), s_leech.size(), s_boss.size(),
                      s_qlOwner.size(), s_qlPuppet.size(), s_bindFailed.size());
    }
}
