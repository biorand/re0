// Co-op: combat effects that the other PC should see too (the wiki's Co-op page, "Test session fixes (16 Dec
// 2026)", Combat effects).
//
// Hit effects: an enemy draws its hit effects (blood, sparks, the zombie's fire and acid) from inside its damage
// entry (vtable +0x8C), and that runs only on the PC that runs the room's AI. The calls of those effect functions in
// the damage entries are hooked: on the owner, with the other player in the room, each call also goes there as
// HitEffect (0x1D6), and that PC makes the same call on its puppet of the enemy. The shooter's PC already drew the
// generic blood of its own hit (enemy_glue.cpp, Hook_EnemyOnHit2), so that one call isn't drawn twice there.
//
// Attack effects: the claws, bites and whips, and the blood they draw on the player they hit, come from the attack
// routines and their hit checks (routine 1), which a puppet doesn't run either. Their calls are hooked the same way
// and sent with the player hit (a character: the other PC passes its own unit of that character, its player or the
// puppet). The zombie's head and leg bursts (effectBomb) also count the kill and report the death: on the other PC
// they are drawn with those two calls skipped (s_burstDrawOnly).
//
// Routine spawns: some routines spawn a one-shot effect themselves with callEffect (the Stinger's and the
// Centurion's hits, the Proto-Tyrant's hit checks, the Queen Leech's attacks, the Plague Crawler's lunges). Those call
// sites (a list in each class, the handle dropped there) are hooked: the owner sends the call as EffectSpawn (0x1D7),
// and the other PC makes it with its puppet as the unit.
//
// effect_log=1 (enhanced-debug.ini [coop]): every effect spawn through sGameEffect (callEffect and the effect-set
// spawn) is logged with its caller and its unit (us, the partner/puppet, an enemy's arrange slot, other units such
// as projectiles and casings), and whether it spawned (a valid handle). That is how a missing effect is checked
// without looking at the screen: the same action on both PCs should log the same callers.

#include "../coop/combat_format.h"
#include "../coop/coop.h"
#include "../coop/weapon_load.h"
#include "../guard.h"
#include "../hook.h"
#include "../log.h"
#include "game/achievement/sAchievementUnlocker.h"
#include "game/chara/enemy/uEnemy10.h"
#include "game/chara/enemy/uEnemy2a.h"
#include "game/chara/enemy/uEnemy2c.h"
#include "game/chara/enemy/uEnemy2f.h"
#include "game/chara/enemy/uEnemy30.h"
#include "game/chara/enemy/uEnemy31.h"
#include "game/chara/enemy/uEnemy34.h"
#include "game/chara/enemy/uEnemy37.h"
#include "game/chara/enemy/uEnemy39.h"
#include "game/chara/enemy/uEnemy3a.h"
#include "game/chara/enemy/uEnemy43.h"
#include "game/chara/enemy/uEnemy46.h"
#include "game/chara/enemy/uEnemy47.h"
#include "game/chara/enemy/uEnemyBase.h"
#include "game/chara/enemy/uLeechBase.h"
#include "game/chara/player/sPlayer.h"
#include "game/chara/sWeapon.h"
#include "game/chara/uCharaBase.h"
#include "game/effect/sGameEffect.h"
#include "game/item/sItem.h"

#include <intrin.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace
{
    namespace combat = enhanced::coop::combat;
    namespace chara = ::game::chara;
    using ::game::effect::sGameEffect;
    using EffectHandle = sGameEffect::EffectHandle;
    using combat::HitEffectFn;

    const enhanced::coop::GameOptions& Opt() { return enhanced::coop::GetConfig().game; }

    // Every `call target` in the game's code (or in [begin, end)), except `skip`, to hook. Returns the count.
    int RedirectCalls(uintptr_t target, void* hook, uintptr_t skip = 0, uintptr_t begin = 0x401000, uintptr_t end = 0xC50000)
    {
        int n = 0;
        for (uintptr_t p = begin; p + 5 < end; p++)
        {
            auto b = reinterpret_cast<const uint8_t*>(p);
            if (b[0] != enhanced::kCallRel32 || p == skip || !enhanced::BranchGoesTo(p, enhanced::kCallRel32, target))
                continue;
            if (enhanced::RedirectBranch(p, enhanced::kCallRel32, target, reinterpret_cast<uintptr_t>(hook)))
                n++;
            p += 4;
        }
        return n;
    }

    // ---- Hit effects --------------------------------------------------------------------------------

    uint32_t s_fxSent, s_fxPlayed, s_fxSkipped, s_fxNoTarget, s_fxLogged, s_fxAttackSent, s_fxAttackPlayed;
    const char* FnName(HitEffectFn fn);

    int32_t FloatBits(float f)
    {
        int32_t b;
        std::memcpy(&b, &f, 4);
        return b;
    }
    float BitsFloat(int32_t b)
    {
        float f;
        std::memcpy(&f, &b, 4);
        return f;
    }

    // On the owner: one of the effect calls on `unit` (an enemy), made; to the other PC if it can see it. `target`:
    // the player the effect is on (the attack effects), sent as its character; one that isn't a player isn't sent.
    void Forward(const void* unit, HitEffectFn fn, const void* target, const float* pos, int32_t a, int32_t b = 0, uint8_t c = 0)
    {
        enhanced::coop::EnemyEffectRef ref;
        bool fromPeer = false;
        if (!enhanced::coop::EnemyEffectSource(unit, ref, fromPeer))
        {
            if (Opt().effectLog && fn >= HitEffectFn::HunterAttack)
                enhanced::Log("coop: fx: %s on unit 0x%08X not sent (not an enemy we run with the other player there)", FnName(fn),
                              static_cast<unsigned>(reinterpret_cast<uintptr_t>(unit)));
            return;
        }
        combat::HitEffect m;
        m.enemy = combat::EnemyNetId::Arranged(ref.room, ref.slot);
        m.type = ref.type;
        m.fn = fn;
        m.flags = fromPeer ? combat::kHitEffectFromPeer : 0;
        m.c = c;
        m.a = a;
        m.b = b;
        m.target = static_cast<uint8_t>(target != nullptr ? enhanced::coop::EnemyEffectCharOf(target) : 0);
        if (m.target == 0 && combat::HitEffectNeedsTarget(fn))
        {
            if (Opt().effectLog)
                enhanced::Log("coop: fx: %s on slot %u not sent: its target 0x%08X isn't a player", FnName(fn), ref.slot,
                              static_cast<unsigned>(reinterpret_cast<uintptr_t>(target)));
            return;
        }
        auto base = static_cast<const chara::uCharaBase*>(combat::HitEffectPosOnTarget(fn) && target != nullptr ? target : unit);
        if (pos != nullptr)
            for (int i = 0; i < 3; i++)
                m.pos[i] = pos[i] - base->mPos[i];
        enhanced::coop::EnemyPostCombat(static_cast<uint16_t>(combat::CombatMessage::HitEffect), combat::Encode(m));
        s_fxSent++;
        if (fn >= HitEffectFn::HunterAttack)
            s_fxAttackSent++;
    }
    void Forward(const void* unit, HitEffectFn fn, const float* pos, int32_t a, int32_t b = 0, uint8_t c = 0)
    {
        Forward(unit, fn, nullptr, pos, a, b, c);
    }

    // The hooked calls (in the damage entries): the call itself, then Forward.
    void __fastcall Hook_EnemyDispEffectDamage(chara::uEnemyBase* self, void* /*edx*/, float* pos, int part, uint32_t weapon)
    {
        self->enemyDispEffectDamage(pos, part, weapon);
        enhanced::Guarded([&] { Forward(self, HitEffectFn::DispEffectDamage, pos, part, static_cast<int32_t>(weapon)); });
    }
    void __fastcall Hook_ZombieDispEffectDamage(chara::uEnemy10* self, void* /*edx*/, uint32_t weapon)
    {
        self->dispEffectDamage(weapon);
        // Only weapons 7..0x1A have an entry in its table (the others draw nothing): no message for them.
        if (weapon >= 7 && weapon <= 0x1A)
            enhanced::Guarded([&] { Forward(self, HitEffectFn::ZombieWeapon, nullptr, static_cast<int32_t>(weapon)); });
    }
    void __fastcall Hook_CrawlerDispEffectDamage(chara::uEnemy2c* self, void* /*edx*/, uint32_t weapon)
    {
        self->dispEffectDamage(weapon);
        enhanced::Guarded([&] { Forward(self, HitEffectFn::CrawlerDamage, nullptr, static_cast<int32_t>(weapon)); });
    }
    void __fastcall Hook_StingerDispEffectDamage(chara::uEnemy31* self, void* /*edx*/, uint32_t weapon, int32_t part, bool first)
    {
        self->dispEffectDamage(weapon, part, first);
        enhanced::Guarded([&] { Forward(self, HitEffectFn::StingerDamage, nullptr, static_cast<int32_t>(weapon), part, first ? 1 : 0); });
    }
    void __fastcall Hook_SpiderPutDamageEffect(chara::uEnemy34* self)
    {
        self->putDamageEffect();
        enhanced::Guarded([&] { Forward(self, HitEffectFn::SpiderDamage, self->mDamagePos, 0); });
    }
    void __fastcall Hook_LeechDispEffectDamage(chara::uLeechBase* self, void* /*edx*/, int32_t kind)
    {
        self->dispEffectDamage(kind);
        enhanced::Guarded([&] { Forward(self, HitEffectFn::LeechDamage, nullptr, kind); });
    }
    void __fastcall Hook_MarcusDispEffectDamage(chara::uEnemy43* self, void* /*edx*/, int32_t kind)
    {
        self->dispEffectDamage(kind);
        enhanced::Guarded([&] { Forward(self, HitEffectFn::MarcusDamage, nullptr, kind); });
    }

    // The attack effects (routine 1 and its hit checks), on the owner.
    void __fastcall Hook_HunterAttack(chara::hunter::uEnemy2f* self, void* /*edx*/, chara::uCharaBase* target, int32_t kind)
    {
        self->__PutAttackEffect(target, kind);
        enhanced::Guarded([&] { Forward(self, HitEffectFn::HunterAttack, target, nullptr, kind); });
    }
    void __fastcall Hook_HunterHitSound(chara::hunter::uEnemy2f* self, void* /*edx*/, int32_t kind)
    {
        self->__PlayHitSE(kind);
        enhanced::Guarded([&] { Forward(self, HitEffectFn::HunterHitSound, nullptr, kind); });
    }
    void __fastcall Hook_StingerAttack(chara::uEnemy31* self, void* /*edx*/, chara::uCharaBase* target, float* pos, uint32_t no, bool flag)
    {
        self->dispEffectAttack(target, pos, no, flag);
        enhanced::Guarded([&] { Forward(self, HitEffectFn::StingerAttack, target, pos, static_cast<int32_t>(no), 0, flag ? 1 : 0); });
    }
    void __fastcall Hook_CerberusAttack(chara::uEnemy2a* self, void* /*edx*/, chara::uCharaBase* target, float* pos, uint32_t kind)
    {
        self->dispEffectAttack(target, pos, kind);
        enhanced::Guarded([&] { Forward(self, HitEffectFn::CerberusAttack, target, pos, static_cast<int32_t>(kind)); });
    }
    void __fastcall Hook_TyrantAttack(chara::uEnemy37* self, void* /*edx*/, chara::uCharaBase* target, const float* pos, uint32_t type, bool flag)
    {
        self->dispEffectAttack(target, pos, type, flag);
        enhanced::Guarded([&] { Forward(self, HitEffectFn::TyrantAttack, target, pos, static_cast<int32_t>(type), 0, flag ? 1 : 0); });
    }
    void __fastcall Hook_CrawlerAttack(chara::uEnemy2c* self, void* /*edx*/, chara::uCharaBase* target, const float* pos, uint32_t kind, float scale)
    {
        self->dispEffectAttack(target, pos, kind, scale);
        enhanced::Guarded([&] { Forward(self, HitEffectFn::CrawlerAttack, target, pos, static_cast<int32_t>(kind), FloatBits(scale)); });
    }
    void __fastcall Hook_SpiderAttack(chara::uEnemy34* self, void* /*edx*/, chara::uCharaBase* target)
    {
        self->putAttackEffect(target);
        enhanced::Guarded([&] { Forward(self, HitEffectFn::SpiderAttack, target, nullptr, 0); });
    }
    void __fastcall Hook_MarcusAttack(chara::uEnemy43* self, void* /*edx*/, chara::uCharaBase* target, const float* pos, uint32_t kind, float scale)
    {
        self->dispEffectAttack(target, pos, kind, scale);
        enhanced::Guarded([&] { Forward(self, HitEffectFn::MarcusAttack, target, pos, static_cast<int32_t>(kind), FloatBits(scale)); });
    }
    void __fastcall Hook_QueenHitSound(chara::queen01::uEnemy46* self, void* /*edx*/, int32_t kind)
    {
        self->__PlayHitSE(kind);
        enhanced::Guarded([&] { Forward(self, HitEffectFn::QueenHitSound, nullptr, kind); });
    }
    void __fastcall Hook_EliminatorAttack(chara::monkey::uEnemy39* self, void* /*edx*/, chara::uCharaBase* target, int32_t kind)
    {
        self->__PutAttackEffect(target, kind);
        enhanced::Guarded([&] { Forward(self, HitEffectFn::EliminatorAttack, target, nullptr, kind); });
    }
    void __fastcall Hook_EliminatorHitSound(chara::monkey::uEnemy39* self, void* /*edx*/, int32_t kind)
    {
        self->__PlayHitSE(kind);
        enhanced::Guarded([&] { Forward(self, HitEffectFn::EliminatorHitSound, nullptr, kind); });
    }
    void __fastcall Hook_LeechAttack(chara::uLeechBase* self, void* /*edx*/, float scale)
    {
        self->dispEffectAttack(scale);
        enhanced::Guarded([&] { Forward(self, HitEffectFn::LeechAttack, nullptr, 0, FloatBits(scale)); });
    }
    void __fastcall Hook_LeechCrush(chara::uLeechBase* self)
    {
        self->dispEffectCrush();
        enhanced::Guarded([&] { Forward(self, HitEffectFn::LeechCrush, nullptr, 0); });
    }
    // The damage entry's and the routines' head and leg bursts.
    void __fastcall Hook_ZombieBurst(chara::uEnemy10* self, void* /*edx*/, uint32_t part, int32_t arg)
    {
        self->effectBomb(part, arg);
        enhanced::Guarded([&] { Forward(self, HitEffectFn::ZombieBurst, nullptr, static_cast<int32_t>(part), arg); });
    }
    // The Centurion's hit effect (its damage entry), at its hit position.
    void __fastcall Hook_CenturionDamage(chara::uEnemy3a* self, void* /*edx*/, int32_t kind, chara::uCharaBase* attacker)
    {
        self->dispEffectDamage(kind, attacker);
        if (attacker != nullptr)
            enhanced::Guarded([&] { Forward(self, HitEffectFn::CenturionDamage, attacker, self->mDamagePos, kind); });
    }

    // effectBomb drawn on a puppet: its kill count and death report skipped (effectBomb's own calls of them go here).
    bool s_burstDrawOnly;
    void __fastcall Hook_BurstUniqueAction(::game::achievement::sAchievementUnlocker* self, void* /*edx*/, int32_t action, chara::uCharaBase* who,
                                           int32_t arg)
    {
        if (!s_burstDrawOnly)
            self->onUniqueAction(action, who, arg);
    }
    void __fastcall Hook_BurstDeadCheck(chara::uEnemyBase* self)
    {
        if (!s_burstDrawOnly)
            self->deadCheck();
    }

    const char* FnName(HitEffectFn fn)
    {
        switch (fn)
        {
        case HitEffectFn::DispEffectDamage: return "blood";
        case HitEffectFn::ZombieWeapon: return "zombie round";
        case HitEffectFn::CrawlerDamage: return "Plague Crawler";
        case HitEffectFn::StingerDamage: return "Stinger";
        case HitEffectFn::SpiderDamage: return "spider";
        case HitEffectFn::LeechDamage: return "leech";
        case HitEffectFn::MarcusDamage: return "Marcus";
        case HitEffectFn::HunterAttack: return "Hunter's blow";
        case HitEffectFn::HunterHitSound: return "Hunter's hit sound";
        case HitEffectFn::StingerAttack: return "Stinger's attack";
        case HitEffectFn::CerberusAttack: return "Cerberus's bite";
        case HitEffectFn::TyrantAttack: return "Proto-Tyrant's attack";
        case HitEffectFn::CrawlerAttack: return "Plague Crawler's attack";
        case HitEffectFn::SpiderAttack: return "spider's bite";
        case HitEffectFn::MarcusAttack: return "Marcus's whip";
        case HitEffectFn::QueenHitSound: return "Queen Leech's hit sound";
        case HitEffectFn::EliminatorAttack: return "Eliminator's blow";
        case HitEffectFn::EliminatorHitSound: return "Eliminator's hit sound";
        case HitEffectFn::LeechAttack: return "leech's lunge";
        case HitEffectFn::LeechCrush: return "leech's landing";
        case HitEffectFn::ZombieBurst: return "zombie burst";
        case HitEffectFn::CenturionDamage: return "Centurion's hit";
        default: return "?";
        }
    }

    // On the other PC: the same call on its puppet of the enemy.
    void Play(const combat::HitEffect& m)
    {
        if ((m.flags & combat::kHitEffectFromPeer) != 0 && m.fn == HitEffectFn::DispEffectDamage && combat::DrawsGenericBlood(m.type))
        {
            s_fxSkipped++; // our own hit: drawn when we sent it
            return;
        }
        enhanced::coop::EnemyEffectRef ref{m.enemy.room, m.enemy.slot, m.type};
        void* unit = enhanced::coop::EnemyEffectTarget(ref);
        if (unit == nullptr)
        {
            s_fxNoTarget++;
            return;
        }
        auto enemy = static_cast<chara::uCharaBase*>(unit);
        // The player hit: this PC's unit of that character (our player, or the other player's puppet).
        auto target = static_cast<chara::uCharaBase*>(m.target != 0 ? enhanced::coop::EnemyEffectPlayer(m.target) : nullptr);
        if (combat::HitEffectNeedsTarget(m.fn) && target == nullptr)
        {
            s_fxNoTarget++;
            return;
        }
        auto base = combat::HitEffectPosOnTarget(m.fn) && target != nullptr ? target : enemy;
        float pos[4] = {base->mPos[0] + m.pos[0], base->mPos[1] + m.pos[1], base->mPos[2] + m.pos[2], 1.0f};
        switch (m.fn)
        {
        case HitEffectFn::DispEffectDamage:
            static_cast<chara::uEnemyBase*>(unit)->enemyDispEffectDamage(pos, m.a, static_cast<uint32_t>(m.b));
            break;
        case HitEffectFn::ZombieWeapon:
            static_cast<chara::uEnemy10*>(unit)->dispEffectDamage(static_cast<uint32_t>(m.a));
            break;
        case HitEffectFn::CrawlerDamage:
            static_cast<chara::uEnemy2c*>(unit)->dispEffectDamage(static_cast<uint32_t>(m.a));
            break;
        case HitEffectFn::StingerDamage:
            static_cast<chara::uEnemy31*>(unit)->dispEffectDamage(static_cast<uint32_t>(m.a), m.b, m.c != 0);
            break;
        case HitEffectFn::SpiderDamage:
        {
            auto spider = static_cast<chara::uEnemy34*>(unit);
            for (int i = 0; i < 3; i++)
                spider->mDamagePos[i] = pos[i];
            spider->putDamageEffect();
            break;
        }
        case HitEffectFn::LeechDamage:
            static_cast<chara::uLeechBase*>(unit)->dispEffectDamage(m.a);
            break;
        case HitEffectFn::MarcusDamage:
            static_cast<chara::uEnemy43*>(unit)->dispEffectDamage(m.a);
            break;
        case HitEffectFn::HunterAttack:
            static_cast<chara::hunter::uEnemy2f*>(unit)->__PutAttackEffect(target, m.a);
            break;
        case HitEffectFn::HunterHitSound:
            static_cast<chara::hunter::uEnemy2f*>(unit)->__PlayHitSE(m.a);
            break;
        case HitEffectFn::StingerAttack:
            static_cast<chara::uEnemy31*>(unit)->dispEffectAttack(target, pos, static_cast<uint32_t>(m.a), m.c != 0);
            break;
        case HitEffectFn::CerberusAttack:
        {
            // It reads its target field itself (the puppet's may be another player or none).
            auto dog = static_cast<chara::uEnemy2a*>(unit);
            auto before = dog->mpTarget;
            dog->mpTarget = target;
            dog->dispEffectAttack(target, pos, static_cast<uint32_t>(m.a));
            dog->mpTarget = before;
            break;
        }
        case HitEffectFn::TyrantAttack:
            static_cast<chara::uEnemy37*>(unit)->dispEffectAttack(target, pos, static_cast<uint32_t>(m.a), m.c != 0);
            break;
        case HitEffectFn::CrawlerAttack:
            static_cast<chara::uEnemy2c*>(unit)->dispEffectAttack(target, pos, static_cast<uint32_t>(m.a), BitsFloat(m.b));
            break;
        case HitEffectFn::SpiderAttack:
            static_cast<chara::uEnemy34*>(unit)->putAttackEffect(target);
            break;
        case HitEffectFn::MarcusAttack:
            static_cast<chara::uEnemy43*>(unit)->dispEffectAttack(target, pos, static_cast<uint32_t>(m.a), BitsFloat(m.b));
            break;
        case HitEffectFn::QueenHitSound:
            static_cast<chara::queen01::uEnemy46*>(unit)->__PlayHitSE(m.a);
            break;
        case HitEffectFn::EliminatorAttack:
            static_cast<chara::monkey::uEnemy39*>(unit)->__PutAttackEffect(target, m.a);
            break;
        case HitEffectFn::EliminatorHitSound:
            static_cast<chara::monkey::uEnemy39*>(unit)->__PlayHitSE(m.a);
            break;
        case HitEffectFn::LeechAttack:
            static_cast<chara::uLeechBase*>(unit)->dispEffectAttack(BitsFloat(m.b));
            break;
        case HitEffectFn::LeechCrush:
            static_cast<chara::uLeechBase*>(unit)->dispEffectCrush();
            break;
        case HitEffectFn::ZombieBurst:
            s_burstDrawOnly = true;
            static_cast<chara::uEnemy10*>(unit)->effectBomb(static_cast<uint32_t>(m.a), m.b);
            s_burstDrawOnly = false;
            break;
        case HitEffectFn::CenturionDamage:
        {
            auto centurion = static_cast<chara::uEnemy3a*>(unit);
            for (int i = 0; i < 3; i++)
                centurion->mDamagePos[i] = pos[i];
            centurion->dispEffectDamage(m.a, target);
            break;
        }
        default:
            return;
        }
        s_fxPlayed++;
        if (m.fn >= HitEffectFn::HunterAttack)
            s_fxAttackPlayed++;
        if (s_fxLogged++ < 100 || Opt().effectLog)
            enhanced::Log("coop: fx: the owner's %s effect on slot %u (type 0x%02X): %s (%d, %d)%s played on our puppet",
                          m.fn >= HitEffectFn::HunterAttack ? "attack" : "hit", m.enemy.slot, m.type, FnName(m.fn), m.a, m.b,
                          m.target == 0 ? "" : target == chara::sPlayer::m_instance->mpControlled ? " on our player" : " on the other player");
    }

    // ---- effect_log ---------------------------------------------------------------------------------

    using CallEffectFn = EffectHandle*(__thiscall*)(void* self, EffectHandle* out, void* unit, void* provider, uint32_t no, void* model,
                                                     int joint, const float* pos, const float* rot, const void* color, uint32_t flags);
    using CallEffectSetFn = EffectHandle*(__thiscall*)(void* self, EffectHandle* out, void* unit, void* provider, uint32_t no, void* param,
                                                        uint32_t a, uint32_t b);

    // The caller of callEffect's common-provider overload, while it runs (its own call to callEffect is inside it).
    uintptr_t s_outerCaller;
    uint32_t s_logged, s_logWindowStart, s_suppressed;
    std::map<std::pair<uintptr_t, int>, uint32_t> s_counts; // (caller, who) -> spawns

    enum Who : int
    {
        WhoUs,
        WhoPartner,
        WhoEnemy,
        WhoOther,
        WhoNone,
    };

    int Classify(const void* unit, int& slot)
    {
        slot = -1;
        if (unit == nullptr)
            return WhoNone;
        auto players = chara::sPlayer::m_instance;
        if (players != nullptr && unit == players->mpControlled)
            return WhoUs;
        if (players != nullptr && unit == players->mpPartner)
            return WhoPartner;
        slot = static_cast<const chara::uCharaBase*>(unit)->mArrangeSlot;
        return slot >= 0 ? WhoEnemy : WhoOther;
    }

    const char* WhoName(int who)
    {
        switch (who)
        {
        case WhoUs: return "us";
        case WhoPartner: return enhanced::coop::PuppetDriven() ? "puppet" : "partner";
        case WhoEnemy: return "enemy";
        case WhoOther: return "other";
        default: return "none";
        }
    }

    // `what`: the result's text ("spawned" or "nothing" from `out` when null).
    void Trace(uintptr_t caller, const void* unit, uint32_t no, const EffectHandle* out, const char* what = nullptr)
    {
        int slot;
        int who = Classify(unit, slot);
        s_counts[{caller, who}]++;
        uint32_t now = GetTickCount();
        if (now - s_logWindowStart >= 1000)
        {
            if (s_suppressed != 0)
                enhanced::Log("coop: fx: %u more spawns not logged", s_suppressed);
            s_logWindowStart = now;
            s_logged = 0;
            s_suppressed = 0;
        }
        if (s_logged >= 40)
        {
            s_suppressed++;
            return;
        }
        s_logged++;
        bool spawned = out != nullptr && std::memcmp(out, &sGameEffect::nullHandle, sizeof(EffectHandle)) != 0;
        auto u = static_cast<const chara::uCharaBase*>(unit);
        char who_[24];
        if (who == WhoEnemy)
            std::snprintf(who_, sizeof(who_), "enemy slot %d", slot);
        else
            std::snprintf(who_, sizeof(who_), "%s", WhoName(who));
        enhanced::Log("coop: fx: from 0x%06X %s unit 0x%08X no %u at %.0f %.0f %.0f: %s", static_cast<unsigned>(caller), who_,
                      static_cast<unsigned>(reinterpret_cast<uintptr_t>(unit)), no, u != nullptr ? u->mPos[0] : 0.0f,
                      u != nullptr ? u->mPos[1] : 0.0f, u != nullptr ? u->mPos[2] : 0.0f,
                      what != nullptr ? what : spawned ? "spawned" : "nothing");
    }

    using WeaponSeFn = void(__thiscall*)(void* self, void* unit, uint32_t se, float f);

    // The weapon sounds (the fire routines' sound requests), in the same trace: "no" is the sound.
    void __fastcall Hook_WeaponSe(void* self, void* /*edx*/, void* unit, uint32_t se, float f)
    {
        reinterpret_cast<WeaponSeFn>(chara::sWeapon::kWeaponSeRequest)(self, unit, se, f);
        uintptr_t caller = reinterpret_cast<uintptr_t>(_ReturnAddress()) - 5;
        enhanced::Guarded([&] { Trace(caller, unit, se, nullptr, "weapon sound"); });
    }

    EffectHandle* __fastcall Hook_CallEffect(void* self, void* /*edx*/, EffectHandle* out, void* unit, void* provider, uint32_t no, void* model,
                                             int joint, const float* pos, const float* rot, const void* color, uint32_t flags)
    {
        auto r = reinterpret_cast<CallEffectFn>(sGameEffect::kCallEffect)(self, out, unit, provider, no, model, joint, pos, rot, color, flags);
        uintptr_t caller = reinterpret_cast<uintptr_t>(_ReturnAddress()) - 5;
        if (caller == sGameEffect::kCallEffectInCallEffectCommon && s_outerCaller != 0)
            caller = s_outerCaller;
        enhanced::Guarded([&] { Trace(caller, unit, no, out); });
        return r;
    }

    EffectHandle* __fastcall Hook_CallEffectCommon(void* self, void* /*edx*/, EffectHandle* out, void* unit, uint32_t id, uint32_t no, void* model,
                                                   int joint, const float* pos, const float* rot, const void* color, uint32_t flags)
    {
        uintptr_t before = s_outerCaller;
        s_outerCaller = reinterpret_cast<uintptr_t>(_ReturnAddress()) - 5;
        auto r = reinterpret_cast<CallEffectFn>(sGameEffect::kCallEffectCommon)(self, out, unit, reinterpret_cast<void*>(static_cast<uintptr_t>(id)), no,
                                                                                model, joint, pos, rot, color, flags);
        s_outerCaller = before;
        return r;
    }

    EffectHandle* __fastcall Hook_CallEffectSet(void* self, void* /*edx*/, EffectHandle* out, void* unit, void* provider, uint32_t no, void* param,
                                                uint32_t a, uint32_t b)
    {
        auto r = reinterpret_cast<CallEffectSetFn>(sGameEffect::kCallEffectSet)(self, out, unit, provider, no, param, a, b);
        uintptr_t caller = reinterpret_cast<uintptr_t>(_ReturnAddress()) - 5;
        enhanced::Guarded([&] { Trace(caller, unit, no, out); });
        return r;
    }

    // ---- Routine spawns (EffectSpawn) ----------------------------------------------------------------

    std::vector<uintptr_t> s_spawnSites; // the hooked call sites; a site's index is its number on both PCs
    uint32_t s_spawnSent, s_spawnPlayed, s_spawnNoTarget, s_spawnSkipped, s_spawnLogged;

    int SiteIndex(uintptr_t site)
    {
        for (size_t i = 0; i < s_spawnSites.size(); i++)
            if (s_spawnSites[i] == site)
                return static_cast<int>(i);
        return -1;
    }

    // On the owner: the routine's effect on `unit`, spawned; to the other PC if it can see it.
    void ForwardSpawn(uintptr_t site, chara::uCharaBase* unit, bool common, void* provider, uint32_t no, void* model, int joint, const float* pos,
                      const float* rot, const uint32_t* color, uint32_t flags)
    {
        int index = SiteIndex(site);
        enhanced::coop::EnemyEffectRef ref;
        bool fromPeer = false;
        if (index < 0 || unit == nullptr || !enhanced::coop::EnemyEffectSource(unit, ref, fromPeer))
            return;
        combat::EffectSpawn m;
        m.enemy = combat::EnemyNetId::Arranged(ref.room, ref.slot);
        m.type = ref.type;
        m.site = static_cast<uint8_t>(index);
        m.common = common ? 1 : 0;
        m.provider = common ? static_cast<uint32_t>(reinterpret_cast<uintptr_t>(provider)) : 0;
        const char* skip = nullptr;
        if (!common && provider != unit->getEffectProvider())
            skip = "its provider isn't the enemy's";
        else if (model == nullptr)
            m.model = combat::SpawnModel::None;
        else if (model == unit)
            m.model = combat::SpawnModel::Enemy;
        else if ((m.modelChar = static_cast<uint8_t>(enhanced::coop::EnemyEffectCharOf(model))) != 0)
            m.model = combat::SpawnModel::Player;
        else
            skip = "its model isn't the enemy or a player";
        if (skip != nullptr)
        {
            s_spawnSkipped++;
            if (Opt().effectLog)
                enhanced::Log("coop: fx: the spawn at 0x%06X on slot %u not sent: %s", static_cast<unsigned>(site), ref.slot, skip);
            return;
        }
        m.no = no;
        m.joint = joint;
        for (int i = 0; i < 3; i++)
        {
            m.pos[i] = pos != nullptr ? pos[i] - (m.model == combat::SpawnModel::None ? unit->mPos[i] : 0.0f) : 0.0f;
            m.rot[i] = rot != nullptr ? rot[i] : 0.0f;
        }
        if (color != nullptr)
        {
            m.color[0] = color[0];
            m.color[1] = color[1];
        }
        m.flags = flags;
        enhanced::coop::EnemyPostCombat(static_cast<uint16_t>(combat::CombatMessage::EffectSpawn), combat::Encode(m));
        s_spawnSent++;
    }

    // The hooked call sites (callEffect's arguments): the call, then ForwardSpawn.
    EffectHandle* __fastcall Hook_RoutineSpawn(sGameEffect* self, void* /*edx*/, EffectHandle* out, chara::uCharaBase* unit, void* provider, uint32_t no,
                                               void* model, int joint, const float* pos, const float* rot, const uint32_t* color, uint32_t flags)
    {
        auto r = self->callEffect(out, unit, provider, no, model, joint, pos, rot, color, flags);
        uintptr_t site = reinterpret_cast<uintptr_t>(_ReturnAddress()) - 5;
        enhanced::Guarded([&]
        {
            if (Opt().effectLog)
                Trace(site, unit, no, out);
            ForwardSpawn(site, unit, false, provider, no, model, joint, pos, rot, color, flags);
        });
        return r;
    }
    // The same for a callEffectCommon site (the provider is a common provider's id). Its own call of callEffect is
    // what effect_log traces, under this site (s_outerCaller).
    EffectHandle* __fastcall Hook_RoutineSpawnCommon(sGameEffect* self, void* /*edx*/, EffectHandle* out, chara::uCharaBase* unit, uint32_t providerId,
                                                     uint32_t no, void* model, int joint, const float* pos, const float* rot, const uint32_t* color,
                                                     uint32_t flags)
    {
        uintptr_t site = reinterpret_cast<uintptr_t>(_ReturnAddress()) - 5;
        uintptr_t before = s_outerCaller;
        s_outerCaller = site;
        auto r = self->callEffectCommon(out, unit, providerId, no, model, joint, pos, rot, color, flags);
        s_outerCaller = before;
        enhanced::Guarded([&]
        {
            ForwardSpawn(site, unit, true, reinterpret_cast<void*>(static_cast<uintptr_t>(providerId)), no, model, joint, pos, rot, color, flags);
        });
        return r;
    }

    // On the other PC: the same call with its puppet.
    void PlaySpawn(const combat::EffectSpawn& m)
    {
        auto effects = sGameEffect::m_instance;
        if (m.site >= s_spawnSites.size() || effects == nullptr)
            return;
        enhanced::coop::EnemyEffectRef ref{m.enemy.room, m.enemy.slot, m.type};
        auto unit = static_cast<chara::uCharaBase*>(enhanced::coop::EnemyEffectTarget(ref));
        void* model = nullptr;
        if (m.model == combat::SpawnModel::Enemy)
            model = unit;
        else if (m.model == combat::SpawnModel::Player)
            model = enhanced::coop::EnemyEffectPlayer(m.modelChar);
        if (unit == nullptr || (m.model != combat::SpawnModel::None && model == nullptr))
        {
            s_spawnNoTarget++;
            return;
        }
        float pos[4] = {m.pos[0], m.pos[1], m.pos[2], 0.0f};
        if (m.model == combat::SpawnModel::None)
            for (int i = 0; i < 3; i++)
                pos[i] += unit->mPos[i];
        float rot[4] = {m.rot[0], m.rot[1], m.rot[2], 0.0f};
        uint32_t color[8] = {m.color[0], m.color[1]};
        EffectHandle out = sGameEffect::nullHandle;
        uintptr_t site = s_spawnSites[m.site];
        if (m.common != 0)
        {
            uintptr_t before = s_outerCaller;
            s_outerCaller = site; // effect_log traces its inner callEffect
            effects->callEffectCommon(&out, unit, m.provider, m.no, model, m.joint, pos, rot, color, m.flags);
            s_outerCaller = before;
        }
        else
        {
            effects->callEffect(&out, unit, unit->getEffectProvider(), m.no, model, m.joint, pos, rot, color, m.flags);
            if (Opt().effectLog)
                Trace(site, unit, m.no, &out);
        }
        s_spawnPlayed++;
        if (s_spawnLogged++ < 50 || Opt().effectLog)
            enhanced::Log("coop: fx: the owner's spawn at 0x%06X on slot %u (type 0x%02X): effect %u%s played on our puppet", static_cast<unsigned>(site),
                          m.enemy.slot, m.type, m.no,
                          m.model == combat::SpawnModel::Player ? (model == chara::sPlayer::m_instance->mpControlled ? " on our player" : " on the other player")
                                                                : "");
    }

    // Every class's list, in one order on both PCs.
    void InstallRoutineSpawns()
    {
        namespace c = chara;
        auto add = [](const auto& list)
        {
            for (uintptr_t site : list)
                s_spawnSites.push_back(site);
        };
        add(c::uEnemy2c::kRoutineSpawns);
        add(c::uEnemy30::kRoutineSpawns);
        add(c::uEnemy31::kRoutineSpawns);
        add(c::uEnemy37::kRoutineSpawns);
        add(c::uEnemy3a::kRoutineSpawns);
        add(c::uEnemy43::kRoutineSpawns);
        add(c::uEnemy47::kRoutineSpawns);
        size_t plain = s_spawnSites.size();
        add(c::queen01::uEnemy46::kAttackSpawnsCommon);
        int hooked = 0;
        for (size_t i = 0; i < s_spawnSites.size(); i++)
        {
            bool common = i >= plain;
            if (enhanced::RedirectBranch(s_spawnSites[i], enhanced::kCallRel32, common ? sGameEffect::kCallEffectCommon : sGameEffect::kCallEffect,
                                         common ? reinterpret_cast<uintptr_t>(&Hook_RoutineSpawnCommon) : reinterpret_cast<uintptr_t>(&Hook_RoutineSpawn)))
                hooked++;
        }
        enhanced::Log("coop: fx: enemy routine spawns hooked: %d/%zu call sites", hooked, s_spawnSites.size());
    }
}

namespace enhanced::coop
{
    void InstallEffectHooks()
    {
        if (Opt().enemies && Opt().sync)
        {
            constexpr uintptr_t b = chara::uEnemyBase::kCodeBegin, e = chara::uEnemyBase::kCodeEnd;
            int blood = RedirectCalls(chara::uEnemyBase::kEnemyDispEffectDamage, reinterpret_cast<void*>(&Hook_EnemyDispEffectDamage), 0, b, e);
            int others = RedirectCalls(chara::uEnemy10::kDispEffectDamage, reinterpret_cast<void*>(&Hook_ZombieDispEffectDamage), 0, b, e) +
                         RedirectCalls(chara::uEnemy2c::kDispEffectDamage, reinterpret_cast<void*>(&Hook_CrawlerDispEffectDamage), 0, b, e) +
                         RedirectCalls(chara::uEnemy31::kDispEffectDamage, reinterpret_cast<void*>(&Hook_StingerDispEffectDamage), 0, b, e) +
                         RedirectCalls(chara::uEnemy34::kPutDamageEffect, reinterpret_cast<void*>(&Hook_SpiderPutDamageEffect), 0, b, e) +
                         RedirectCalls(chara::uLeechBase::kDispEffectDamage, reinterpret_cast<void*>(&Hook_LeechDispEffectDamage), 0, b, e) +
                         RedirectCalls(chara::uEnemy43::kDispEffectDamage, reinterpret_cast<void*>(&Hook_MarcusDispEffectDamage), 0, b, e);
            Log("coop: fx: enemy hit effects hooked: blood %d/12 call sites, the classes' own %d/7", blood, others);
            namespace hunter = chara::hunter;
            namespace monkey = chara::monkey;
            namespace queen01 = chara::queen01;
            auto hook = [](auto f) { return reinterpret_cast<void*>(f); };
            int attacks[] = {
                RedirectCalls(hunter::uEnemy2f::kPutAttackEffect, hook(&Hook_HunterAttack), 0, b, e),
                RedirectCalls(hunter::uEnemy2f::kPlayHitSE, hook(&Hook_HunterHitSound), 0, b, e),
                RedirectCalls(chara::uEnemy31::kDispEffectAttack, hook(&Hook_StingerAttack), 0, b, e),
                RedirectCalls(chara::uEnemy2a::kDispEffectAttack, hook(&Hook_CerberusAttack), 0, b, e),
                RedirectCalls(chara::uEnemy37::kDispEffectAttack, hook(&Hook_TyrantAttack), chara::uEnemy37::kDispEffectAttackInUpdate, b, e),
                RedirectCalls(chara::uEnemy2c::kDispEffectAttack, hook(&Hook_CrawlerAttack), 0, b, e),
                RedirectCalls(chara::uEnemy34::kPutAttackEffect, hook(&Hook_SpiderAttack), 0, b, e),
                RedirectCalls(chara::uEnemy43::kDispEffectAttack, hook(&Hook_MarcusAttack), 0, b, e),
                RedirectCalls(queen01::uEnemy46::kPlayHitSE, hook(&Hook_QueenHitSound), 0, b, e),
                RedirectCalls(monkey::uEnemy39::kPutAttackEffect, hook(&Hook_EliminatorAttack), 0, b, e),
                RedirectCalls(monkey::uEnemy39::kPlayHitSE, hook(&Hook_EliminatorHitSound), 0, b, e),
                RedirectCalls(chara::uLeechBase::kDispEffectAttack, hook(&Hook_LeechAttack), 0, b, e),
                RedirectCalls(chara::uLeechBase::kDispEffectCrush, hook(&Hook_LeechCrush), 0, b, e),
                RedirectCalls(chara::uEnemy10::kEffectBomb, hook(&Hook_ZombieBurst), 0, b, e),
                RedirectCalls(chara::uEnemy3a::kDispEffectDamage, hook(&Hook_CenturionDamage), 0, b, e),
            };
            // effectBomb's kill count and death report, skipped while a puppet draws it.
            bool burst = RedirectBranch(chara::uEnemy10::kEffectBombUniqueActionLegs, kCallRel32, ::game::achievement::sAchievementUnlocker::kOnUniqueAction,
                                        reinterpret_cast<uintptr_t>(&Hook_BurstUniqueAction)) &&
                         RedirectBranch(chara::uEnemy10::kEffectBombUniqueActionHead, kCallRel32, ::game::achievement::sAchievementUnlocker::kOnUniqueAction,
                                        reinterpret_cast<uintptr_t>(&Hook_BurstUniqueAction)) &&
                         RedirectBranch(chara::uEnemy10::kEffectBombDeadCheck, kCallRel32, chara::uEnemyBase::kDeadCheck,
                                        reinterpret_cast<uintptr_t>(&Hook_BurstDeadCheck));
            InstallRoutineSpawns();
            Log("coop: fx: enemy attack effects hooked (call sites): Hunter %d+%d, Stinger %d, Cerberus %d, Proto-Tyrant %d, Plague Crawler %d, "
                "spider %d, Marcus %d, Queen Leech's sound %d, Eliminator %d+%d, leech %d+%d; zombie bursts %d (draw-only %s), Centurion %d",
                attacks[0], attacks[1], attacks[2], attacks[3], attacks[4], attacks[5], attacks[6], attacks[7], attacks[8], attacks[9],
                attacks[10], attacks[11], attacks[12], attacks[13], burst ? "ok" : "FAILED", attacks[14]);
        }
        if (!Opt().effectLog)
            return;
        int a = RedirectCalls(sGameEffect::kCallEffect, reinterpret_cast<void*>(&Hook_CallEffect));
        int b = RedirectCalls(sGameEffect::kCallEffectSet, reinterpret_cast<void*>(&Hook_CallEffectSet), sGameEffect::kCallEffectSetInCallEffect);
        int c = RedirectCalls(sGameEffect::kCallEffectCommon, reinterpret_cast<void*>(&Hook_CallEffectCommon));
        int d = RedirectCalls(chara::sWeapon::kWeaponSeRequest, reinterpret_cast<void*>(&Hook_WeaponSe));
        Log("coop: fx: effect_log on: callEffect %d call sites, the effect-set spawn %d, the common-provider callEffect %d, "
            "weapon sounds %d",
            a, b, c, d);
    }

    void EffectDebugWear(int item, int amount)
    {
        Guarded([&] {
            auto players = chara::sPlayer::m_instance;
            auto items = chara::sItem::m_instance;
            auto unit = players != nullptr ? players->mpControlled : nullptr;
            if (unit == nullptr || items == nullptr)
                return;
            auto bag = items->GetCharBag(static_cast<int32_t>(static_cast<chara::uCharaBase*>(unit)->getCharaID()));
            if (bag == nullptr)
                return;
            int32_t ids[enhanced::coop::kBagGridSlots];
            for (int i = 0; i < enhanced::coop::kBagGridSlots; i++)
                ids[i] = bag->mSlots[i].mId;
            int slot = enhanced::coop::BagSlotOf(ids, item);
            bool added = false;
            if (slot < 0)
            {
                int got = bag->GetItem(item, amount > 0 ? amount : 1);
                added = got >= 0 && got < enhanced::coop::kBagGridSlots;
                slot = added ? got : -1;
            }
            if (slot < 0)
            {
                Log("coop: fx: test: item %d isn't in the bag and doesn't fit: nothing worn", item);
                return;
            }
            int32_t weapon = bag->EquipWeapon(slot);
            Log("coop: fx: test: item %d in bag slot %d%s is weapon %d; equipped as the inventory does (was %u)", item, slot,
                added ? " (added)" : "", weapon, unit->mWeapon);
            if (weapon >= 0)
                enhanced::coop::WearLocalLoaded(unit, static_cast<uint32_t>(weapon), "test wear", true);
        });
    }

    void EffectOnHitEffect(const std::vector<uint8_t>& payload)
    {
        combat::HitEffect m;
        if (!combat::Decode(payload, m))
        {
            Log("coop: fx: HitEffect (%zu bytes) malformed", payload.size());
            return;
        }
        Guarded([&] { Play(m); });
    }

    void EffectOnEffectSpawn(const std::vector<uint8_t>& payload)
    {
        combat::EffectSpawn m;
        if (!combat::Decode(payload, m))
        {
            Log("coop: fx: EffectSpawn (%zu bytes) malformed", payload.size());
            return;
        }
        Guarded([&] { PlaySpawn(m); });
    }

    void EffectLogSummary()
    {
        if (s_fxSent + s_fxPlayed + s_fxSkipped + s_fxNoTarget != 0)
            Log("coop: fx: hit effects sent %u played %u (ours, drawn already %u; no puppet or player %u); attack effects sent %u played %u", s_fxSent,
                s_fxPlayed, s_fxSkipped, s_fxNoTarget, s_fxAttackSent, s_fxAttackPlayed);
        if (s_spawnSent + s_spawnPlayed + s_spawnNoTarget + s_spawnSkipped != 0)
            Log("coop: fx: routine spawns sent %u (not sendable %u) played %u (no puppet or player %u)", s_spawnSent, s_spawnSkipped, s_spawnPlayed,
                s_spawnNoTarget);
        if (!Opt().effectLog || s_counts.empty())
            return;
        std::string line;
        for (const auto& [key, n] : s_counts)
        {
            char part[64];
            std::snprintf(part, sizeof(part), " 0x%06X/%s %u", static_cast<unsigned>(key.first), WhoName(key.second), n);
            line += part;
        }
        Log("coop: fx: totals (caller/unit spawns):%s", line.c_str());
    }
}
