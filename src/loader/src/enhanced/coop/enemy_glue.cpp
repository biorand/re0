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

#include "../coop/clock.h"
#include "../coop/coop.h"
#include "../coop/enemy_fall.h"
#include "../coop/enemy_sync.h"
#include "../coop/enemy_target.h"
#include "../coop/shot_replay.h"
#include "../coop/transport.h"
#include "../guard.h"
#include "../hook.h"
#include "../loader.h"
#include "../log.h"
#include "../x86emit.h"
#include "game/arrange/sArrange.h"
#include "game/chara/enemy/uEnemy10.h"
#include "game/chara/enemy/uEnemy2a.h"
#include "game/chara/enemy/uEnemy2c.h"
#include "game/chara/enemy/uEnemy2f.h"
#include "game/chara/enemy/uEnemy30.h"
#include "game/chara/enemy/uEnemy31.h"
#include "game/chara/enemy/uEnemy34.h"
#include "game/chara/enemy/uEnemy35.h"
#include "game/chara/enemy/uEnemy37.h"
#include "game/chara/enemy/uEnemy39.h"
#include "game/chara/enemy/uEnemy3c.h"
#include "game/chara/enemy/uEnemy3a.h"
#include "game/chara/enemy/uEnemy43.h"
#include "game/chara/enemy/uEnemy46.h"
#include "game/chara/enemy/uEnemy47.h"
#include "game/chara/enemy/uLeechBase.h"
#include "game/chara/player/sPlayer.h"
#include "game/chara/sGameChara.h"
#include "game/item/sItem.h"
#include "mt/sMain.h"

#include <cmath>
#include <intrin.h>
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


    // Unit fields: game::chara::uCharaBase, uEnemyBase and the uEnemy* classes.
    constexpr uint32_t kCollisionNoPush = 0x8;       // +0x16EC bit 3: no push with the characters (Marcus's grab)
    // Marcus's leech form (uEnemy43): the visible body is a child unit (type 0x44, made in the
    // start 0x4B05B0). Its motions are set by the parent's routines only (e.g. 0x4A0ABD: motion 0x24
    // on the body while the parent keeps its own), and the update 0x4B0C40 just advances them. A
    // puppet skips the routines, so the body stood in its bind pose. The parent never uses layer 1
    // (it clears it with 0x521B00(1, 0xFFFF)), so the body's layer 0 travels in motion1 / frame1.
    // Its 18 leech pieces (0x45) are placed by 0x4A8CC0 (in the update, after the routine) from a
    // per-piece state machine whose states only routine code sets (LeechPieces in enemy_format.h).
    constexpr int kMarcusType = 0x43;
    constexpr int kSpiderType = 0x34;
    constexpr int kSmallBatType = 0x35;
    constexpr int kEliminatorType = 0x39;
    constexpr int kMarcusBodyType = 0x44, kMarcusPieceType = 0x45, kMarcusLeechType = 0x41;
    // A chara's model and motion banks come from its chara resource: sGameChara::create (0x51FA40)
    // binds it through 0x51F570, which calls uCharaBase::setCharaResource (vtable +0xB0, 0x5291A0).
    // That takes the resource's model and motion lists only once they are loaded, and nothing binds
    // them again later. Marcus's children (0x41/0x44/0x45) are dependencies of the 0x43 resource, so
    // they are in sGameChara's dependency vector, not its map.
    // The Queen Leech (uEnemy47): its update runs its AI itself, not through the five routine
    // thunks, so a puppet's AI is skipped by hooking the update. Its HP never goes below 1 (the
    // damage entry 0x4C17B0 clamps it; with flags 0x40 hits only add to +0x6A5C), and pl18 T2's
    // EventProcWait 23 (0x583ED0) waits for HP < 2. Its spit machine returns at once while the
    // players, which only the AI fills (0x4C1540), are null. Co-op M10 and M12.
    constexpr int kQueenLeechType = 0x47;
    constexpr uintptr_t kQueenLeechVtable = 0xCC3710, kQueenLeechOnUpdate = 0x4C21E0; // hooked: uEnemy47::onUpdate
    constexpr size_t kVtOnUpdate = 0xA4;
    constexpr uintptr_t kQlAnimSetSub = 0x4C05F0, kQlCheckObjAtari = 0x4C0C80; // hooked: uEnemy47::animSetSub, checkObjAtari
    constexpr size_t kVtAnimSetSub = 0xC4, kVtCheckObjAtari = 0x100;
    constexpr uint32_t kQlLocalFlags = 0x1 | 0x10 | 0x200; // mBossFlags: a pending motion; bits the update works out
    constexpr uint32_t kQlMotionCount = ::game::chara::uEnemy47::kMotionCount;
    constexpr size_t kProjectileShooter = 0x67B4;    // chara 0x72 (getShooter 0x533900): no class for it yet

    // Functions.
    constexpr uintptr_t kUseBulletNum = 0x4DB9C0;      // hooked: cBaggage::UseBulletNum
    constexpr uintptr_t kReloadBullet = 0x4DB6B0;       // hooked: cBaggage::ReloadBullet
    constexpr size_t kVtOnHit2 = 0x8C;               // __thiscall(unit, attacker, vec4* hitPos, HitInfo*), ret 0xC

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

    using HitInfo = ::game::chara::uEnemyBase::HitInfo;
    using EnemyDamageFn = uint32_t(__thiscall*)(void* unit, void* attacker, float* hitPos, HitInfo* info);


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

    // Typed views of the units this file holds as raw pointers (game/).
    ::game::chara::uCharaBase* Chara(void* p) { return static_cast<::game::chara::uCharaBase*>(p); }
    const ::game::chara::uCharaBase* Chara(const void* p) { return static_cast<const ::game::chara::uCharaBase*>(p); }
    ::game::chara::uEnemyBase* Enemy(void* p) { return static_cast<::game::chara::uEnemyBase*>(p); }
    const ::game::chara::uEnemyBase* Enemy(const void* p) { return static_cast<const ::game::chara::uEnemyBase*>(p); }
    ::game::chara::uEnemy10* Zombie(void* p) { return static_cast<::game::chara::uEnemy10*>(p); }
    const ::game::chara::uEnemy10* Zombie(const void* p) { return static_cast<const ::game::chara::uEnemy10*>(p); }
    ::game::chara::uEnemy34* Spider(void* p) { return static_cast<::game::chara::uEnemy34*>(p); }
    const ::game::chara::uEnemy34* Spider(const void* p) { return static_cast<const ::game::chara::uEnemy34*>(p); }
    ::game::chara::uEnemy2c* Crawler(void* p) { return static_cast<::game::chara::uEnemy2c*>(p); }
    ::game::chara::uEnemy43* Marcus(void* p) { return static_cast<::game::chara::uEnemy43*>(p); }
    const ::game::chara::uEnemy43* Marcus(const void* p) { return static_cast<const ::game::chara::uEnemy43*>(p); }
    ::game::chara::uEnemy47* QueenLeech(void* p) { return static_cast<::game::chara::uEnemy47*>(p); }

    const enhanced::coop::GameOptions& Opt() { return enhanced::coop::GetConfig().game; }
    bool IsHost() { return enhanced::coop::GetConfig().role == net::Role::Host; }
    uint8_t LocalChar() { return Opt().character == enhanced::coop::PlayerCharacter::Billy ? enemy::kBilly : enemy::kRebecca; }
    uint8_t PeerChar() { return LocalChar() == enemy::kBilly ? enemy::kRebecca : enemy::kBilly; }

    // The co-op clock (clock.h): from the first reading in this process, not the PC's uptime.
    uint32_t NowMs() { return enhanced::coop::CoopClockMs(); }

    // A player as this file's raw unit pointers (enemy units are still raw here).
    uint8_t* PlayerUnit(bool controlled)
    {
        auto players = ::game::chara::sPlayer::m_instance;
        auto unit = players == nullptr ? nullptr : controlled ? players->mpControlled : players->mpPartner;
        return reinterpret_cast<uint8_t*>(unit);
    }
    ::game::chara::uPlayerBase* Player(void* unit) { return static_cast<::game::chara::uPlayerBase*>(unit); }
    uint8_t* LocalUnit() { return PlayerUnit(true); }
    uint32_t LocalCharId(uint8_t* unit) { return Chara(unit)->getCharaID(); }
    // The remote player's puppet (the partner, while the network drives it).
    uint8_t* PuppetUnit() { return enhanced::coop::PuppetDriven() ? PlayerUnit(false) : nullptr; }

    int UnitRoom(const uint8_t* unit)
    {
        auto scene = Chara(unit)->mpScene;
        return scene != nullptr ? scene->mRoom : -1;
    }

    // The arrange record type of a unit (its chara id), or -1.
    int UnitType(const uint8_t* unit)
    {
        int32_t slot = Chara(unit)->mArrangeSlot;
        auto arrange = ::game::arrange::sArrange::m_instance;
        if (arrange == nullptr || slot < 0 || slot >= enemy::kArrangeSlots)
            return -1;
        return arrange->mNodes[slot].mType;
    }
    bool IsEnemyType(int t) { return t >= 0x10 && t <= 0x6F && t != 0x3B; }
    bool IsZombieType(int t) { return (t >= 0x10 && t <= 0x1A) || (t >= 0x50 && t <= 0x6B); }

    // An enemy unit spawned from the arrange table: its net id (room from its scene).
    bool ArrangedIdOf(const uint8_t* unit, EnemyNetId& id, int* type)
    {
        if (unit == nullptr)
            return false;
        int t = UnitType(unit);
        int room = UnitRoom(unit);
        if (!IsEnemyType(t) || room < 0 || room >= sync::kRoomCount)
            return false;
        id = EnemyNetId::Arranged(static_cast<uint16_t>(room), static_cast<uint16_t>(Chara(unit)->mArrangeSlot));
        if (type != nullptr)
            *type = t;
        return true;
    }

    // The children this PC syncs, by their parent's array (net id: parent slot, child type, array index):
    // * the Infected Bat's eight small bats, made at its init on both PCs (asleep) and woken by its routines, which
    //   only the owner runs; on the other PC they stayed asleep, so the owner's bats were never seen there and their
    //   hits on the other player were dropped;
    // * Marcus's five leeches (0x41, uEnemy43::mLeeches): leech 0 made at his init, 1..4 thrown as he collapses (a hit
    //   that empties his leech armour +0x6AB4 makes his pieces fly; routine 1 sub 12). The other PC's Marcus made its own
    //   from the synced piece flags (seconds later, own AI, own places), so each PC ran a different set and their hits
    //   on the other player were dropped.
    // (Marcus's 0x44/0x45 have LeechPieces; the Centurion's 0x3B is a player-type unit, uEnemy3bRebecca, not an enemy.)
    template <class F>
    void ForEachChild(const uint8_t* parent, int parentType, F f)
    {
        namespace c = ::game::chara;
        if (parentType == c::uEnemy3c::kType)
        {
            auto gb = reinterpret_cast<const c::uEnemy3c*>(parent);
            for (int i = 0; i < c::uEnemy3c::kBatCount; i++)
                if (gb->mpBats[i] != nullptr)
                    f(reinterpret_cast<uint8_t*>(gb->mpBats[i]), c::uEnemy3c::kBatType, static_cast<uint8_t>(i));
        }
        else if (parentType == kMarcusType)
        {
            auto m = reinterpret_cast<const c::uEnemy43*>(parent);
            for (int i = 0; i < c::uEnemy43::kLeechCount; i++)
                if (m->mLeeches[i].mpUnit != nullptr)
                    f(reinterpret_cast<uint8_t*>(m->mLeeches[i].mpUnit), c::uEnemy43::kLeechType, static_cast<uint8_t>(i));
        }
    }

    bool IsChildVtable(uintptr_t vt) { return vt == ::game::chara::uEnemy35::kVtable || vt == ::game::chara::uEnemy43::kLeechVtable; }

    // An enemy unit's net id: arranged, or a child of an arranged parent in the same room (ForEachChild).
    bool EnemyIdOf(const uint8_t* unit, EnemyNetId& id, int* type = nullptr)
    {
        if (ArrangedIdOf(unit, id, type))
            return true;
        if (unit == nullptr || Chara(unit)->mArrangeSlot >= 0 || !IsChildVtable(*reinterpret_cast<const uintptr_t*>(unit)))
            return false;
        auto gc = ::game::chara::sGameChara::m_instance;
        int room = UnitRoom(unit);
        if (gc == nullptr || room < 0 || room >= sync::kRoomCount)
            return false;
        bool found = false;
        for (const auto& e : gc->mUnits)
        {
            auto parent = reinterpret_cast<const uint8_t*>(e.mpUnit);
            EnemyNetId pid;
            int ptype = 0;
            if (found || parent == nullptr || !ArrangedIdOf(parent, pid, &ptype) || pid.room != room)
                continue;
            ForEachChild(parent, ptype, [&](const uint8_t* child, int ctype, uint8_t index)
            {
                if (child != unit || found)
                    return;
                found = true;
                id = EnemyNetId::Child(pid.room, pid.slot, static_cast<uint8_t>(ctype), index);
                if (type != nullptr)
                    *type = ctype;
            });
        }
        return found;
    }

    template <class F>
    void ForEachEnemy(int room, F f)
    {
        auto gc = ::game::chara::sGameChara::m_instance;
        if (gc == nullptr)
            return;
        for (const auto& e : gc->mUnits)
        {
            auto unit = reinterpret_cast<uint8_t*>(e.mpUnit);
            EnemyNetId id;
            int type = 0;
            if (unit == nullptr || !ArrangedIdOf(unit, id, &type) || (room >= 0 && id.room != room))
                continue;
            f(unit, id, type);
            ForEachChild(unit, type, [&](uint8_t* child, int ctype, uint8_t index)
            {
                if (UnitRoom(child) == id.room)
                    f(child, EnemyNetId::Child(id.room, id.slot, static_cast<uint8_t>(ctype), index), ctype);
            });
        }
    }

    // The loaded chara resource of (type, id), as 0x51F570 finds it: the map entry's, else the
    // dependency whose type and id match. Null while it isn't there or its model isn't loaded.
    ::game::chara::cCharaResource* FindCharaResource(int type, uint32_t id)
    {
        auto gc = ::game::chara::sGameChara::m_instance;
        if (gc == nullptr)
            return nullptr;
        ::game::chara::cCharaResource* res = nullptr;
        auto head = gc->mpResourceMap;
        auto node = head != nullptr ? head->mpParent : nullptr; // the root
        for (int depth = 0; node != nullptr && node != head && node->mIsNil == 0 && depth < 64; depth++)
        {
            int32_t k0 = node->mType;
            uint32_t k1 = node->mId;
            if (k0 == type && k1 == id)
            {
                res = node->mpResource;
                break;
            }
            bool less = k0 < type || (k0 == type && k1 < id);
            node = less ? node->mpRight : node->mpLeft;
        }
        if (res == nullptr)
        {
            auto it = gc->mpResourceDeps[0];
            auto end = gc->mpResourceDeps[1];
            for (size_t n = 0; it != nullptr && it != end && n < 256; ++it, n++)
            {
                auto r = *it;
                if (r == nullptr || r->mId != id)
                    continue;
                if (r->getCharaID() == type)
                {
                    res = r;
                    break;
                }
            }
        }
        if (res == nullptr)
            return nullptr;
        auto model = res->mpModel;
        return model != nullptr && (model->mState & 1) != 0 ? res : nullptr;
    }

    // Leech-form Marcus: a child made before its resource was loaded has no model (+0xF0) and no
    // motion banks, so it's never drawn and refuses every motion. That happened on the non-owner
    // (M6e: the body and all 18 pieces, while the 0x44/0x45 resources were loaded). Bind the
    // resource the way sGameChara::create does (vtable +0xB0) once it's loaded.
    uint32_t s_childBinds;
    std::set<const void*> s_bindFailed; // children the bind didn't give a model: not tried again
    void BindMarcusChildren(uint8_t* unit, uint16_t slot)
    {
        auto marcus = Marcus(unit);
        auto bind = [&](::game::chara::uCharaBase* child, int type, int index)
        {
            if (child == nullptr || child->mpModel != nullptr || s_bindFailed.count(child) != 0)
                return;
            auto res = FindCharaResource(type, child->mResourceId);
            if (res == nullptr)
                return;
            child->setCharaResource(res);
            s_childBinds++;
            bool ok = child->mpModel != nullptr;
            if (!ok)
                s_bindFailed.insert(child);
            enhanced::Log("coop: enemy: marcus slot %u: child 0x%02X #%d had no model; bound its resource (model %s)", slot, type,
                         index, ok ? "set" : "still null");
        };
        bind(marcus->mpBody, kMarcusBodyType, 0);
        bind(marcus->mpPiece0, kMarcusPieceType, 0);
        for (int i = 0; i < ::game::chara::uEnemy43::kPieceCount - 1; i++)
            bind(marcus->mPieces[i].mpUnit, kMarcusPieceType, i + 1);
        for (int i = 0; i < ::game::chara::uEnemy43::kLeechCount; i++)
            bind(marcus->mLeeches[i].mpUnit, kMarcusLeechType, i);
    }

    // "345", or "345 child 0x35 #3" for a child, for the log.
    struct IdText
    {
        char s[32];
        explicit IdText(const EnemyNetId& id)
        {
            if (id.IsChild())
                std::snprintf(s, sizeof(s), "%u child 0x%02X #%u", id.slot, id.childType, id.childIndex);
            else
                std::snprintf(s, sizeof(s), "%u", id.slot);
        }
    };

    // An arranged enemy by its slot (not its children).
    uint8_t* FindEnemy(uint16_t room, uint16_t slot)
    {
        uint8_t* found = nullptr;
        ForEachEnemy(room, [&](uint8_t* unit, const EnemyNetId& id, int) { if (id.slot == slot && !id.IsChild()) found = unit; });
        return found;
    }

    // An enemy or a child by its net id.
    uint8_t* FindEnemyId(const EnemyNetId& want)
    {
        uint8_t* found = nullptr;
        ForEachEnemy(want.room, [&](uint8_t* unit, const EnemyNetId& id, int) { if (id.Key() == want.Key()) found = unit; });
        return found;
    }

    float YawOf(const uint8_t* unit)
    {
        return 2.0f * std::atan2(Chara(unit)->mQuat[1], Chara(unit)->mQuat[3]);
    }

    uint8_t CharOfUnit(const void* p)
    {
        if (p == nullptr)
            return enemy::kNoCharacter;
        if (p == LocalUnit())
            return LocalChar();
        if (p == PlayerUnit(false))
            return PeerChar();
        return enemy::kOtherAttacker;
    }

    float Finite(float v) { return std::isfinite(v) ? v : 0.0f; }

    void ReadState(const uint8_t* unit, const EnemyNetId& id, int type, EnemyState& s)
    {
        s = EnemyState{};
        s.id = id;
        s.type = static_cast<uint8_t>(type);
        uint32_t collision = Chara(unit)->mCollision;
        s.flags = static_cast<uint8_t>(((collision & 1) ? enemy::kEnemyNoCollision : 0) | ((collision & kCollisionNoPush) ? enemy::kEnemyNoCharaPush : 0));
        uint32_t routine = Enemy(unit)->mRoutine;
        s.routine = static_cast<uint8_t>(routine > 4 ? 4 : routine);
        s.sub = static_cast<uint8_t>(Enemy(unit)->mSub);
        for (int i = 0; i < 3; i++)
            s.pos[i] = Finite(Chara(unit)->mPos[i]);
        s.yaw = Finite(YawOf(unit));
        float quat[4];
        for (int i = 0; i < 4; i++)
            quat[i] = Chara(unit)->mQuat[i];
        enemy::PackRotation(quat, s.rot);
        s.motion0 = Chara(unit)->mMotion0;
        s.motion1 = Chara(unit)->mMotion1;
        s.frame0 = Finite(Chara(unit)->mFrame0);
        s.frame1 = Finite(Chara(unit)->mFrame1);
        if (type == kMarcusType)
        {
            auto body = reinterpret_cast<const uint8_t*>(Marcus(unit)->mpBody);
            s.motion1 = body != nullptr ? Chara(body)->mMotion0 : 0xFFFF;
            s.frame1 = body != nullptr ? Finite(Chara(body)->mFrame0) : 0.0f;
        }
        else if (type == ::game::chara::uEnemy3a::kType)
        {
            // The Centurion never uses layer 1: it carries its captive Rebecca's layer 0 (only its routines set it).
            auto rebecca = static_cast<const ::game::chara::uEnemy3a*>(Chara(unit))->mpRebecca;
            s.motion1 = rebecca != nullptr ? rebecca->mMotion0 : 0xFFFF;
            s.frame1 = rebecca != nullptr ? Finite(rebecca->mFrame0) : 0.0f;
        }
        s.speed = Finite(Chara(unit)->mSpeed);
        int32_t hp = Chara(unit)->mLife;
        s.hp = static_cast<int16_t>(hp < -32768 ? -32768 : hp > 32767 ? 32767 : hp);
        if (IsZombieType(type))
        {
            s.target = CharOfUnit(Zombie(unit)->mpTarget);
            if (s.target == enemy::kOtherAttacker)
                s.target = enemy::kNoCharacter;
            s.variant = Zombie(unit)->mVariant;
        }
        else if (type == kSpiderType)
        {
            int32_t surface = Spider(unit)->mSurface;
            s.variant = static_cast<uint8_t>(surface >= 0 && surface <= 2 ? surface : 0xFF);
        }
        else if (type == kMarcusLeechType)
            s.variant = enemy::LeechVariant(Enemy(unit)->mActFlg, Chara(unit)->mModelHide);
        for (int i = 0; i < 4; i++)
            s.attr[i] = Enemy(unit)->mAttr[i];
        s.state = Enemy(unit)->mState & ~enemy::kStateNoCopy;
        s.meshBits[0] = Chara(unit)->mMeshBits[0];
        s.meshBits[1] = Chara(unit)->mMeshBits[1];
        s.arg = Enemy(unit)->mArg;
        s.pose = static_cast<uint8_t>(Enemy(unit)->mPose);
        s.lastAttacker = CharOfUnit(Enemy(unit)->mpLastAttacker);
        s.lastWeapon = static_cast<uint16_t>(Enemy(unit)->mLastWeapon);
    }

    // Plays the owner's layer-0 motion on a unit: a new motion blends in, the same one is only
    // corrected when its frame is more than 8 frames off.
    void PlayLayer0(uint8_t* unit, uint16_t motion, float frame)
    {
        if (motion == 0xFFFF)
            return;
        if (Chara(unit)->mMotion0 != motion)
        {
            if (enhanced::coop::RemoteMotionOk(reinterpret_cast<::game::chara::uCharaBase*>(unit), motion, "enemy puppet"))
                Chara(unit)->animSet(motion, 0, 4.0f, frame);
            return;
        }
        float length = Chara(unit)->mLastFrame0 + 1.0f;
        float d = std::fabs(Chara(unit)->mFrame0 - frame);
        if (length > 1.0f && d > length * 0.5f)
            d = length - d; // the shorter way round a looping motion
        if (d > 8.0f)
            Chara(unit)->animSet(motion, 0, 2.0f, frame);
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
        uint8_t* partner = PlayerUnit(false);
        uint32_t charId = controlled != nullptr ? LocalCharId(controlled) : 0;
        uint32_t attr = s.attr[rule.word];
        uint32_t drop = enemy::ForcedBitsToDrop(rule, attr, charId, controlled != nullptr, partner != nullptr);
        if (drop == 0)
            return;
        Enemy(unit)->mAttr[rule.word] = attr & ~drop;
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

    // The owner's rotation (enemy::PuppetRotation; 0x719F20, which setYaw calls, writes only these).
    void WriteRotation(uint8_t* unit, const EnemyState& s)
    {
        float q[4];
        enemy::PuppetRotation(s.rot, s.yaw, q);
        for (int i = 0; i < 4; i++)
            Chara(unit)->mQuat[i] = q[i];
    }

    // Diagnostics of the speed write in WriteState: each time a puppet's motion speed wasn't the owner's
    // (before the fix the puppet kept it: frozen motions at 0). Logged once per unit and speed, 200 at most.
    uint32_t s_speedWrites, s_speedLogged;
    std::set<uint64_t> s_speedSeen;
    void NoteSpeedChange(uint8_t* unit, const EnemyState& s, bool takeover)
    {
        s_speedWrites++;
        uint32_t bits;
        std::memcpy(&bits, &s.speed, sizeof(bits));
        uint64_t key = (static_cast<uint64_t>(s.id.Key()) << 32) ^ bits;
        if (s_speedLogged >= 200 || !s_speedSeen.insert(key).second)
            return;
        s_speedLogged++;
        char room[16];
        enhanced::FormatRoomCode(s.id.room, room);
        enhanced::Log("coop: enemy: %s slot %u (type 0x%02X, routine %u/%u, motion 0x%04X) in %s: the owner's motion speed %.2f (was %.2f here)",
                     takeover ? "taken-over" : "puppet", s.id.slot, s.type, s.routine, s.sub, s.motion0, room, s.speed, Chara(unit)->mSpeed);
    }

    // Writes an owner state into a unit. `takeover`: also the fields only a takeover needs.
    void WriteState(uint8_t* unit, const EnemyState& s, bool takeover)
    {
        for (int i = 0; i < 3; i++)
            Chara(unit)->mPos[i] = s.pos[i];
        WriteRotation(unit, s);
        PlayLayer0(unit, s.motion0, s.frame0);
        if (s.type == kMarcusType)
        {
            if (auto body = reinterpret_cast<uint8_t*>(Marcus(unit)->mpBody))
            {
                // Without its model and motion banks (BindMarcusChildren) the body refuses every
                // motion (0x653560 -> 0x73E650, 0x73EC00).
                PlayLayer0(body, s.motion1, s.frame1);
            }
        }
        else if (s.type == ::game::chara::uEnemy3a::kType)
        {
            // Its captive Rebecca (0x3B, made on each PC, hung from its joint): a puppet's routines don't run, so she
            // stood in one pose on the other PC while the owner's struggled in its grip (split 5).
            if (auto rebecca = reinterpret_cast<uint8_t*>(static_cast<::game::chara::uEnemy3a*>(Chara(unit))->mpRebecca))
                PlayLayer0(rebecca, s.motion1, s.frame1);
        }
        else if (s.motion1 != 0xFFFF && Chara(unit)->mMotion1 != s.motion1 &&
                 enhanced::coop::RemoteMotionOk(reinterpret_cast<::game::chara::uCharaBase*>(unit), s.motion1, "enemy puppet layer 1"))
            Chara(unit)->animSetType(1, s.motion1, 0, 4.0f, s.frame1);
        // The owner's motion speed: an AI holds a pose with speed 0 and plays on with 1 from its routines, which a
        // puppet doesn't run. tr10's second dog waits behind the window in routine 3 at speed 0 and its routine
        // sets 1 for the jump: the puppet kept 0, so its motions stood still and only moved by PlayLayer0's
        // 8-frame corrections, about 7 times a second, for the rest of its life (Dec 2026, the guest's dogs).
        if (Chara(unit)->mSpeed != s.speed && enhanced::coop::game::ValidMotionSpeed(s.speed))
        {
            NoteSpeedChange(unit, s, takeover);
            Chara(unit)->animSetSpeed(s.speed);
        }
        Chara(unit)->mLife = s.hp;
        // The variant is rolled on each PC at the first spawn (0..2); the puppet keeps the owner's,
        // so the room node saved when this PC leaves matches the owner's (tr08 node 45 was 2 vs 1).
        if (IsZombieType(s.type) && enhanced::coop::game::ValidZombieVariant(s.variant))
            Zombie(unit)->mVariant = s.variant;
        // A spider's routine-1 subs are per surface (uEnemy34::mSurface): its hit moves the owner's to
        // another surface, which the puppet (hit only on the owner) kept. The owner's death state then
        // ran sub 17 of the ceiling's table, which led to a sub past its end and a call to 0x44A00000
        // (dm00, Dec 2026).
        if (s.type == kSpiderType && enhanced::coop::game::ValidSpiderSurface(s.variant))
            Spider(unit)->mSurface = s.variant;
        // Marcus's leech: parked in him (his update keeps it on him and his next throw picks it) and hidden by him,
        // as on the owner (LeechVariant).
        if (s.type == kMarcusLeechType)
        {
            Enemy(unit)->mActFlg = enemy::LeechActFlg(s.variant);
            bool hidden = (Chara(unit)->mModelHide & enemy::kLeechHideBit) != 0;
            if (hidden != enemy::LeechHidden(s.variant))
                Chara(unit)->setModelVisible(1, !enemy::LeechHidden(s.variant));
        }
        for (int i = 0; i < 4; i++)
            Enemy(unit)->mAttr[i] = s.attr[i];
        LeaveOutMissingTarget(unit, s);
        // The killer on this PC (enemy_target.h): the death report counts the kill for the player who
        // made it, on that player's PC only.
        uint8_t* killer = nullptr;
        switch (enemy::AttackerOnThisPc(s.lastAttacker, LocalChar()))
        {
        case enemy::AttackerUnit::Local: killer = LocalUnit(); break;
        case enemy::AttackerUnit::Partner: killer = PlayerUnit(false); break;
        case enemy::AttackerUnit::None: break;
        }
        Enemy(unit)->mpLastAttacker = reinterpret_cast<::game::chara::uCharaBase*>(killer);
        Enemy(unit)->mLastWeapon = s.lastWeapon;
        // A Plague Crawler's own routines face the attacker of its last hit (enemy::KeepsHitBy), which only a hit
        // on this PC sets: the owner's killer here, else a player of ours (never left NULL or stale).
        if (enemy::KeepsHitBy(s.type))
        {
            auto pick = enemy::HitByOnThisPc(enemy::AttackerOnThisPc(s.lastAttacker, LocalChar()), LocalUnit() != nullptr,
                                             PlayerUnit(false) != nullptr);
            if (pick != enemy::AttackerUnit::None)
                Crawler(unit)->mpHitBy = reinterpret_cast<::game::chara::uCharaBase*>(
                    pick == enemy::AttackerUnit::Local ? LocalUnit() : PlayerUnit(false));
        }
        uint32_t st = Enemy(unit)->mState;
        Enemy(unit)->mState = (st & enemy::kStateNoCopy) | (s.state & ~enemy::kStateNoCopy);
        Chara(unit)->mMeshBits[0] = s.meshBits[0];
        Chara(unit)->mMeshBits[1] = s.meshBits[1];
        Enemy(unit)->mRoutine = s.routine;
        Enemy(unit)->mSub = s.sub;
        uint32_t collision = Chara(unit)->mCollision;
        bool notSolid = (collision & 1) != 0;
        if ((s.flags & enemy::kEnemyNoCollision) && !notSolid)
            Chara(unit)->onCommonFlag(1);
        else if (!(s.flags & enemy::kEnemyNoCollision) && notSolid)
            Chara(unit)->offCommonFlag(1); // the owner's unit got back up
        // The owner's no-push bit (Marcus's grab): without it the puppet was pushed out of the
        // grabbed character after every write (M12: 8-13 units, the "~8 units off" of M7/M11).
        bool noPush = (collision & kCollisionNoPush) != 0;
        if ((s.flags & enemy::kEnemyNoCharaPush) && !noPush)
            Chara(unit)->onCommonFlag(kCollisionNoPush);
        else if (!(s.flags & enemy::kEnemyNoCharaPush) && noPush)
            Chara(unit)->offCommonFlag(kCollisionNoPush);
        float zero[4] = {};
        std::memcpy(Enemy(unit)->mVelocity, zero, sizeof(zero));
        if (takeover)
        {
            Enemy(unit)->mArg = s.arg;
            Enemy(unit)->mPose = s.pose;
        }
    }

    // A corpse put where the owner's lies, as it lies: its state, and its resting motion at the owner's frame with no
    // blend (WriteState blends a new motion in over 4 frames, which shows as a corpse that moves).
    void PlaceCorpse(uint8_t* unit, const EnemyState& s)
    {
        uint16_t before = Chara(unit)->mMotion0;
        WriteState(unit, s, false);
        if (s.motion0 != 0xFFFF && before != s.motion0 && Chara(unit)->mMotion0 == s.motion0)
            Chara(unit)->animSet(s.motion0, 0, 0.0f, s.frame0);
    }

    // Owner: the piece states, flags and matrices of a leech-form Marcus.
    void ReadLeechPieces(const uint8_t* unit, enemy::LeechPieces& m)
    {
        m.pieces.resize(enemy::kLeechPieces);
        for (size_t i = 0; i < enemy::kLeechPieces; i++)
        {
            auto& p = m.pieces[i];
            p.state = Marcus(unit)->mPieceState[i];
            p.flags = Marcus(unit)->mPieceFlags[i];
            for (size_t row = 0; row < 4; row++)
                for (size_t k = 0; k < 3; k++)
                    p.m[row * 3 + k] = Marcus(unit)->mPieceMatrix[i][row][k];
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
            Marcus(unit)->mPieceState[i] = p.state;
            Marcus(unit)->mPieceFlags[i] = p.flags;
            for (size_t row = 0; row < 4; row++)
                for (size_t k = 0; k < 3; k++)
                    Marcus(unit)->mPieceMatrix[i][row][k] = p.m[row * 3 + k];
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
    std::set<uint32_t> s_spiderDeathHeld; // spider puppets reported dead in routine 1, driven until routine 2
    enemy::FallGuard s_fall;              // the live units this PC runs: out of the world -> back home (enemy_fall.h)
    uint32_t s_fallRestores;
    uint32_t s_bossLastSendMs, s_bossSent, s_bossReceived, s_bossApplied, s_bossPuppetFrames;
    // The Queen Leech's cosmetic extras (M12): its sub-model motions (vtable +0xC4, the head and
    // tentacle idles) and its spit. Owner: what it chose, per boss slot; puppet: what was applied.
    constexpr int kQlSubLayers = 7; // 0x4C05F0 asserts layer < 7
    struct QlOwnerSync
    {
        uint16_t sub[kQlSubLayers] = {};
        uint8_t seq[kQlSubLayers] = {};
        uint32_t spitSeq = 0;
        bool alone = false; // one player in its room: both player slots point at that one (QlOwnerPlayers)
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
    bool s_fromNetwork;                   // applying a received hit: the damage hooks let it through
    uint8_t s_lastThinkState = 0xFF, s_lastThinkSub = 0xFF;
    uint32_t s_lastThinkStep;
    char s_status[48] = "";
    uint32_t s_lastLogMs;
    // Statistics.
    uint32_t s_dyingRecopies, s_corpseSnaps; // M13: dying puppets pulled back to the owner's death
    uint32_t s_eventFrames; // M14: event/movie frames that still exchanged states (EnemyOnEventFrame)
    std::map<uint32_t, uint32_t> s_dyingMismatchSince; // dying puppet -> since when its routine differs from the owner's
    // Dying puppet -> the owner's newest routine and when this PC first saw it (0: not seen change; RecopyFromRoutineStart).
    struct OwnerRoutine
    {
        uint32_t routine;
        uint32_t sinceMs;
    };
    std::map<uint32_t, OwnerRoutine> s_ownerDeathRoutine;
    std::set<uint32_t> s_recopiedFromStart; // dying puppets recopied at a death routine's first step (once each)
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

    // Our player's hits. While this player spectates, the controlled unit is the other player's character, and
    // its shots are replays of the other player's (UpdateShotReplay): its hits are a puppet's (dropped).
    enemy::Actor LocalOrSpectated() { return enhanced::coop::StorySpectating() ? enemy::Actor::Puppet : enemy::Actor::LocalPlayer; }

    enemy::Actor Classify(const uint8_t* unit)
    {
        if (unit == nullptr)
            return enemy::Actor::Other;
        if (unit == LocalUnit())
            return LocalOrSpectated();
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
                return LocalOrSpectated();
            if (shooter != nullptr && puppet != nullptr && shooter == puppet)
                return enemy::Actor::Puppet;
        }
        return enemy::Actor::Other;
    }

    uint32_t CallEnemyDamage(uint8_t* unit, void* attacker, float* hitPos, HitInfo* info)
    {
        auto it = s_damageOrig.find(ReadAt<uintptr_t>(unit, 0));
        if (it == s_damageOrig.end())
            return 0;
        return it->second(unit, attacker, hitPos, info);
    }

    // Marcus's leeches (0x41 children) on a PC that doesn't run him: one the owner has in slot i that this Marcus
    // lacks is made here into the same slot with the game's own call (createLeech02: in his scene, at his place;
    // only while our player is in his scene), then it is a child puppet like the others. His own throw code also
    // makes them here from the synced piece flags, seconds later; that one is a puppet from the start.
    uint32_t s_leechesMade, s_leechMakeFailed;
    uint8_t* MakeMarcusLeech(uint8_t* marcusUnit, const EnemyNetId& id, int index, const char* why)
    {
        namespace c = ::game::chara;
        auto m = static_cast<c::uEnemy43*>(Chara(marcusUnit));
        if (index < 0 || index >= c::uEnemy43::kLeechCount || m->mLeeches[index].mpUnit != nullptr)
            return nullptr;
        auto leech = c::uEnemy43::createLeech02(m, &m->mPieceMatrix[0][0][0]);
        if (leech == nullptr)
        {
            if (s_leechMakeFailed++ % 300 == 0)
                enhanced::Log("coop: enemy: marcus slot %u: the owner's leech #%d isn't here and couldn't be made (%s; our player not in "
                             "his scene, or no unit free; %u times)", id.slot, index, why, s_leechMakeFailed);
            return nullptr;
        }
        m->mLeeches[index].mpUnit = leech;
        s_leechesMade++;
        enhanced::Log("coop: enemy: marcus slot %u: the owner's leech #%d made here (%s)", id.slot, index, why);
        return reinterpret_cast<uint8_t*>(leech);
    }

    void EnsureMarcusLeeches(uint8_t* marcusUnit, const EnemyNetId& id)
    {
        namespace c = ::game::chara;
        auto m = static_cast<c::uEnemy43*>(Chara(marcusUnit));
        for (int i = 0; i < c::uEnemy43::kLeechCount; i++)
        {
            EnemyState st;
            if (m->mLeeches[i].mpUnit == nullptr &&
                s_es->Newest(EnemyNetId::Child(id.room, id.slot, static_cast<uint8_t>(c::uEnemy43::kLeechType), static_cast<uint8_t>(i)), st))
                MakeMarcusLeech(marcusUnit, id, i, "in the owner's batch");
        }
    }

    // A Marcus leech here that the owner never sends (its Marcus wasn't spawned there: he died, the owner left, and
    // the room loaded without him when the owner came back; his live leeches stayed on this PC, held with no state)
    // is parked after 2 s as the game parks a dead one (dead_Normal: act flag 0xFFFF; dead, hidden, routine 3/4).
    std::map<uint32_t, uint32_t> s_leechUnknownSince;
    uint32_t s_leechesParked;
    void ParkOrphanLeech(uint8_t* unit, const EnemyNetId& id, bool unknown)
    {
        if (!unknown)
        {
            s_leechUnknownSince.erase(id.Key());
            return;
        }
        if (Chara(unit)->mLife <= 0)
            return;
        uint32_t now = NowMs();
        auto since = s_leechUnknownSince.emplace(id.Key(), now).first->second;
        if (now - since < 2000)
            return;
        Chara(unit)->mLife = -1;
        Enemy(unit)->mActFlg = enemy::kLeechActParked;
        Enemy(unit)->mRoutine = 3;
        Enemy(unit)->mSub = 4;
        Enemy(unit)->mStep = 0;
        if ((Chara(unit)->mModelHide & enemy::kLeechHideBit) == 0)
            Chara(unit)->setModelVisible(1, false);
        Chara(unit)->onCommonFlag(1);
        s_leechesParked++;
        s_leechUnknownSince.erase(id.Key());
        enhanced::Log("coop: enemy: slot %s: the owner has no such leech (none sent for 2 s): parked here as a dead one", IdText(id).s);
    }

    // A unit by its net id, or a Marcus leech the owner has and this PC lacks, made (a takeover's states).
    uint8_t* FindOrMakeEnemy(const EnemyNetId& sid, const char* why)
    {
        if (auto unit = FindEnemyId(sid))
            return unit;
        if (!sid.IsChild() || sid.childType != ::game::chara::uEnemy43::kLeechType)
            return nullptr;
        auto parent = FindEnemy(sid.room, sid.slot);
        if (parent == nullptr || UnitType(parent) != kMarcusType)
            return nullptr;
        EnemyNetId pid = EnemyNetId::Arranged(sid.room, sid.slot);
        return MakeMarcusLeech(parent, pid, sid.childIndex, why);
    }

    // Owner: a hit the other player's PC sent, applied with our puppet of the shooter as attacker. A takeover's
    // unacked hits are this player's own (ES-7): its own unit is their attacker.
    void ApplyEnemyHit(const combat::EnemyHit& h)
    {
        auto unit = FindEnemyId(h.target);
        if (unit == nullptr)
        {
            enhanced::Log("coop: enemy: hit on slot %s: no such unit here; dropped", IdText(h.target).s);
            return;
        }
        auto attacker = h.attacker == LocalChar() ? LocalUnit() : PlayerUnit(false);
        if (attacker == nullptr)
        {
            enhanced::Log("coop: enemy: hit #%u on slot %s: no unit of its attacker here; dropped", h.seq, IdText(h.target).s);
            return;
        }
        HitInfo info = {};
        info.mLevel = h.level;
        info.mWeapon = h.weapon;
        info.mExtra1 = h.extra1;
        info.mExtra2 = h.extra2;
        info.mpAttacker = attacker;
        info.mMelee = h.source == combat::HitSource::Melee ? 1 : 0; // as 0x528F50 builds it
        float pos[4] = {Chara(unit)->mPos[0] + h.hitPos[0], Chara(unit)->mPos[1] + h.hitPos[1],
                        Chara(unit)->mPos[2] + h.hitPos[2], 0.0f};
        int32_t before = Chara(unit)->mLife;
        s_fromNetwork = true;
        CallEnemyDamage(unit, attacker, pos, &info);
        s_fromNetwork = false;
        s_hitsApplied++;
        enhanced::Log("coop: enemy: applied %s's hit #%u on slot %s (weapon %u level %d): hp %d -> %d", h.attacker == 2 ? "Billy" : "Rebecca",
                     h.seq, IdText(h.target).s, h.weapon, h.level, before, Chara(unit)->mLife);
    }

    // Target's PC: an owned enemy's hit on our player, with our puppet of that enemy as attacker.
    void ApplyPlayerHit(const combat::PlayerHit& h)
    {
        auto local = LocalUnit();
        auto enemyUnit = FindEnemyId(h.enemy);
        if (local == nullptr || enemyUnit == nullptr)
        {
            enhanced::Log("coop: enemy: player hit from slot %s: %s; dropped", IdText(h.enemy).s, local == nullptr ? "no player" : "no such enemy here");
            return;
        }
        float pos[4] = {h.hitPos[0], h.hitPos[1], h.hitPos[2], h.hitPos[3]};
        int32_t before = Chara(local)->mLife;
        s_fromNetwork = true;
        Player(local)->onHit(enemyUnit, pos, h.group, h.index, static_cast<uint32_t>(reinterpret_cast<uintptr_t>(enemyUnit)));
        s_fromNetwork = false;
        s_playerHitsApplied++;
        enhanced::Log("coop: enemy: hit #%u from slot %s (type 0x%02X) applied to our player: group %u index %u hp %d -> %d", h.seq,
                     IdText(h.enemy).s, h.enemyType, h.group, h.index, before, Chara(local)->mLife);
    }

    // What uEnemy30::pull does to its target: forward by distance (scaled by the frame's delta) through the
    // collision move, in steps no longer than the unit's stage sphere.
    void PullForward(::game::chara::uCharaBase* unit, float distance)
    {
        auto main = ::mt::sMain::mpInstance;
        float delta = main != nullptr ? main->mDelta : 1.0f;
        for (int i = 0; distance > 0.0f && i < 16; i++)
        {
            float step = unit->getScrAtari(0)[3];
            if (!(step > 0.0f))
                break;
            float chunk = distance > step ? step : distance;
            distance -= chunk;
            float move[4] = {0.0f, 0.0f, delta * chunk, 0.0f};
            unit->moveCommon(move);
        }
    }

    uint32_t s_pullsApplied, s_pullLogMs;

    void ApplyGrab(const combat::GrabEvent& g)
    {
        auto local = LocalUnit();
        if (local == nullptr)
            return;
        if (g.phase != combat::kGrabNoPhase)
            Player(local)->setLeverFlag(g.phase);
        if (g.damage != 0)
            Chara(local)->mLife = Chara(local)->mLife - g.damage;
        if (g.pull != 0)
        {
            // Only while held: a pull that comes after the release is dropped.
            auto think = Player(local)->mpThink;
            if (think != nullptr && think->mState == 2)
            {
                PullForward(Chara(local), g.pull / 10.0f);
                s_pullsApplied++;
            }
            uint32_t now = NowMs();
            if (now - s_pullLogMs >= 2000)
                enhanced::Log("coop: enemy: slot %u (type 0x%02X) pulls our player %.1f (%u pulls so far)", g.enemy.slot, g.enemyType,
                              g.pull / 10.0f, s_pullsApplied);
            s_pullLogMs = now;
        }
        if (g.phase != combat::kGrabNoPhase || g.damage != 0)
            enhanced::Log("coop: enemy: grab #%u from slot %s: phase %u damage %d", g.seq, IdText(g.enemy).s, g.phase, g.damage);
    }

    // The unit that shows the other player here, in our room: its puppet, or while this player spectates the
    // controlled unit (the other player's character, driven from its states).
    uint8_t* ReplayUnit()
    {
        auto local = LocalUnit();
        if (local == nullptr)
            return nullptr;
        if (auto puppet = PuppetUnit())
            return UnitRoom(puppet) == UnitRoom(local) ? puppet : nullptr;
        return enhanced::coop::StorySpectating() ? local : nullptr;
    }
    uint8_t UnitChar(uint8_t* unit)
    {
        uint32_t id = LocalCharId(unit);
        return id >= 1 && id <= 3 ? enemy::kRebecca : id == 5 || id == 7 ? enemy::kBilly : enemy::kNoCharacter;
    }

    // The other player's shots and reloads: queued here, replayed by UpdateShotReplay (combat::ShotReplay).
    combat::ShotReplay s_shotReplay;
    uint8_t* s_replayUnit;
    uint32_t s_replayFrame, s_replayLogged;

    void PlayShots(const enemy::ShotReplay& r)
    {
        auto unit = ReplayUnit();
        if (unit == nullptr || r.shot.room != UnitRoom(unit) || r.shot.character != UnitChar(unit))
            return;
        s_shotReplay.Push(r.shot, r.count);
    }

    void UpdateShotReplay()
    {
        s_replayFrame++;
        auto unit = ReplayUnit();
        if (unit != s_replayUnit)
        {
            s_shotReplay.Clear();
            s_replayUnit = unit;
        }
        auto think = unit != nullptr ? Player(unit)->mpThink : nullptr;
        if (think == nullptr)
            return;
        uint8_t remoteState = 0, remoteSub = 0;
        enhanced::coop::RemotePlayerThink(remoteState, remoteSub);
        combat::ShotFired shot;
        switch (s_shotReplay.Update(s_replayFrame, remoteState, remoteSub, shot))
        {
        case combat::ShotReplay::Action::Start:
        {
            int sub = shot.kind == combat::ShotKind::Reload ? 6 : 5;
            Player(unit)->mAimDir = shot.aimDir;
            think->setRoutine(1, sub, 0);
            s_shotsPlayed++;
            if (s_replayLogged++ < 300)
                enhanced::Log("coop: enemy: %s %s (weapon %u, ours %u)", unit == LocalUnit() ? "spectated player" : "puppet",
                              sub == 5 ? "fires" : "reloads", shot.weapon, Player(unit)->mWeapon);
            break;
        }
        case combat::ShotReplay::Action::End:
            // As the controls' fn0 would: back to the aim pose, or to state 0 (an automatic weapon fires for as long
            // as the state stays (1, 5)).
            if (think->mState == 1 && (think->mSub == 5 || think->mSub == 6))
                think->setRoutine(remoteState == 1 ? 1 : 0, 0, remoteState == 1 ? 2 : 0);
            break;
        case combat::ShotReplay::Action::None:
            break;
        }
    }

    void QlOwnerPlayers(uint8_t* unit, uint16_t slot);
    bool PlayerInRoom(uint8_t* player, int room);

    // The field where a class keeps the player it goes for (its target choice writes it), or 0. Queen Leech 2 has
    // QlOwnerPlayers; Queen Leech 1, the Lurker (0x455E60 every frame), the bats, Marcus: none here.
    uint32_t TargetFieldOf(int type)
    {
        namespace c = ::game::chara;
        if (IsZombieType(type))
            return static_cast<uint32_t>(offsetof(c::uEnemy10, mpTarget));
        switch (type)
        {
        case 0x2A: return static_cast<uint32_t>(offsetof(c::uEnemy2a, mpTarget));
        case 0x2C: case 0x2D: case 0x2E: return c::uEnemy2c::kTargetField;
        case 0x2F: return c::hunter::uEnemy2f::kTargetField;
        case 0x31: return c::uEnemy31::kTargetField;
        case 0x34: return c::uEnemy34::kTargetField;
        case 0x37: case 0x38: return c::uEnemy37::kTargetField;
        case 0x39: return c::monkey::uEnemy39::kTargetField;
        case 0x3A: return c::uEnemy3a::kTargetField;
        case 0x40: case 0x41: case 0x42: return c::uLeechBase::kTargetField;
        default: return 0;
        }
    }

    // enemy::RetargetFromDeparted for one enemy just taken over, before its sub is re-inited. The partner counts as
    // gone once the other player's room is another (the walk-out's hand-off comes ~110 ms before its unit is parked).
    void RetargetOnTakeover(uint8_t* unit, int type, uint16_t slot, uint16_t room)
    {
        uint8_t* controlled = LocalUnit();
        uint8_t* partner = PlayerUnit(false);
        int unitRoom = UnitRoom(unit);
        bool partnerHere = s_es->PeerRoom() == room && PlayerInRoom(partner, unitRoom);
        uint32_t field = TargetFieldOf(type);
        auto target = field != 0 ? reinterpret_cast<uint8_t**>(unit + field) : nullptr;
        enemy::TargetRule rule;
        bool hasRule = enemy::TargetRuleOf(type, rule);
        uint32_t attr = hasRule ? Enemy(unit)->mAttr[rule.word] : 0;
        auto r = enemy::RetargetFromDeparted(hasRule, rule, attr, controlled != nullptr ? LocalCharId(controlled) : 0,
                                             target != nullptr && partner != nullptr && *target == partner, partnerHere,
                                             PlayerInRoom(controlled, unitRoom));
        if (!r.field && r.drop == 0)
            return;
        if (r.field)
            *target = controlled;
        if (r.drop != 0)
            Enemy(unit)->mAttr[rule.word] = attr & ~r.drop;
        enhanced::Log("coop: enemy: take over slot %u (type 0x%02X): it went for the departed player's unit: retargeted to ours (%s%s)", slot, type,
                      r.field ? "target field" : "", r.drop != 0 ? (r.field ? ", forced bits" : "forced bits") : "");
    }

    void ApplyAll()
    {
        uint32_t now = NowMs();
        for (const auto& t : s_apply.takeovers)
        {
            int n = 0, actions = 0;
            for (const auto& s : t.states)
            {
                EnemyNetId sid = s.id;
                sid.room = t.room;
                auto unit = FindOrMakeEnemy(sid, "at the takeover");
                if (unit == nullptr)
                    continue;
                enhanced::Log("coop: enemy: take over slot %u: (%.0f, %.0f) -> (%.0f, %.0f) routine %u/%u hp %d", s.id.slot,
                             Chara(unit)->mPos[0], Chara(unit)->mPos[2], s.pos[0], s.pos[2], s.routine, s.sub,
                             s.hp);
                WriteState(unit, s, true);
                RetargetOnTakeover(unit, s.type, s.id.slot, t.room);
                auto a = enemy::ChooseTakeoverAction(s);
                if (a.setAction)
                {
                    Enemy(unit)->setRoutine(a.routine, a.sub, 0, a.arg);
                    actions++;
                }
                // A Queen Leech's AI runs before its update hook in the frame: its player slots now, not there.
                EnemyNetId qid;
                int qtype = 0;
                if (EnemyIdOf(unit, qid, &qtype) && !qid.IsChild() && qtype == kQueenLeechType)
                    QlOwnerPlayers(unit, s.id.slot);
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
            enhanced::Log("coop: enemy: the owner reports slot %s dead (routine %u sub %u)", IdText(d.id).s, d.routine, d.sub);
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
        s_fromNetwork = false;
        s_localRoom = s_peerRoom = enemy::kNoRoom;
        s_dyingCopied.clear();
        s_spiderDeathHeld.clear();
        s_fall.Clear();
        s_dyingMismatchSince.clear();
        s_ownerDeathRoutine.clear();
        s_recopiedFromStart.clear();
        s_motionMismatchSince.clear();
        s_corpseDriven.clear();
        s_dyingCopiedAt.clear();
        s_corpseSnapped.clear();
        s_leech.clear();
        s_leechUnknownSince.clear();
        s_boss.clear();
        s_qlOwner.clear();
        s_qlPuppet.clear();
        s_qlPuppetUpdate = s_qlPuppetSpit = false;
        s_bindFailed.clear();
        s_lastThinkState = s_lastThinkSub = 0xFF;
        s_shotReplay.Clear();
        s_replayUnit = nullptr;
        s_status[0] = '\0';
    }

    void Create()
    {
        enemy::EnemySyncConfig cfg;
        cfg.self = IsHost() ? sync::Player::Host : sync::Player::Guest;
        cfg.localCharacter = LocalChar();
        s_es = std::make_unique<enemy::EnemySync>(cfg);
        s_es->Begin(s_out); // EnemyRestart: the other PC's EnemySync forgets the seqs of ours before this one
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
        const ::game::chara::cPlayerThink* think = local != nullptr ? Player(local)->mpThink : nullptr;
        if (think == nullptr)
            return;
        auto state = static_cast<uint8_t>(think->mState);
        auto sub = static_cast<uint8_t>(think->mSub);
        uint32_t step = static_cast<uint32_t>(think->mStep);
        bool entered = state == 1 && (sub == 5 || sub == 6) &&
                       (s_lastThinkState != 1 || s_lastThinkSub != sub || step < s_lastThinkStep);
        s_lastThinkState = state;
        s_lastThinkSub = sub;
        s_lastThinkStep = step;
        if (!entered)
            return;
        combat::ShotFired shot;
        shot.kind = sub == 5 ? combat::ShotKind::Fire : combat::ShotKind::Reload;
        shot.aimDir = static_cast<uint8_t>(Player(local)->mAimDir);
        int room = UnitRoom(local);
        shot.room = room >= 0 ? static_cast<uint16_t>(room) : enemy::kNoRoom;
        shot.weapon = Player(local)->mWeapon;
        for (int i = 0; i < 3; i++)
            shot.pos[i] = Chara(local)->mPos[i];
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
            ForEachEnemy(s_localRoom, [&](uint8_t* unit, const EnemyNetId&, int) { n += Chara(unit)->mLife > 0 ? 1 : 0; });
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
            if (type != kMarcusType || id.IsChild() || Chara(unit)->mLife <= 0)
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
            m.words = {QueenLeech(unit)->mBossFlags, QueenLeech(unit)->mMotionIndex,
                       CharOfUnit(QueenLeech(unit)->mpTarget)};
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
            return PlayerUnit(false);
        return nullptr;
    }

    // Puppet Queen Leech: the owner's own words, before its update. Its sound index (+0x6A48) is
    // set past the events up to the current frame when the motion index changes, as 0x4C56F0 does.
    void WriteQueenLeech(uint8_t* unit, const enemy::BossState& m)
    {
        if (m.words.size() < 3)
            return;
        uint32_t flags = QueenLeech(unit)->mBossFlags;
        QueenLeech(unit)->mBossFlags = (flags & kQlLocalFlags) | (m.words[0] & ~kQlLocalFlags);
        uint32_t motion = m.words[1];
        if (motion < kQlMotionCount && motion != QueenLeech(unit)->mMotionIndex)
        {
            QueenLeech(unit)->mMotionIndex = motion;
            float frame = Chara(unit)->mFrame0;
            uint32_t base = ::game::chara::uEnemy47::sSoundStart[motion];
            uint32_t i = 0;
            for (; i < 32; i++)
            {
                float at = ::game::chara::uEnemy47::sSoundEvents[base + i].mFrame;
                if (at <= -1.0f || at > frame)
                    break;
            }
            QueenLeech(unit)->mSoundIndex = i;
        }
        QueenLeech(unit)->mpTarget = reinterpret_cast<::game::chara::uCharaBase*>(CharUnit(m.words[2]));
    }

    // Puppet Queen Leech, before its update: the owner's sub-model motions (BossState words 3..6, two
    // 16-bit packs a word: seq << 10 | motion) that changed since the last ones applied, and the
    // owner's spit count (word 7): a new spit is replayed after the update.
    void ApplyQueenLeechExtras(uint8_t* unit, uint16_t slot, const enemy::BossState& m)
    {
        if (m.words.size() < 8)
            return; // an M11 peer
        QlPuppetSync& q = s_qlPuppet[slot];
        uint32_t a3 = ::game::chara::uCharaBase::sMotionFlags;
        for (int layer = 0; layer < kQlSubLayers; layer++)
        {
            uint32_t w = m.words[3 + layer / 2];
            auto pack = static_cast<uint16_t>(layer % 2 == 0 ? w & 0xFFFF : w >> 16);
            if (pack == 0 || pack == q.sub[layer])
                continue;
            q.sub[layer] = pack;
            QueenLeech(unit)->animSetSub(static_cast<uint32_t>(layer), pack & 0x3FFu, a3, 5.0f, 0);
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
    // is off (Hook_QlCheckObjAtari), the globs burst on the floor or when their time runs out, and the
    // puppet's own spit words are put back, so its AI decides nothing.
    void ReplayQueenLeechSpit(uint8_t* unit, uint16_t slot)
    {
        auto it = s_qlPuppet.find(slot);
        bool pending = it != s_qlPuppet.end() && it->second.spitPending;
        bool flying = false;
        for (int i = 0; i < 4; i++)
            flying = flying || QueenLeech(unit)->mGlobs[i].mpEffect[0] != nullptr || QueenLeech(unit)->mGlobs[i].mpEffect[1] != nullptr;
        if (!pending && !flying)
            return;
        uint8_t* billy = CharUnit(enemy::kBilly);
        uint8_t* rebecca = CharUnit(enemy::kRebecca);
        if (billy == nullptr || rebecca == nullptr)
            return; // 0x4C2D20 needs both
        if (pending)
            it->second.spitPending = false;
        uint32_t saved[3] = {QueenLeech(unit)->mSpitState, QueenLeech(unit)->mSpitSub, QueenLeech(unit)->mSpitTimer};
        QueenLeech(unit)->mSpitState = pending ? 1u : 0u;
        QueenLeech(unit)->mSpitSub = pending ? 2u : 7u;
        QueenLeech(unit)->mpBilly = reinterpret_cast<::game::chara::uCharaBase*>(billy);
        QueenLeech(unit)->mpRebecca = reinterpret_cast<::game::chara::uCharaBase*>(rebecca);
        s_qlPuppetSpit = true;
        QueenLeech(unit)->spitMachine();
        s_qlPuppetSpit = false;
        QueenLeech(unit)->mpBilly = nullptr;
        QueenLeech(unit)->mpRebecca = nullptr;
        QueenLeech(unit)->mSpitState = saved[0];
        QueenLeech(unit)->mSpitSub = saved[1];
        QueenLeech(unit)->mSpitTimer = saved[2];
        if (pending)
        {
            s_qlSpitsPlayed++;
            enhanced::Log("coop: enemy: Queen Leech slot %u: the owner spat; played here (no hits: they come as PlayerHit)", slot);
        }
    }

    // Owner Queen Leech, before its update: its AI fills its two player slots (mpRebecca / mpBilly,
    // 0x4C1540) only with players in its room and only while it has no target, and its target choice
    // (0x4C43B0) then reads the other slot's position with no NULL check (0x4C4415: 0x4C1380 read
    // [0x44] at 0x4C13AE). Single-player has both characters in pl18; in co-op one player can be there
    // first (the guest's Rebecca entered pl18 a door ahead of Billy: crash). While only one player is in
    // its room, both slots and the target are that player; once both are, the slots are the two again.
    // A leech this PC just took over (the host quit mid-fight, Dec 2026: crash on the guest) was a puppet
    // until now: its slots are null (the puppet's update keeps them so) and its target is the owner's, so
    // the game's own fill (0x4C43B0 calls 0x4C1540 only with no target and no mpRebecca) never comes; the
    // slots are filled here, at the takeover itself (ApplyAll): its AI runs before the update hook.
    // Whether a player unit of this PC is in a room's scene. A parked unit (the other player elsewhere, kept
    // hidden below the floor) is not there.
    bool PlayerInRoom(uint8_t* player, int room)
    {
        return player != nullptr && room >= 0 && UnitRoom(player) == room && !enhanced::coop::PlayerUnitParked(Chara(player));
    }

    // enemy::HoldAiWithoutPlayer for a unit this PC would run (not a puppet): outside our room with no player of
    // ours in its scene, its AI is held (the routine thunks skip routines 1..4; the Queen Leech's update runs with
    // routine 0, as a puppet's does). Logged at the first hold and then every 10 s.
    uint32_t s_aiHeld, s_aiHeldLogMs;
    uint32_t s_aiHeldEntering;              // frames of units held in the room this player is coming into
    std::set<uint32_t> s_aiHeldEnteringLogged; // their slots logged (cleared when this PC's room changes)

    bool HoldsAi(uint8_t* unit, const EnemyNetId& id, int type)
    {
        int room = UnitRoom(unit);
        bool inLocalRoom = id.room == s_es->LocalRoom();
        if (enemy::HoldAiEntering(false, inLocalRoom, PlayerInRoom(LocalUnit(), room), id.room != enemy::kNoRoom && s_es->PeerRoom() == id.room))
        {
            s_aiHeldEntering++;
            if (s_aiHeldEnteringLogged.insert(id.Key()).second)
            {
                char code[16];
                enhanced::FormatRoomCode(id.room, code);
                enhanced::Log("coop: enemy: slot %u (type 0x%02X, routine %u/%u, hp %d) in %s, the room this player is coming into: "
                              "its AI is held until the other player's PC hands it over",
                              id.slot, type, Enemy(unit)->mRoutine, Enemy(unit)->mSub, Chara(unit)->mLife, code);
            }
            return true;
        }
        if (!enemy::HoldAiWithoutPlayer(false, inLocalRoom, PlayerInRoom(LocalUnit(), room), PlayerInRoom(PlayerUnit(false), room)))
            return false;
        uint32_t now = NowMs();
        if (s_aiHeld++ == 0 || now - s_aiHeldLogMs >= 10000)
        {
            s_aiHeldLogMs = now;
            char code[16], local[16];
            enhanced::FormatRoomCode(id.room, code);
            enhanced::FormatRoomCode(s_es->LocalRoom(), local);
            enhanced::Log("coop: enemy: slot %u (type 0x%02X, routine %u/%u) in %s, not our room (%s), has no player of ours in its scene: "
                          "its AI is held (%u frames so far)",
                          id.slot, type, Enemy(unit)->mRoutine, Enemy(unit)->mSub, code, local, s_aiHeld);
        }
        return true;
    }

    void QlOwnerPlayers(uint8_t* unit, uint16_t slot)
    {
        auto ql = QueenLeech(unit);
        int room = UnitRoom(unit);
        uint8_t* billy = CharUnit(enemy::kBilly);
        uint8_t* rebecca = CharUnit(enemy::kRebecca);
        bool billyHere = PlayerInRoom(billy, room);
        bool rebeccaHere = PlayerInRoom(rebecca, room);
        QlOwnerSync& q = s_qlOwner[slot];
        if (billyHere != rebeccaHere)
        {
            auto one = reinterpret_cast<::game::chara::uCharaBase*>(billyHere ? billy : rebecca);
            if (!q.alone)
                enhanced::Log("coop: enemy: Queen Leech slot %u: only %s is in its room: both its player slots are %s until the other comes",
                              slot, billyHere ? "Billy" : "Rebecca", billyHere ? "Billy" : "Rebecca");
            q.alone = true;
            ql->mpBilly = one;
            ql->mpRebecca = one;
            ql->mpTarget = one;
        }
        else if (billyHere && rebeccaHere && (q.alone || ql->mpBilly == nullptr || ql->mpRebecca == nullptr))
        {
            enhanced::Log("coop: enemy: Queen Leech slot %u: %s", slot,
                          q.alone ? "both players in its room again" : "its player slots were empty (a puppet until now): both players set");
            q.alone = false;
            ql->mpBilly = reinterpret_cast<::game::chara::uCharaBase*>(billy);
            ql->mpRebecca = reinterpret_cast<::game::chara::uCharaBase*>(rebecca);
        }
    }

    // --- Hooks ----------------------------------------------------------------------------------

    int __cdecl PuppetRoutine(uint8_t* unit, int r);

    // The small bat's update (uEnemy35, vtable +0xA4): it flies the bat itself and never calls the
    // routine thunks, so a puppet bat flew its own way on each PC (ch00, Dec 2026: 300-1100 units
    // apart, and one killed on the owner never died on the other PC). A puppet takes the routine
    // thunks' path (PuppetRoutine): driven, its update is skipped; dying, the update plays the death.
    void __fastcall Hook_BatUpdate(uint8_t* unit)
    {
        if (PuppetRoutine(unit, static_cast<int>(Enemy(unit)->mRoutine)) != 0)
            return;
        static_cast<::game::chara::uEnemy35*>(static_cast<void*>(unit))->onUpdate();
    }

    // The Queen Leech's update (vtable 0xCC3710 +0xA4). A puppet gets the owner's state, and its
    // routine is set to 0 for the call so the update skips its AI (`if routine == 1`); the rest of
    // the update (timers, effects, sounds, motion advance) runs. Its players are kept null, so the
    // spit machine (0x4C2D20) and the effects that need both players stay off: the owner's spit
    // hits come as PlayerHit, and the head's motions as layer 1 of the EnemyState. Its own random
    // sub-model motions are swallowed (Hook_QlAnimSetSub) and the owner's applied instead, and the
    // owner's spit is replayed after the update without hits (ReplayQueenLeechSpit). M12.
    void __fastcall Hook_QueenLeechOnUpdate(uint8_t* unit)
    {
        bool puppet = false, owner = false, held = false;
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
                if (!s_es->IsPuppet(id) && HoldsAi(unit, id, type))
                {
                    // No player of ours in its scene (HoldsAi): its AI would never find a target.
                    routine = Enemy(unit)->mRoutine;
                    held = true;
                    Enemy(unit)->mRoutine = 0;
                    return;
                }
                if (!s_es->IsPuppet(id))
                {
                    owner = true;
                    spitBefore[0] = QueenLeech(unit)->mSpitState;
                    spitBefore[1] = QueenLeech(unit)->mSpitSub;
                    QlOwnerPlayers(unit, slot);
                    return;
                }
                // Read first: a fault below (caught by Guarded) must restore the real routine, not 0.
                routine = Enemy(unit)->mRoutine;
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
                QueenLeech(unit)->mpBilly = nullptr;
                QueenLeech(unit)->mpRebecca = nullptr;
                Enemy(unit)->mRoutine = 0;
            });
        }
        else if (unit != nullptr && Opt().enemies && enhanced::coop::GetConfig().session)
        {
            // A co-op session without the enemy sync (the other player left: this PC plays alone). The slot fill
            // (0x4C1540) files a player whose char id is 1..3 (Rebecca) in +0x6A10 and any other in +0x6A14, and
            // the target pick (0x4C43B0) takes only +0x6A10: Billy alone in pl18 (the guest's Rebecca quit there,
            // the host came in without her) left it with no target, and its sub 16 spun for ever in routine 1
            // (0x4C24D0..0x4C251E; the host hung, Dec 2026). The lone player fills both slots here too.
            enhanced::Guarded([&]
            {
                if (UnitType(unit) == kQueenLeechType && Chara(unit)->mArrangeSlot >= 0)
                    QlOwnerPlayers(unit, static_cast<uint16_t>(Chara(unit)->mArrangeSlot));
            });
        }
        s_qlPuppetUpdate = puppet;
        QueenLeech(unit)->onUpdate();
        s_qlPuppetUpdate = false;
        if (held)
            Enemy(unit)->mRoutine = routine;
        if (puppet)
        {
            Enemy(unit)->mRoutine = routine;
            enhanced::Guarded([&] { ReplayQueenLeechSpit(unit, slot); });
        }
        else if (owner)
        {
            // The spit machine's sub 2 of state 1 spawns the globs and steps on to sub 3.
            if (spitBefore[0] == 1 && spitBefore[1] == 2 && QueenLeech(unit)->mSpitState == 1 &&
                QueenLeech(unit)->mSpitSub == 3)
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
    void __fastcall Hook_QlAnimSetSub(uint8_t* unit, void* /*edx*/, uint32_t layer, uint32_t motion, uint32_t a3, float interp, uint32_t a5)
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
        QueenLeech(unit)->animSetSub(layer, motion, a3, interp, a5);
    }

    // vtable 0xCC3710 +0x100 (0x4C0C80, __thiscall(ql, player, float* pos, float radius) -> hit part or
    // -1, ret 0xC): the spit glob's hit test (0x4C2D20). In our replay of the owner's spit nothing is
    // hit: the owner's globs hit, and those hits come as PlayerHit.
    uint32_t __fastcall Hook_QlCheckObjAtari(uint8_t* unit, void* /*edx*/, void* player, float* pos, float radius)
    {
        if (s_qlPuppetSpit)
            return 0xFFFFFFFFu;
        return QueenLeech(unit)->checkObjAtari(player, pos, radius);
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
            pos[i] = Chara(unit)->mPos[i];
        auto body = reinterpret_cast<const uint8_t*>(Marcus(unit)->mpBody);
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
        auto p0 = reinterpret_cast<const uint8_t*>(Marcus(unit)->mpPiece0);
        enhanced::Log("coop: enemy: marcus %s slot %u at %u ms: pos (%.1f, %.1f, %.1f)%s body (%.1f, %.1f, %.1f) piece0 (%.1f, %.1f, %.1f) "
                     "scene %p; after the last write it moved up to %.1f",
                     puppet ? "puppet" : "owner", slot, now, pos[0], pos[1], pos[2], puppet ? " before this write" : "",
                     body ? Chara(body)->mPos[0] : 0.0f, body ? Chara(body)->mPos[1] : 0.0f,
                     body ? Chara(body)->mPos[2] : 0.0f, p0 ? Chara(p0)->mPos[0] : 0.0f,
                     p0 ? Chara(p0)->mPos[1] : 0.0f, p0 ? Chara(p0)->mPos[2] : 0.0f,
                     static_cast<const void*>(Chara(unit)->mpScene), d.maxDrift);
        d.maxDrift = 0;
    }

    void MarcusDiagWrote(const uint8_t* unit)
    {
        auto& d = s_marcusDiag;
        d.unit = unit;
        for (int i = 0; i < 3; i++)
            d.wrote[i] = Chara(unit)->mPos[i];
        d.have = true;
    }

    // A Lurker swallowing our player on the owner's PC (routine 1 sub 7) turns our player toward itself every
    // frame, and our player's swallowed loop (think 2/10 step 2) walks it in until the owner's tongue reaches
    // the puppet of it. Here the frog is a puppet whose routine doesn't run, so nothing turned our player: it
    // struggled facing the catwalk rail and the owner's frog waited for it forever (night 3). Turn it here.
    uint32_t s_swallowTurnMs = 0;
    void TurnSwallowed(uint8_t* unit, const EnemyState& st)
    {
        auto local = LocalUnit();
        if (local == nullptr || st.routine != ::game::chara::uEnemy30::kSwallowRoutine || st.sub != ::game::chara::uEnemy30::kSwallowSub ||
            reinterpret_cast<uint8_t*>(Player(local)->mpAttacker) != unit)
            return;
        auto think = Player(local)->mpThink;
        if (think == nullptr || think->mState != 2 || think->mSub != 10 || think->mStep != 2)
            return;
        Chara(local)->turnToDest(Chara(unit)->mPos, ::game::chara::uEnemy30::kSwallowTurn);
        uint32_t now = NowMs();
        if (now - s_swallowTurnMs > 3000)
            enhanced::Log("coop: enemy: a puppet Lurker (slot %u) swallows our player: turned toward it", st.id.slot);
        s_swallowTurnMs = now;
    }

    // Routine thunk r for `unit`: nonzero = skip the AI routine (a puppet).
    // The first Queen Leech picks its target every frame (its update's __BeforeMain) with no null check: the nearer
    // of its two player slots, or, while it is locked on a character, that character's slot. In co-op its room can be
    // loaded as the other player's scene with only the other's hidden puppet there, or one character can be gone
    // from it: the slot it would take is empty, a null read (the guest crashed at 0x522AF0 twice leaving pl17 during
    // the fight, 16 Dec 2026: once with both slots empty, once locked on the Billy who had left). Then it keeps its
    // last target.
    uint32_t s_queen1NoTarget;
    void __fastcall Hook_Queen1SetTarget(::game::chara::queen01::uEnemy46* self)
    {
        using ::game::chara::queen01::uEnemy46;
        bool locked = (self->mAiFlags & uEnemy46::kLockOnCharacter) != 0;
        auto pick = locked ? ((self->mAiFlags & uEnemy46::kLockOnRebecca) != 0 ? self->mpRebecca : self->mpBilly)
                           : (self->mpMain != nullptr ? self->mpMain : self->mpSub);
        if (pick != nullptr)
        {
            self->__SetTarget();
            return;
        }
        if (s_queen1NoTarget++ % 600 == 0)
            enhanced::Log("coop: enemy: the Queen Leech 0x%08X has no player to pick in its scene (%s): its target pick skipped (%u frames)",
                static_cast<unsigned>(reinterpret_cast<uintptr_t>(self)),
                locked ? ((self->mAiFlags & uEnemy46::kLockOnRebecca) != 0 ? "locked on Rebecca" : "locked on Billy") : "both slots empty",
                s_queen1NoTarget);
    }

    // A puppet child bat the owner has awake while it sleeps here: woken by the game's own call, at the owner's place,
    // before the state is written (the state alone leaves its sleep bit and its draw bit off: not drawn, not hit).
    uint32_t s_batsWoken;
    void WakePuppetBat(uint8_t* unit, const EnemyNetId& id, const EnemyState& st)
    {
        auto bat = static_cast<::game::chara::uEnemy35*>(Chara(unit));
        if (st.hp <= 0 || (bat->mBatFlags & ::game::chara::uEnemy35::kSleeping) == 0)
            return;
        bat->smallBatRevive(st.pos);
        if (s_batsWoken++ < 40)
            enhanced::Log("coop: enemy: the owner's bat %u of slot %u is awake: woken here at (%.0f, %.0f, %.0f)", id.childIndex, id.slot, st.pos[0],
                          st.pos[1], st.pos[2]);
    }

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
                if (r != 0 && HoldsAi(unit, id, type))
                {
                    float zero[4] = {};
                    std::memcpy(Enemy(unit)->mVelocity, zero, sizeof(zero));
                    skip = 1;
                    return;
                }
                if (type == kMarcusType && !id.IsChild() && r == 1)
                    MarcusDiagLog(unit, id.slot, false);
                return;
            }
            EnemyState st;
            auto status = s_es->Sample(id, NowMs(), st);
            if (id.IsChild() && type == kMarcusLeechType)
                ParkOrphanLeech(unit, id, status == enemy::PuppetStatus::Unknown);
            switch (status)
            {
            case enemy::PuppetStatus::Unknown:
                // No state from the owner yet: hold. The init routine runs (it only picks the
                // posture from the synced pose and leaves routine 0).
                if (r != 0)
                {
                    float zero[4] = {};
                    std::memcpy(Enemy(unit)->mVelocity, zero, sizeof(zero));
                    s_holdFrames++;
                    skip = 1;
                }
                break;
            case enemy::PuppetStatus::Drive:
                if (s_dyingCopied.erase(id.Key()) != 0)
                {
                    s_dyingMismatchSince.erase(id.Key());
                    s_ownerDeathRoutine.erase(id.Key());
                    s_recopiedFromStart.erase(id.Key());
                    s_motionMismatchSince.erase(id.Key());
                    s_corpseDriven.erase(id.Key());
                    s_dyingCopiedAt.erase(id.Key());
                    enhanced::Log("coop: enemy: puppet slot %s is alive again on the owner (hp %d): driven again", IdText(id).s, st.hp);
                }
                if (type == kMarcusType && !id.IsChild())
                    MarcusDiagLog(unit, id.slot, true);
                if (id.IsChild() && type == kSmallBatType)
                    WakePuppetBat(unit, id, st);
                WriteState(unit, st, false);
                if (type == ::game::chara::uEnemy30::kType && !id.IsChild())
                    TurnSwallowed(unit, st);
                // The Eliminator drools at the end of its routine 1, on its own random timer: the puppet too.
                if (type == kEliminatorType && r == 1)
                    static_cast<::game::chara::monkey::uEnemy39*>(Chara(unit))->__PutSlaverEffect();
                if (type == kMarcusType && !id.IsChild())
                {
                    MarcusDiagWrote(unit);
                    EnsureMarcusLeeches(unit, id);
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
                if (s_dyingCopied.count(id.Key()) == 0)
                {
                    // M14: the owner's newest state if it has moved on from the death message's (a
                    // death copied in tr06 T9's event stayed in routine 2 sub 3 through Movie 8, and
                    // the zombie only fell 1.5 s after it, by the Recopy below, lunging first).
                    EnemyState copy = st, newest;
                    bool haveNewest = s_es->Newest(id, newest);
                    if (haveNewest && newest.Dead() && newest.routine != st.routine)
                        copy = newest;
                    // A spider reported dead in routine 1 (enemy::DeathCopyWaits; it happened with the
                    // surface synced too) is driven until the owner's is in its death routine.
                    if (enemy::DeathCopyWaits(static_cast<uint8_t>(type), copy.routine))
                    {
                        WriteState(unit, haveNewest ? newest : copy, false);
                        if (s_spiderDeathHeld.insert(id.Key()).second)
                            enhanced::Log("coop: enemy: puppet spider slot %u is reported dead in routine 1 sub %u (surface %u): "
                                         "driven until the owner's death routine", id.slot, copy.sub, copy.variant);
                        skip = 1;
                        break;
                    }
                    // Dead here already (enemy::FirstDeathCopy): no death from its first step again.
                    if (!id.IsChild() && type != kMarcusType)
                    {
                        EnemyState rest;
                        bool atRest = false;
                        auto first = enemy::FirstDeathCopy(Chara(unit)->mLife, haveNewest ? newest : copy,
                                                           haveNewest && s_es->Newest(id, rest, &atRest) && atRest);
                        if (first != enemy::FirstDeath::FromStart)
                        {
                            s_dyingCopied.insert(id.Key());
                            s_spiderDeathHeld.erase(id.Key());
                            s_dyingCopiedAt[id.Key()] = NowMs();
                            s_ownerDeathRoutine[id.Key()] = {(haveNewest ? newest : copy).routine, 0};
                            enhanced::Log("coop: enemy: puppet slot %s was dead here already (routine %u/%u step %u, motion 0x%04X); "
                                         "the owner's %s (routine %u/%u, motion 0x%04X): %s",
                                         IdText(id).s, Enemy(unit)->mRoutine, Enemy(unit)->mSub, Enemy(unit)->mStep,
                                         Chara(unit)->mMotion0, first == enemy::FirstDeath::Corpse ? "rests" : "still falls",
                                         (haveNewest ? newest : copy).routine, (haveNewest ? newest : copy).sub,
                                         (haveNewest ? newest : copy).motion0,
                                         first == enemy::FirstDeath::Corpse ? "placed on the owner's corpse and driven from it"
                                                                             : "its own death goes on");
                            if (first == enemy::FirstDeath::Corpse)
                            {
                                s_corpseDriven.insert(id.Key());
                                PlaceCorpse(unit, rest);
                                skip = 1;
                            }
                            break;
                        }
                    }
                    s_dyingCopied.insert(id.Key());
                    s_spiderDeathHeld.erase(id.Key());
                    WriteState(unit, copy, false);
                    Enemy(unit)->mStep = 0;
                    // The enemies' pre-update (0x4CBFD0) reports a dead small bat (counts the kill)
                    // only on the frame it was hit, which on this PC never comes: the hit went to the
                    // owner (ch00, Dec 2026: the guest's kill wasn't counted).
                    if (type == kSmallBatType)
                        Enemy(unit)->mState |= enemy::kStateHitThisFrame;
                    // No player unit here to face (enemy::KeepsHitBy): its corpse follows the owner's states instead.
                    if (enemy::KeepsHitBy(type) && Crawler(unit)->mpHitBy == nullptr)
                    {
                        s_corpseDriven.insert(id.Key());
                        skip = 1;
                    }
                    s_dyingCopiedAt[id.Key()] = NowMs();
                    s_ownerDeathRoutine[id.Key()] = {copy.routine, 0};
                    s_dyingCopies++;
                    enhanced::Log("coop: enemy: puppet slot %s dies (routine %u sub %u hp %d%s)", IdText(id).s, copy.routine, copy.sub, copy.hp,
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
                    float pos[3] = {Chara(unit)->mPos[0], Chara(unit)->mPos[1], Chara(unit)->mPos[2]};
                    int32_t hp = Chara(unit)->mLife;
                    uint32_t routine = Enemy(unit)->mRoutine;
                    auto seen = s_ownerDeathRoutine.emplace(id.Key(), OwnerRoutine{newest.routine, 0}).first;
                    if (seen->second.routine != newest.routine)
                        seen->second = {newest.routine, NowMs()};
                    uint32_t ownerRoutineAgeMs = seen->second.sinceMs != 0 ? NowMs() - seen->second.sinceMs : 0xFFFFFFFFu;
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
                    if (newest.Dead() && atRest && newest.motion0 != 0xFFFF && Chara(unit)->mMotion0 != newest.motion0)
                    {
                        auto since = s_motionMismatchSince.emplace(id.Key(), NowMs()).first;
                        motionMismatchMs = NowMs() - since->second;
                    }
                    else
                        s_motionMismatchSince.erase(id.Key());
                    switch (enemy::CheckDyingPuppet(newest, atRest, hp, routine, Enemy(unit)->mSub, pos, mismatchMs,
                                                    motionMismatchMs))
                    {
                    case enemy::DyingFix::Settle:
                        if (s_corpsesSettled++ < 50)
                            enhanced::Log("coop: enemy: puppet slot %u's corpse plays motion 0x%04X (routine %u/%u step %u), the owner's "
                                         "rests in 0x%04X (routine %u/%u): driven from the owner's state from now on",
                                         id.slot, Chara(unit)->mMotion0, routine, Enemy(unit)->mSub,
                                         Enemy(unit)->mStep, newest.motion0, newest.routine, newest.sub);
                        s_corpseDriven.insert(id.Key());
                        s_motionMismatchSince.erase(id.Key());
                        WriteState(unit, newest, false);
                        skip = 1;
                        break;
                    case enemy::DyingFix::Recopy:
                    {
                        // The owner's has only just entered this death routine: this one starts it too
                        // (its first step draws the death's effects), and its own routines play it out.
                        // Once: a puppet that leaves it again (a burning zombie's went back to routine 1
                        // sub 2 the next frame) is copied as it was before.
                        bool fromStart = enemy::RecopyFromRoutineStart(routine, newest, ownerRoutineAgeMs) &&
                                         s_recopiedFromStart.insert(id.Key()).second;
                        if (s_dyingRecopies++ < 50)
                            enhanced::Log("coop: enemy: puppet slot %u %s here (routine %u sub %u hp %d); the owner's is dead "
                                         "(routine %u sub %u hp %d, for %u ms): its death state again%s",
                                         id.slot, hp > 0 ? "got back up" : "is still in another routine", routine,
                                         Enemy(unit)->mSub, hp, newest.routine, newest.sub, newest.hp,
                                         ownerRoutineAgeMs == 0xFFFFFFFFu ? 0u : ownerRoutineAgeMs,
                                         fromStart ? ", from the routine's first step" : "");
                        EnemyState copy = newest;
                        if (fromStart)
                            copy.sub = 0;
                        WriteState(unit, copy, false);
                        Enemy(unit)->mStep = 0;
                        s_dyingMismatchSince.erase(id.Key());
                        // M14: the owner's corpse rests already: keep this one on its state (its own
                        // death routine from step 0 would play the fall again).
                        if (atRest && !fromStart)
                        {
                            s_corpseDriven.insert(id.Key());
                            s_motionMismatchSince.erase(id.Key());
                            skip = 1;
                        }
                        break;
                    }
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
                            Chara(unit)->mPos[i] = newest.pos[i];
                        WriteRotation(unit, newest);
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

    uint32_t __fastcall Hook_EnemyOnHit2(uint8_t* unit, void* /*edx*/, uint8_t* attacker, float* hitPos, HitInfo* info)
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
            h.source = info->mMelee != 0 ? combat::HitSource::Melee
                       : attacker == LocalUnit()          ? combat::HitSource::Shot
                                                          : combat::HitSource::Projectile;
            h.target = id;
            h.level = info->mLevel;
            h.weapon = info->mWeapon;
            h.extra1 = info->mExtra1;
            h.extra2 = info->mExtra2;
            for (int i = 0; i < 3; i++)
            {
                h.hitPos[i] = hitPos != nullptr ? hitPos[i] - Chara(unit)->mPos[i] : 0.0f;
                h.attackerPos[i] = attacker != nullptr ? Chara(attacker)->mPos[i] : 0.0f;
            }
            h.attackerYaw = attacker != nullptr ? YawOf(attacker) : 0.0f;
            s_es->SendEnemyHit(h, s_out);
            Flush();
            s_hitsToOwner++;
            // The owner decides the damage; the shooter still sees blood where the shot landed
            // (the zombie's +0x8C does the same, 0x4203D6), at once. The owner's other hit effects
            // come as HitEffect, and so do all of a class whose +0x8C draws its own (effect_glue.cpp).
            int type = UnitType(unit);
            if (hitPos != nullptr && type >= 0 && combat::DrawsGenericBlood(static_cast<uint8_t>(type)))
                Enemy(unit)->enemyDispEffectDamage(hitPos, 0, h.weapon);
            enhanced::Log("coop: enemy: our hit on slot %u (weapon %u level %d) sent to the room owner", id.slot, h.weapon, h.level);
        });
        if (route == enemy::HitRoute::ApplyLocal)
            return CallEnemyDamage(unit, attacker, hitPos, info);
        return 0;
    }

    // Ammo and reloads of the puppet's bag are the other PC's (BagState brings them); while this player
    // spectates, the spectated unit's (its shots are replays too).
    ::game::chara::cBaggage* PuppetBag()
    {
        auto puppet = PuppetUnit();
        if (puppet == nullptr && enhanced::coop::StorySpectating())
            puppet = LocalUnit();
        auto items = ::game::chara::sItem::m_instance;
        if (puppet == nullptr || items == nullptr)
            return nullptr;
        auto vt = ReadAt<uintptr_t>(puppet, 0);
        int c = vt == ::game::chara::uPlayerBase::kBillyVtable || vt == ::game::chara::uPlayerBase::kBillyDemoVtable ? 1 : 0;
        return &items->mBags[c];
    }

    uint32_t __fastcall Hook_UseBulletNum(::game::chara::cBaggage* bag, void* /*edx*/, ::game::chara::uCharaBase* unit, uint32_t n)
    {
        if (s_es != nullptr && bag != nullptr && bag == PuppetBag())
        {
            s_ammoBlocked++;
            int32_t eq = bag->mEquipped;
            return eq >= 0 && eq < 6 ? static_cast<uint16_t>(bag->mSlots[eq].mAmount) : 0xFFFF;
        }
        return bag->UseBulletNum(unit, n);
    }

    uint32_t __fastcall Hook_ReloadBullet(::game::chara::cBaggage* bag, void* /*edx*/)
    {
        if (s_es != nullptr && bag != nullptr && bag == PuppetBag())
        {
            s_ammoBlocked++;
            return 1;
        }
        return bag->ReloadBullet();
    }

    // The Centurion's (0x3A) update (0x487CE0) calls 0x4861C0 at 0x487F8E, which reads its motion
    // event table 0xD809B8[motion] (20 entries; motion 1 and 2 have events). A puppet's layer-0
    // motion (+0x4A4) can be outside it (0xFFFF until a motion plays: the motion setter behind
    // 0x521AC0 refuses one while the unit has no model, M6e), and the update reads the table there:
    // the Billy PC crashed there at the Centurion's spawn after sh1d T15 (M9, read 0x3E318000 at
    // 0x4862DD). The owner always plays a motion from its routines. Outside the table nothing is read.
    constexpr uintptr_t kDispMotionEffect = 0x4861C0, kDispMotionEffectCall = 0x487F8E;
    constexpr uint16_t kCenturionMotionCount = 20;
    using UnitFastFn = void(__fastcall*)(void* unit);
    uint32_t s_centurionGuardLogMs;

    void __fastcall Hook_DispMotionEffect(uint8_t* unit)
    {
        uint16_t motion = unit != nullptr ? Chara(unit)->mMotion0 : 0xFFFF;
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
        reinterpret_cast<UnitFastFn>(kDispMotionEffect)(unit);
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
        uint8_t* controlled = PlayerUnit(true);
        uint8_t* partner = PlayerUnit(false);
        int type = unit != nullptr ? UnitType(unit) : -1;
        enemy::TargetRule rule;
        if (unit == nullptr || controlled == nullptr || partner != nullptr || !enemy::TargetRuleOf(type, rule))
        {
            reinterpret_cast<UnitFastFn>(g.choice)(unit);
            return;
        }
        uint32_t& word = Enemy(unit)->mAttr[rule.word];
        uint32_t attr = word;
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
                         Enemy(unit)->mRoutine, Enemy(unit)->mSub,
                         (attr & rule.rebecca) ? "Rebecca" : "Billy", rule.word, attr, charId, s_targetGuarded);
        }
        word = attr & ~drop;
        reinterpret_cast<UnitFastFn>(g.choice)(unit);
        word |= drop;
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

    // A grabbing enemy this PC runs asks each frame whether its target struggles (uEnemyBase::enemyLeverCheck;
    // every call site is patched). For the other player's puppet the game rolls the AI partner's struggle by
    // HP (one frame in 4 above 100 HP), so a dog let that player go after ~1.8 s and a pin could never kill
    // it. Now the answer is that player's own presses (puppet_struggle.h): a pin holds the remote player until
    // it struggles free, or the pin's end bites it dead on its own PC, as in single player.
    uint32_t s_struggleAsks, s_struggleYes, s_struggleLastAskMs;

    bool __fastcall Hook_EnemyLeverCheck(::game::chara::uEnemyBase* enemy, void* /*edx*/, ::game::chara::uCharaBase* target)
    {
        if (s_es == nullptr || target == nullptr || reinterpret_cast<uint8_t*>(target) != PuppetUnit())
            return enemy->enemyLeverCheck(target);
        bool yes = enhanced::coop::PuppetStruggles();
        s_struggleAsks++;
        s_struggleYes += yes ? 1 : 0;
        uint32_t now = NowMs();
        if (now - s_struggleLastAskMs >= 3000)
        {
            EnemyNetId id;
            int type = 0;
            bool known = EnemyIdOf(reinterpret_cast<const uint8_t*>(enemy), id, &type);
            enhanced::Log("coop: enemy: slot %d (type 0x%02X, routine %u/%u) holds the remote player: its struggles are that player's presses "
                "(%u received, %u of %u asks so far)",
                known ? id.slot : -1, type, enemy->mRoutine, enemy->mSub, enhanced::coop::PuppetStrugglesReceived(), s_struggleYes, s_struggleAsks);
        }
        s_struggleLastAskMs = now;
        return yes;
    }

    // The weight of a struggle (uEnemyBase::getLeverCheckConutBias): for the puppet, the remote player's own (a gamepad's,
    // and the Cerberus pin's half in Danger, which the game gives only the controlled player).
    float __fastcall Hook_GetLeverCheckConutBias(::game::chara::uEnemyBase* enemy, void* /*edx*/, ::game::chara::uCharaBase* target)
    {
        if (s_es == nullptr || target == nullptr || reinterpret_cast<uint8_t*>(target) != PuppetUnit())
            return enemy->getLeverCheckConutBias(target);
        bool pin = reinterpret_cast<uintptr_t>(_ReturnAddress()) == ::game::chara::uEnemy2a::kPinOtherWeightReturn;
        return enhanced::coop::PuppetStruggleWeight(::game::chara::uEnemyBase::padStruggleWeight, pin);
    }

    // An enemy this PC runs reads its target's think state or sub (cPlayerThink::getStatus / sub through the
    // target's think; every call in the enemy code is patched): a Hunter's follow-up blow wants the player in a
    // damage state, a zombie leaves a player another zombie holds (2/6) alone, a Lurker swallows only a player
    // not in one. The puppet's own think state is put back after every hit (EnemyPlayerDamage), so it always
    // read 0 here: for the puppet the answer is the remote player's state from its last PlayerState.
    uint32_t s_thinkReads, s_thinkLogMs;

    ::game::chara::cPlayerThink* PuppetThink()
    {
        auto u = PuppetUnit();
        return u != nullptr ? Player(u)->mpThink : nullptr;
    }

    bool RemoteThinkFor(const ::game::chara::cPlayerThink* think, int& state, int& sub)
    {
        if (s_es == nullptr || think == nullptr || think != PuppetThink() || !enhanced::coop::RemoteThinkState(state, sub))
            return false;
        s_thinkReads++;
        uint32_t now = NowMs();
        if ((state != think->mState || sub != think->mSub) && now - s_thinkLogMs >= 5000)
        {
            s_thinkLogMs = now;
            enhanced::Log("coop: enemy: an enemy here reads the remote player's think state %d/%d (the puppet's own %d/%d; %u reads so far)", state, sub,
                          think->mState, think->mSub, s_thinkReads);
        }
        return true;
    }

    int __fastcall Hook_GetStatus(::game::chara::cPlayerThink* think)
    {
        int state, sub;
        return RemoteThinkFor(think, state, sub) ? state : think->getStatus();
    }

    int __fastcall Hook_GetAction(::game::chara::cPlayerThink* think)
    {
        int state, sub;
        return RemoteThinkFor(think, state, sub) ? sub : think->getAction();
    }

    // A Lurker this PC runs reels in its target with uEnemy30::pull (7 a frame while its tongue is out of reach).
    // On the remote player's puppet the network position undoes it the next frame, so that player was never
    // pulled in, and the frog waited at sub 7 step 2 for it forever (night 3). The pull goes to that player's
    // PC (GrabEvent::pull), which moves its own player the same way. Called from a trampoline at the three call
    // sites with the arguments in place (the reference is the caller's, which the game releases).
    uint32_t s_pullsSent, s_pullSendLogMs;

    void __cdecl ObserveLurkerPull(uint8_t* frog, const ::game::chara::uEnemy30::UnitRef* target, float distance)
    {
        if (s_es == nullptr || target == nullptr || distance <= 0.0f || reinterpret_cast<uint8_t*>(target->mpUnit) != PuppetUnit())
            return;
        enhanced::Guarded([&]
        {
            EnemyNetId id;
            int type = 0;
            if (!EnemyIdOf(frog, id, &type) || !s_es->RunsAi(id.room))
                return;
            combat::GrabEvent g;
            g.target = PeerChar();
            g.enemyType = static_cast<uint8_t>(type);
            g.enemy = id;
            g.phase = combat::kGrabNoPhase;
            float tenths = distance * 10.0f + 0.5f;
            g.pull = static_cast<uint16_t>(tenths < 65535.0f ? tenths : 65535.0f);
            s_es->SendGrab(g, s_out);
            Flush();
            s_pullsSent++;
            uint32_t now = NowMs();
            if (now - s_pullSendLogMs >= 2000)
                enhanced::Log("coop: enemy: slot %u (type 0x%02X) pulls the remote player %.1f: sent (%u so far)", id.slot, type, distance, s_pullsSent);
            s_pullSendLogMs = now;
        });
    }

    // Executable memory for the routine thunk trampolines.
    uint8_t* s_arena;
    size_t s_arenaUsed;

    // Patches every `call target` (E8 rel32) in the game's code (or in [begin, end)) to `hook`. Returns the count.
    int PatchAllCalls(uintptr_t target, void* hook, uintptr_t begin = 0x401000, uintptr_t end = 0xC50000)
    {
        int n = 0;
        for (uintptr_t p = begin; p + 5 < end; p++)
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
            auto slot = reinterpret_cast<uintptr_t*>(d.vtable + kVtOnHit2);
            if (*slot != d.damage)
            {
                Log("coop: enemy: vtable 0x%08X +0x8C is 0x%08X, not 0x%08X; not hooked", static_cast<unsigned>(d.vtable),
                    static_cast<unsigned>(*slot), static_cast<unsigned>(d.damage));
                continue;
            }
            s_damageOrig[d.vtable] = reinterpret_cast<EnemyDamageFn>(d.damage);
            void* hook = reinterpret_cast<void*>(&Hook_EnemyOnHit2);
            slots += WriteMemory(slot, &hook, sizeof(hook)) ? 1 : 0;
        }
        int centurion = 0;
        {
            auto p = reinterpret_cast<const uint8_t*>(kDispMotionEffectCall);
            int32_t rel;
            std::memcpy(&rel, p + 1, 4);
            if (p[0] == 0xE8 && kDispMotionEffectCall + 5 + rel == kDispMotionEffect)
            {
                uint8_t code[5] = {0xE8};
                int32_t newRel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&Hook_DispMotionEffect) - (kDispMotionEffectCall + 5));
                std::memcpy(code + 1, &newRel, 4);
                centurion = WriteMemory(reinterpret_cast<void*>(kDispMotionEffectCall), code, 5) ? 1 : 0;
            }
            else
                Log("coop: enemy: unexpected code at 0x%08X; the Centurion's motion events not guarded", static_cast<unsigned>(kDispMotionEffectCall));
        }
        int queenLeech = 0;
        {
            auto slot = reinterpret_cast<uintptr_t*>(kQueenLeechVtable + kVtOnUpdate);
            if (*slot == kQueenLeechOnUpdate)
            {
                void* hook = reinterpret_cast<void*>(&Hook_QueenLeechOnUpdate);
                queenLeech = WriteMemory(slot, &hook, sizeof(hook)) ? 1 : 0;
                auto sub = reinterpret_cast<uintptr_t*>(kQueenLeechVtable + kVtAnimSetSub);
                auto hit = reinterpret_cast<uintptr_t*>(kQueenLeechVtable + kVtCheckObjAtari);
                if (*sub == kQlAnimSetSub && *hit == kQlCheckObjAtari)
                {
                    void* h1 = reinterpret_cast<void*>(&Hook_QlAnimSetSub);
                    void* h2 = reinterpret_cast<void*>(&Hook_QlCheckObjAtari);
                    queenLeech += (WriteMemory(sub, &h1, sizeof(h1)) ? 1 : 0) + (WriteMemory(hit, &h2, sizeof(h2)) ? 1 : 0);
                }
            }
            else
                Log("coop: enemy: vtable 0x%08X +0xA4 is 0x%08X, not 0x%08X; the Queen Leech isn't puppeted", static_cast<unsigned>(kQueenLeechVtable),
                    static_cast<unsigned>(*slot), static_cast<unsigned>(kQueenLeechOnUpdate));
        }
        int bat = 0;
        {
            auto slot = reinterpret_cast<uintptr_t*>(::game::chara::uEnemy35::kVtable + kVtOnUpdate);
            void* hook = reinterpret_cast<void*>(&Hook_BatUpdate);
            if (*slot == ::game::chara::uEnemy35::kUpdate)
                bat = WriteMemory(slot, &hook, sizeof(hook)) ? 1 : 0;
            else
                Log("coop: enemy: vtable 0x%08X +0xA4 is 0x%08X; the small bats aren't puppeted", static_cast<unsigned>(::game::chara::uEnemy35::kVtable),
                    static_cast<unsigned>(*slot));
        }
        // The Lurker's pulls (ObserveLurkerPull): push ecx; push [esp+0x18] (distance); lea eax,[esp+0xC] (the
        // reference); push eax; push ecx; call; add esp,0xC; pop ecx; jmp pull. The callee sees its stack as before.
        int pulls = 0;
        {
            Emitter e(s_arena + s_arenaUsed, 4096 - s_arenaUsed, reinterpret_cast<uintptr_t>(s_arena + s_arenaUsed));
            e.Push(enhanced::x86::Ecx);
            e.PushEspDisp(0x18);
            const uint8_t leaEax[4] = {0x8D, 0x44, 0x24, 0x0C};
            e.Bytes(leaEax, sizeof(leaEax));
            e.Push(enhanced::x86::Eax);
            e.Push(enhanced::x86::Ecx);
            e.Call(reinterpret_cast<uintptr_t>(&ObserveLurkerPull));
            e.AddEsp(0xC);
            e.Pop(enhanced::x86::Ecx);
            e.Jmp(::game::chara::uEnemy30::kPull);
            if (!e.Overflowed())
            {
                uintptr_t tramp = e.Start();
                s_arenaUsed += (e.Size() + 15) & ~static_cast<size_t>(15);
                FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(tramp), e.Size());
                for (uintptr_t call : ::game::chara::uEnemy30::kPullCalls)
                {
                    auto p = reinterpret_cast<const uint8_t*>(call);
                    int32_t rel;
                    std::memcpy(&rel, p + 1, 4);
                    if (p[0] != 0xE8 || call + 5 + rel != ::game::chara::uEnemy30::kPull)
                    {
                        Log("coop: enemy: unexpected code at 0x%08X; the Lurker's pull there isn't sent", static_cast<unsigned>(call));
                        continue;
                    }
                    uint8_t code[5] = {0xE8};
                    int32_t newRel = static_cast<int32_t>(tramp - (call + 5));
                    std::memcpy(code + 1, &newRel, 4);
                    pulls += WriteMemory(reinterpret_cast<void*>(call), code, 5) ? 1 : 0;
                }
            }
        }
        int target = PatchTargetGuard<0>() + PatchTargetGuard<1>();
        int ammo = PatchAllCalls(kUseBulletNum, reinterpret_cast<void*>(&Hook_UseBulletNum));
        int reload = PatchAllCalls(kReloadBullet, reinterpret_cast<void*>(&Hook_ReloadBullet));
        int struggles = PatchAllCalls(::game::chara::uEnemyBase::kTargetStruggles, reinterpret_cast<void*>(&Hook_EnemyLeverCheck));
        int weights = PatchAllCalls(::game::chara::uEnemyBase::kStruggleWeight, reinterpret_cast<void*>(&Hook_GetLeverCheckConutBias));
        int states = PatchAllCalls(::game::chara::cPlayerThink::kGetStatus, reinterpret_cast<void*>(&Hook_GetStatus), ::game::chara::uEnemyBase::kCodeBegin,
                                   ::game::chara::uEnemyBase::kCodeEnd);
        int subs = PatchAllCalls(::game::chara::cPlayerThink::kGetAction, reinterpret_cast<void*>(&Hook_GetAction), ::game::chara::uEnemyBase::kCodeBegin,
                                 ::game::chara::uEnemyBase::kCodeEnd);
        namespace queen01 = ::game::chara::queen01;
        bool queen1 = RedirectBranch(queen01::uEnemy46::kSetTargetInBeforeMain, kCallRel32, queen01::uEnemy46::kSetTarget,
                                     CodeAddress(&Hook_Queen1SetTarget));
        Log("coop: enemy: routine thunks hooked %d/5, damage slots %d/%d, ammo call sites %d, reload call sites %d, Centurion motion events %d/1, "
            "Queen Leech update, sub-motions and spit hit test %d/3, small bat update %d/1, target guards %d/2, struggle checks %d/22, "
            "struggle weights %d/27, target think state reads %d/32 and sub reads %d/15, Lurker pulls %d/3, Queen Leech 1 target pick %d/1",
            thunks, slots, total, ammo, reload, centurion, queenLeech, bat, target, struggles, weights, states, subs, pulls, queen1 ? 1 : 0);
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

    void EnemySetLocalCharacter(uint8_t character)
    {
        if (s_es != nullptr)
            s_es->SetLocalCharacter(character);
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
            if (m.type == static_cast<uint16_t>(combat::CombatMessage::HitEffect))
            {
                enhanced::coop::EffectOnHitEffect(m.payload);
                continue;
            }
            if (m.type == static_cast<uint16_t>(combat::CombatMessage::EffectSpawn))
            {
                enhanced::coop::EffectOnEffectSpawn(m.payload);
                continue;
            }
            uint32_t restarts = s_es->Stats().restartsReceived;
            if (!s_es->OnMessage(m.type, m.payload, now, s_apply, s_out))
                Log("coop: enemy: message 0x%03X (%zu bytes) malformed", m.type, m.payload.size());
            else if (s_es->Stats().restartsReceived != restarts)
                Log("coop: enemy: the other PC's enemy sync started anew: its hit, shot and state seqs start again here");
        }
    }

    int s_selfSpectateOffFrames, s_peerSpectateOffFrames; // playable frames each player hasn't spectated
    bool s_resumeAfterReload; // EnemyHoldForReload kept states: put them back at the next playable frame

    // Test (bot CoopTest 17): our player's HP floor, checked every playable frame, and a struggle.
    int s_keepHpMin, s_keepHpSet;
    uint32_t s_keepHpCount, s_keepHpLogMs;
    bool s_struggle;
    uint32_t s_struggleFrame, s_strugglePresses, s_struggleLogMs;

    // Test: while our player is in a damage state (think state 2: a Cerberus's pin, a zombie's grab) the
    // bot input path mashes Space and E, a key every other frame, as a player shaking the enemy off. A dog's
    // pin nobody shakes off ends in its kill (group 1 index 5: life 0 at any HP, vanilla), which no HP
    // floor stops: before this every long fight test ended in a game over.
    static void Struggle(uint32_t now)
    {
        auto local = s_struggle ? LocalUnit() : nullptr;
        auto think = local != nullptr ? Player(local)->mpThink : nullptr;
        if (think == nullptr || think->mState != 2)
            return;
        if ((s_struggleFrame++ & 1) != 0)
            return;
        static const uint8_t kKeys[2] = {0x39, 0x12}; // DIK_SPACE, DIK_E
        enhanced::BotTestPressKeys(&kKeys[(s_struggleFrame >> 1) & 1], 1, 1);
        s_strugglePresses++;
        if (now - s_struggleLogMs >= 2000)
        {
            s_struggleLogMs = now;
            Log("coop: enemy: test: our player struggles (think %d/%d, %u presses so far)", think->mState, think->mSub, s_strugglePresses);
        }
    }

    static void KeepHp(uint32_t now)
    {
        auto local = s_keepHpSet > 0 ? LocalUnit() : nullptr;
        if (local == nullptr)
            return;
        int32_t hp = Chara(local)->mLife;
        if (hp <= 0 || hp >= s_keepHpMin)
            return; // a dying player is left to its death
        Chara(local)->mLife = s_keepHpSet;
        s_keepHpCount++;
        if (now - s_keepHpLogMs >= 1000)
        {
            s_keepHpLogMs = now;
            Log("coop: enemy: test: our player's hp %d -> %d (kept up %u times)", hp, s_keepHpSet, s_keepHpCount);
        }
    }

    // The live units this PC runs (owner, or alone): one that fell out of the world goes back home (enemy_fall.h).
    static void GuardFalls()
    {
        if (s_localRoom == enemy::kNoRoom)
            return;
        ForEachEnemy(s_localRoom, [](uint8_t* unit, const EnemyNetId& id, int type)
        {
            if (s_es->IsPuppet(id) || Chara(unit)->mLife <= 0)
                return;
            uint32_t routine = Enemy(unit)->mRoutine;
            if (routine == 0 || routine >= 4)
                return;
            float quat[4];
            for (int i = 0; i < 4; i++)
                quat[i] = Chara(unit)->mQuat[i];
            int32_t variant = type == kSpiderType ? Spider(unit)->mSurface : -1;
            auto v = s_fall.Check(id.Key(), Chara(unit)->mPos, quat, variant, static_cast<uint8_t>(routine),
                                  static_cast<uint8_t>(Enemy(unit)->mSub), Chara(unit)->mMotion0);
            if (v != enemy::FallGuard::Verdict::Restore)
                return;
            const auto* t = s_fall.Find(id.Key());
            if (t == nullptr)
                return;
            char trail[480];
            size_t n = 0;
            trail[0] = '\0';
            for (uint32_t i = 0; i < 8 && n < sizeof(trail) - 64; i++)
            {
                const auto* smp = s_fall.Back(*t, i);
                if (smp == nullptr)
                    break;
                n += static_cast<size_t>(std::snprintf(trail + n, sizeof(trail) - n, " (%.0f, %.0f, %.0f) r%u/%u m%04X;", smp->pos[0], smp->pos[1],
                                                       smp->pos[2], smp->routine, smp->sub, smp->motion));
            }
            s_fallRestores++;
            Log("coop: enemy: slot %u (type 0x%02X, routine %u/%u step %u, hp %d) fell out of the world at (%.0f, %.0f, %.0f), %.0f under "
                "its ground: back home at (%.0f, %.0f, %.0f) (%u so far); last frames:%s",
                id.slot, type, routine, Enemy(unit)->mSub, Enemy(unit)->mStep, Chara(unit)->mLife, Chara(unit)->mPos[0], Chara(unit)->mPos[1],
                Chara(unit)->mPos[2], t->ground - Chara(unit)->mPos[1], t->home[0], t->home[1], t->home[2], s_fallRestores, trail);
            for (int i = 0; i < 3; i++)
                Chara(unit)->mPos[i] = t->home[i];
            for (int i = 0; i < 4; i++)
                Chara(unit)->mQuat[i] = t->homeQuat[i];
            if (type == kSpiderType && enhanced::coop::game::ValidSpiderSurface(static_cast<uint8_t>(t->homeVariant)))
                Spider(unit)->mSurface = t->homeVariant;
            float zero[4] = {};
            std::memcpy(Enemy(unit)->mVelocity, zero, sizeof(zero));
            Enemy(unit)->setRoutine(1, 0, 0, 0);
        });
    }

    void EnemyDebugKeepHp(int min, int set, bool struggle)
    {
        s_keepHpMin = min;
        s_keepHpSet = set;
        s_struggle = struggle;
        Log("coop: enemy: test: our player's hp %s; %s", set > 0 ? "kept up" : "no longer kept up",
            struggle ? "it struggles in a damage state" : "no struggle");
        if (set > 0)
            Log("coop: enemy: test: below %d it goes back to %d", min, set);
    }

    // Playable frames, while the shared state is synced (after SyncOnPlayable's own step).
    void EnemyOnPlayable(uint16_t localRoom)
    {
        if (!Opt().enemies)
            return;
        bool ran = Guarded([&]
        {
            bool fresh = s_es == nullptr;
            if (fresh)
                Create();
            uint32_t now = NowMs();
            KeepHp(now);
            Struggle(now);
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
            auto peerRoomNow = [&]
            {
                int peer = RemotePlayerRoom();
                uint16_t peerRoom = peer >= 0 && peer < sync::kRoomCount ? static_cast<uint16_t>(peer) : enemy::kNoRoom;
                if (peerRoom != s_peerRoom)
                {
                    s_peerRoom = peerRoom;
                    s_es->SetRoom(s_es->Peer(), peerRoom, now, s_out, s_apply);
                }
            };
            // A guest's sync that starts in the game (it joined or rejoined from the title: its units come
            // from the host's save record, in their spawn state) learns the host's room first: in a shared
            // room it runs (the host spectating), it then waits for the host's hand-off (EnterRoom) instead
            // of taking its record-built units for the truth. sh2a's Centurion after a guest rejoin in
            // split 5: routine 0, no motion, inert on both PCs. The host's sync keeps its own room first
            // (it runs the room, then hands it over when it learns the guest is there).
            if (fresh && !IsHost())
                peerRoomNow();
            if (localRoom != s_localRoom)
            {
                s_localRoom = localRoom;
                s_aiHeldEnteringLogged.clear();
                s_dyingCopied.clear();
                s_spiderDeathHeld.clear();
                s_fall.Clear();
        s_dyingMismatchSince.clear();
        s_ownerDeathRoutine.clear();
        s_recopiedFromStart.clear();
        s_motionMismatchSince.clear();
        s_corpseDriven.clear();
        s_dyingCopiedAt.clear();
        s_corpseSnapped.clear();
                s_bindFailed.clear();
                s_es->SetRoom(s_es->Self(), localRoom, now, s_out, s_apply);
            }
            peerRoomNow();
            applySpectating(false);
            if (s_resumeAfterReload)
            {
                s_resumeAfterReload = false;
                char code[16];
                enhanced::FormatRoomCode(s_es->LocalRoom(), code);
                bool resumed = s_es->ResumeAfterReload(now, s_apply);
                Log("coop: enemy: after the load in %s: %s", code, resumed ? "this PC still runs its AI: the units take the states kept before it"
                                                                           : "the kept states dropped (another room, or the other PC runs it now)");
            }
            PopInbox(now);
            s_es->Update(now, s_out, s_apply);
            ApplyAll();
            UpdateShotReplay();
            GuardFalls();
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
                    "takeovers %u (timeouts %u) hand-offs %u | event frames %u | speeds %u",
                    ModeName(s_es->Mode()), st.batchesSent, st.statesReceived, st.statesStale, s_puppetFrames, s_holdFrames,
                    s_dyingCopies, s_dyingRecopies, s_corpseSnaps, s_corpsesSettled, s_hitsToOwner, s_hitsApplied, s_hitsDropped, s_playerHitsSent, s_playerHitsApplied, s_shotsSent,
                    s_shotsPlayed, s_ammoBlocked, st.takeovers, st.takeoverTimeouts, st.handoffsSent, s_eventFrames, s_speedWrites);
                if (s_leechSent + s_leechReceived != 0)
                    Log("coop: enemy: leech pieces sent %u received %u applied %u; leeches made for the owner's %u (failed %u), parked %u", s_leechSent, s_leechReceived, s_leechApplied, s_leechesMade, s_leechMakeFailed, s_leechesParked);
                EffectLogSummary();
                if (s_bossSent + s_bossReceived + s_bossPuppetFrames != 0)
                    Log("coop: enemy: boss state sent %u received %u applied %u, Queen Leech puppet frames %u; sub-motions sent %u applied %u "
                        "swallowed %u, spits sent %u played %u",
                        s_bossSent, s_bossReceived, s_bossApplied, s_bossPuppetFrames, s_qlSubsSent, s_qlSubsApplied, s_qlSubsSwallowed,
                        s_qlSpitsSent, s_qlSpitsPlayed);
            }
        });
        if (!ran)
        {
            // A fault caught mid-frame (ES-8): a hit being applied left the damage hooks letting everything through,
            // and this frame's queued work would run again next frame on top of the next one's.
            s_fromNetwork = false;
            s_apply.Clear();
        }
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


    // A script thread's room is the base room (tr06), the local room the variant the scene shows (tr1e after
    // Movie 2): the guest's EventProcWait 30 in tr06 T10 took the game's own test on its puppets, whose life
    // isn't the owner's, and waited past the host's 30 s hold of Movie 8 (Dec 2026).
    bool ThreadRoomIsLocal(uint16_t room)
    {
        return room != enemy::kNoRoom && s_localRoom != enemy::kNoRoom && (room == s_localRoom || static_cast<int>(room) == enhanced::BaseRoom(s_localRoom));
    }

    int EnemyEventProcDead(uint16_t room)
    {
        if (s_es == nullptr || !ThreadRoomIsLocal(room))
            return -1;
        int result = -1;
        Guarded([&]
        {
            auto arrange = ::game::arrange::sArrange::m_instance;
            auto gc = ::game::chara::sGameChara::m_instance;
            if (arrange == nullptr || gc == nullptr)
                return;
            bool anyPuppet = false, allDead = true;
            for (int i = 0; i < 3; i++)
            {
                int node = arrange->getUID_AreaEnemyOffset(room, i);
                if (node < 0)
                    continue;
                auto unit = reinterpret_cast<uint8_t*>(gc->getInfoUID(node));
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
                    alive = Chara(unit)->animIsPlaying() != 0;
                if (alive)
                    allDead = false;
            }
            if (anyPuppet)
                result = allDead ? 1 : 0;
        });
        return result;
    }

    // EventProcWait 23 (0x583ED0, pl18 T2) passes once the Queen Leech (arrange type 0x47 id 0 of the
    // thread's room, 0x40FFC0) has HP < 2. A puppet's HP is the owner's only once an owner state played
    // (WriteState): a guest that had just loaded the record (a rejoin) read the new unit's 0, passed at
    // once and played Demo 124, the leech's defeat, which then pulled the host in too (Dec 2026).
    int EnemyEventProcLeechLow(uint16_t room)
    {
        // Connected, but the enemy sync isn't on yet (a guest's load of the record, before its game resumes
        // with the host's): who owns the leech isn't known, nor its HP. The thread got here that early by
        // going on where the host's run was (story_glue, RunsInProgress).
        if (s_es == nullptr)
            return Opt().enemies && GetConfig().session && net::GetState() == net::State::Connected ? 0 : -1;
        if (!ThreadRoomIsLocal(room))
            return -1;
        int result = -1;
        Guarded([&]
        {
            auto arrange = ::game::arrange::sArrange::m_instance;
            auto gc = ::game::chara::sGameChara::m_instance;
            if (arrange == nullptr || gc == nullptr)
                return;
            int node = arrange->getUID_AreaType(room, static_cast<uint8_t>(kQueenLeechType), 0);
            auto unit = node >= 0 ? reinterpret_cast<uint8_t*>(gc->getInfoUID(node)) : nullptr;
            EnemyNetId id;
            if (unit == nullptr || !EnemyIdOf(unit, id) || !s_es->IsPuppet(id))
                return;
            EnemyState st;
            result = s_es->Newest(id, st) && st.hp < 2 ? 1 : 0;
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
                h.enemyPos[i] = Chara(a)->mPos[i];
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
            int32_t hp = Chara(u)->mLife;
            auto think = Player(u)->mpThink;
            int32_t st[3] = {};
            if (think != nullptr)
            {
                st[0] = think->mState;
                st[1] = think->mSub;
                st[2] = think->mStep;
            }
            s_fromNetwork = true;
            result = static_cast<int>(
                Player(u)->onHit(attacker, hitPos, group, index, static_cast<uint32_t>(reinterpret_cast<uintptr_t>(attacker))));
            s_fromNetwork = false;
            Chara(u)->mLife = hp;
            if (think != nullptr && (think->mState != st[0] || think->mSub != st[1]))
                think->setRoutine(st[0], st[1], st[2]);
            Log("coop: enemy: slot %s (type 0x%02X) hit the remote player (group %u index %u, puppet result %d): sent to its PC", IdText(id).s,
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
            Log("coop: enemy: slot %s grab phase %u damage %d on the remote player: sent", IdText(id).s, phase, damage);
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
            s_spiderDeathHeld.clear();
            s_fall.Clear();
        s_dyingMismatchSince.clear();
        s_ownerDeathRoutine.clear();
        s_recopiedFromStart.clear();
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

    void EnemyHoldForReload()
    {
        if (s_es == nullptr || !Opt().enemies)
            return;
        Guarded([&]
        {
            size_t n = s_es->HoldForReload();
            s_resumeAfterReload = n > 0;
            if (n > 0)
            {
                char code[16];
                enhanced::FormatRoomCode(s_es->LocalRoom(), code);
                Log("coop: enemy: a load replaces our units while we run %s's AI: %zu live states kept for after it", code, n);
            }
        });
    }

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
            auto target = ownPlayer ? LocalUnit() : PlayerUnit(false);
            if (target == nullptr)
            {
                Log("coop: enemy: test hit: no %s", ownPlayer ? "player" : "partner");
                return;
            }
            uint8_t* best = nullptr;
            float bestD = 0;
            ForEachEnemy(UnitRoom(target), [&](uint8_t* unit, const EnemyNetId&, int)
            {
                if (Chara(unit)->mLife <= 0)
                    return;
                float dx = Chara(unit)->mPos[0] - Chara(target)->mPos[0];
                float dz = Chara(unit)->mPos[2] - Chara(target)->mPos[2];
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
            // A grab row (kinds 5..9) starts a damage state that its enemy drives (setLeverFlag, the HP it
            // takes, the release); an enemy that isn't grabbing never does, and the player stayed held at
            // its HP (think 2/6, motion 0xC0, coll 0x100) until a room change. The test plays the group's
            // plain hit instead (group 3 index 0). Group 3 index 7 (kind 17) is a death.
            int32_t kind = ::game::chara::uPlayerBase::reactionKind(static_cast<uint32_t>(group), static_cast<uint32_t>(index));
            if (kind < 0 || (kind >= 5 && kind <= 9))
            {
                Log("coop: enemy: test hit: group %d index %d is %s: a plain hit (group 3 index 0) instead", group, index,
                    kind < 0 ? "not in the reaction table" : "a grab, which only its enemy can drive");
                group = 3;
                index = 0;
            }            float pos[4] = {Chara(target)->mPos[0], Chara(target)->mPos[1] + 150.0f, Chara(target)->mPos[2], 0};
            uint32_t r = Player(target)->hit(best, pos, static_cast<uint32_t>(group), static_cast<uint32_t>(index),
                                             static_cast<uint32_t>(reinterpret_cast<uintptr_t>(best)));
            Log("coop: enemy: test hit: enemy at %.0f units hits %s (group %d index %d): result %u", std::sqrt(bestD),
                ownPlayer ? "our player" : "the partner", group, index, r);
        });
    }

    // Test (bot CoopTest 16): our player's hit on an enemy, through the enemy's damage entry (vtable +0x8C,
    // Hook_EnemyOnHit2) with the 0x18-byte HitInfo sWeapon::hit builds: on the owner it applies here, on the
    // other PC it goes to the owner as EnemyHit. The hit lands `height` units above the enemy's origin.
    void EnemyDebugShoot(int slot, int weapon, int level, bool melee, int height)
    {
        Guarded([&]
        {
            auto local = LocalUnit();
            if (local == nullptr)
                return;
            uint8_t* target = nullptr;
            float bestD = 0;
            ForEachEnemy(UnitRoom(local), [&](uint8_t* unit, const EnemyNetId& id, int)
            {
                if (slot >= 0 ? id.slot != slot || id.IsChild() : Chara(unit)->mLife <= 0)
                    return;
                float dx = Chara(unit)->mPos[0] - Chara(local)->mPos[0];
                float dz = Chara(unit)->mPos[2] - Chara(local)->mPos[2];
                float d = dx * dx + dz * dz;
                if (target == nullptr || d < bestD)
                {
                    target = unit;
                    bestD = d;
                }
            });
            if (target == nullptr)
            {
                Log("coop: enemy: test shot: no enemy %d in our room", slot);
                return;
            }
            HitInfo info = {};
            info.mLevel = level;
            info.mWeapon = static_cast<uint32_t>(weapon);
            info.mpAttacker = local;
            info.mMelee = melee ? 1 : 0;
            float pos[4] = {Chara(target)->mPos[0], Chara(target)->mPos[1] + static_cast<float>(height), Chara(target)->mPos[2], 0};
            int32_t before = Chara(target)->mLife;
            auto vt = ReadAt<void**>(target, 0);
            uint32_t r = reinterpret_cast<EnemyDamageFn>(vt[kVtOnHit2 / 4])(target, local, pos, &info);
            Log("coop: enemy: test shot: slot %d (type 0x%02X) at %.0f units, weapon %d level %d%s: result %u, hp here %d -> %d",
                Chara(target)->mArrangeSlot, UnitType(target), std::sqrt(bestD), weapon, level, melee ? " (melee)" : "", r,
                before, Chara(target)->mLife);
        });
    }

    // Test (bot CoopTest 18): moves enemy arrange slot `slot` of our room `dy` units up (down when negative), as a
    // fall through the floor would leave it: the fall guard (GuardFalls) on the PC that runs it must bring it back.
    void EnemyDebugDrop(int slot, int dy)
    {
        Guarded([&]
        {
            auto local = LocalUnit();
            uint8_t* target = local != nullptr ? FindEnemy(static_cast<uint16_t>(UnitRoom(local)), static_cast<uint16_t>(slot)) : nullptr;
            if (target == nullptr)
            {
                Log("coop: enemy: test drop: no enemy %d in our room", slot);
                return;
            }
            Chara(target)->mPos[1] += static_cast<float>(dy);
            Log("coop: enemy: test drop: slot %d moved %d units to y %.0f (%s here)", slot, dy, Chara(target)->mPos[1],
                s_es != nullptr && [&] { EnemyNetId id; return EnemyIdOf(target, id) && s_es->IsPuppet(id); }() ? "a puppet" : "run");
        });
    }

    void EnemyHealth(char* out, size_t size)
    {
        std::snprintf(out, size, "enemy inbox %zu (drops %u/%u) dying %zu leech %zu boss %zu ql %zu/%zu bindFailed %zu",
                      s_inbox.Count(), static_cast<unsigned>(s_inbox.Stats().droppedUnreliable),
                      static_cast<unsigned>(s_inbox.Stats().overflows), s_dyingCopied.size(), s_leech.size(), s_boss.size(),
                      s_qlOwner.size(), s_qlPuppet.size(), s_bindFailed.size());
    }
    // ---- Combat effects (effect_glue.cpp) ----

    bool EnemyEffectSource(const void* unit, EnemyEffectRef& ref, bool& fromPeerHit)
    {
        if (s_es == nullptr || unit == nullptr)
            return false;
        EnemyNetId id;
        int type = 0;
        if (!EnemyIdOf(static_cast<const uint8_t*>(unit), id, &type) || id.IsChild())
            return false;
        // Only an enemy this PC runs, with the other player there to see it (a puppet's damage
        // entry never runs: its hits are dropped or sent to the owner).
        if (s_peerRoom != id.room || !s_es->RunsAi(id.room))
            return false;
        ref.room = id.room;
        ref.slot = id.slot;
        ref.type = static_cast<uint8_t>(type);
        fromPeerHit = s_fromNetwork;
        return true;
    }

    void* EnemyEffectTarget(const EnemyEffectRef& ref)
    {
        if (s_es == nullptr || ref.room != s_localRoom || s_es->RunsAi(ref.room))
            return nullptr;
        uint8_t* found = nullptr;
        ForEachEnemy(ref.room, [&](uint8_t* unit, const EnemyNetId& id, int type)
        {
            if (!id.IsChild() && id.slot == ref.slot && type == ref.type)
                found = unit;
        });
        return found;
    }

    // By the units' own character ids (a spectator's controlled unit is the character it watches; Rebecca's chara
    // ids are 1..3, her costumes).
    uint8_t CharacterOf(uint8_t* unit) { return enemy::IsRebeccaCharId(LocalCharId(unit)) ? enemy::kRebecca : enemy::kBilly; }

    uint32_t EnemyEffectCharOf(const void* unit)
    {
        if (unit == nullptr || (unit != PlayerUnit(true) && unit != PlayerUnit(false)))
            return 0;
        return CharacterOf(static_cast<uint8_t*>(const_cast<void*>(unit)));
    }

    void* EnemyEffectPlayer(uint32_t character)
    {
        for (bool controlled : {true, false})
        {
            uint8_t* unit = PlayerUnit(controlled);
            if (unit != nullptr && character != 0 && CharacterOf(unit) == character)
                return unit;
        }
        return nullptr;
    }

    void EnemyPostCombat(uint16_t type, std::vector<uint8_t> payload)
    {
        if (s_es != nullptr)
            s_out.reliable.push_back(sync::OutMessage{type, std::move(payload)});
    }
}
