// Co-op: combat effects that the other PC should see too (the wiki's Co-op page, "Test session fixes (16 Dec
// 2026)", Combat effects).
//
// Hit effects: an enemy draws its hit effects (blood, sparks, the zombie's fire and acid) from inside its damage
// entry (vtable +0x8C), and that runs only on the PC that runs the room's AI. The calls of those effect functions in
// the damage entries are hooked: on the owner, with the other player in the room, each call also goes there as
// HitEffect (0x1D6), and that PC makes the same call on its puppet of the enemy. The shooter's PC already drew the
// generic blood of its own hit (enemy_glue.cpp, Hook_EnemyOnHit2), so that one call isn't drawn twice there.
//
// effect_log=1 (enhanced-debug.ini [coop]): every effect spawn through sGameEffect (callEffect and the effect-set
// spawn) is logged with its caller and its unit (us, the partner/puppet, an enemy's arrange slot, other units such
// as projectiles and casings), and whether it spawned (a valid handle). That is how a missing effect is checked
// without looking at the screen: the same action on both PCs should log the same callers.

#include "../coop/combat_format.h"
#include "../coop/coop.h"
#include "../guard.h"
#include "../hook.h"
#include "../log.h"
#include "game/chara/enemy/uEnemy10.h"
#include "game/chara/enemy/uEnemy2c.h"
#include "game/chara/enemy/uEnemy31.h"
#include "game/chara/enemy/uEnemy34.h"
#include "game/chara/enemy/uEnemy43.h"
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

    uint32_t s_fxSent, s_fxPlayed, s_fxSkipped, s_fxNoTarget, s_fxLogged;

    // On the owner: one of the damage entry's effect calls on `unit`, made; to the other PC if it can see it.
    void Forward(const void* unit, HitEffectFn fn, const float* pos, int32_t a, int32_t b = 0, uint8_t c = 0)
    {
        enhanced::coop::EnemyEffectRef ref;
        bool fromPeer = false;
        if (!enhanced::coop::EnemyEffectSource(unit, ref, fromPeer))
            return;
        combat::HitEffect m;
        m.enemy = combat::EnemyNetId::Arranged(ref.room, ref.slot);
        m.type = ref.type;
        m.fn = fn;
        m.flags = fromPeer ? combat::kHitEffectFromPeer : 0;
        m.c = c;
        m.a = a;
        m.b = b;
        auto enemy = static_cast<const chara::uCharaBase*>(unit);
        if (pos != nullptr)
            for (int i = 0; i < 3; i++)
                m.pos[i] = pos[i] - enemy->mPos[i];
        enhanced::coop::EnemyPostCombat(static_cast<uint16_t>(combat::CombatMessage::HitEffect), combat::Encode(m));
        s_fxSent++;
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
        float pos[4] = {enemy->mPos[0] + m.pos[0], enemy->mPos[1] + m.pos[1], enemy->mPos[2] + m.pos[2], 1.0f};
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
        default:
            return;
        }
        s_fxPlayed++;
        if (s_fxLogged++ < 100 || Opt().effectLog)
            enhanced::Log("coop: fx: the owner's hit effect on slot %u (type 0x%02X): %s (%d, %d) played on our puppet", m.enemy.slot, m.type,
                          FnName(m.fn), m.a, m.b);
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

    void EffectDebugWear(int item)
    {
        Guarded([&] {
            auto players = chara::sPlayer::m_instance;
            auto items = chara::sItem::m_instance;
            auto unit = players != nullptr ? players->mpControlled : nullptr;
            if (unit == nullptr || items == nullptr)
                return;
            int32_t weapon = items->ItemtoWeapon(static_cast<int32_t>(static_cast<chara::uCharaBase*>(unit)->getCharaID()), item);
            Log("coop: fx: test: item %d is weapon %d; wearing it (was %u)", item, weapon, unit->mWeapon);
            if (weapon >= 0)
                unit->equipWeapon(static_cast<uint32_t>(weapon));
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

    void EffectLogSummary()
    {
        if (s_fxSent + s_fxPlayed + s_fxSkipped + s_fxNoTarget != 0)
            Log("coop: fx: hit effects sent %u played %u (ours, drawn already %u; no puppet %u)", s_fxSent, s_fxPlayed, s_fxSkipped, s_fxNoTarget);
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
