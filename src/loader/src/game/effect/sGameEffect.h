#pragma once

// prog\game\effect\sGameEffect.cpp: the path is a guess, next to the other game::effect classes. The game's effect
// system: every particle effect (muzzle flashes, blood, sparks, smoke, fire) is spawned through it. Its functions are
// __thiscall on the instance (*0xE2DA7C, sEffect::mpInstance in the symbol list) and return an EffectHandle through a
// hidden pointer (the first stack argument).

#include "game/chara/uCharaBase.h"
#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::effect
{
    /// The effect system.
    class sGameEffect
    {
    public:
        /// A spawned effect: what callEffect returns. The null handle (nullHandle) when nothing was spawned.
        struct EffectHandle
        {
            uint32_t mId;     ///< +0x00
            uint32_t mSerial; ///< +0x04
        };

        /// callEffect(EffectHandle* out, uCharaBase* unit, rEffectProvider* provider, u32 effectNo, uModel* model,
        /// int joint, const MtVector3& pos, const MtVector3& rot, const ColorParam& color, u32 flags), `ret 0x28`:
        /// effect effectNo of the provider at pos (on the model's joint, -1 none). A null provider spawns nothing.
        /// Every effect with a provider of its own comes through it (134 call sites), e.g. the muzzle flash
        /// (uPlayerBase::createWeaponEffect) and the enemies' blood (uEnemyBase::__enemyGetDamageEffect).
        /// @address 0x55A6D0
        static constexpr uintptr_t kCallEffect = 0x55A6D0;

        /// Spawns from a provider's effect set (no Switch name): (EffectHandle* out, uCharaBase* unit,
        /// rEffectProvider* provider, u32 effectNo, EffectSetParam* param, u32, u32), `ret 0x1C`. callEffect calls it
        /// (at 0x55A785), and 23 other call sites do directly.
        /// @address 0x55A4D0
        static constexpr uintptr_t kCallEffectSet = 0x55A4D0;
        /// The call in callEffect that goes to kCallEffectSet (not another spawn of its own).
        static constexpr uintptr_t kCallEffectSetInCallEffect = 0x55A785;

        /// callEffect(uCharaBase*, CMN_PROV_ID, u32, uModel*, int, const MtVector3&, const MtVector3&, const
        /// ColorParam&, u32), `ret 0x28`: callEffect with one of the common providers (by id).
        /// @address 0x55A800
        static constexpr uintptr_t kCallEffectCommon = 0x55A800;
        /// The call in it that goes to kCallEffect.
        static constexpr uintptr_t kCallEffectInCallEffectCommon = 0x55A84F;

        /// callEffect (kCallEffect), for a call the game makes elsewhere (co-op replays an enemy routine's one-shot
        /// effects on the other PC's puppet). `color` is a ColorParam (its first words: the colour, 0x10).
        EffectHandle* callEffect(EffectHandle* out, chara::uCharaBase* unit, void* provider, uint32_t no, void* model, int joint,
                                 const float* pos, const float* rot, const void* color, uint32_t flags)
        {
            return reinterpret_cast<CallEffectFn>(kCallEffect)(this, out, unit, provider, no, model, joint, pos, rot, color, flags);
        }
        /// callEffect with a common provider (kCallEffectCommon), as above.
        EffectHandle* callEffectCommon(EffectHandle* out, chara::uCharaBase* unit, uint32_t providerId, uint32_t no, void* model, int joint,
                                       const float* pos, const float* rot, const void* color, uint32_t flags)
        {
            return reinterpret_cast<CallEffectCommonFn>(kCallEffectCommon)(this, out, unit, providerId, no, model, joint, pos, rot, color, flags);
        }
        using CallEffectFn = EffectHandle*(__thiscall*)(sGameEffect* self, EffectHandle* out, chara::uCharaBase* unit, void* provider, uint32_t no,
                                                         void* model, int joint, const float* pos, const float* rot, const void* color, uint32_t flags);
        using CallEffectCommonFn = EffectHandle*(__thiscall*)(sGameEffect* self, EffectHandle* out, chara::uCharaBase* unit, uint32_t providerId,
                                                               uint32_t no, void* model, int joint, const float* pos, const float* rot, const void* color,
                                                               uint32_t flags);

        /// The effect system (sEffect::mpInstance in the symbol list).
        /// @address 0xE2DA7C
        static inline sGameEffect*& m_instance = interop::ref<sGameEffect*>(0xE2DA7C);

        /// The null handle (what a spawn returns when nothing was spawned).
        /// @address 0xD963CC
        static inline const EffectHandle& nullHandle = interop::ref<const EffectHandle>(0xD963CC);
    };
    static_assert(offsetof(sGameEffect::EffectHandle, mSerial) == 0x04);
}
