#pragma once

// prog\game\chara\player\uPlayerBase.cpp

#include "game/chara/player/think/cPlayerThink.h"
#include "game/chara/uCharaBase.h"
#include "game/effect/sGameEffect.h"

#include <cstddef>
#include <cstdint>

#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof" // a subclass isn't standard-layout; the offsets are the exe's
#endif

namespace game::chara
{
    /// A player: Rebecca or Billy, each with a main and a demo vtable (see the Co-op wiki page, Player unit layout).
    /// @address vtable 0xCCFD10
    class uPlayerBase : public uCharaBase
    {
    public:
        static constexpr uintptr_t kRebeccaVtable = 0xCCFD10, kRebeccaDemoVtable = 0xCCF900;
        static constexpr uintptr_t kBillyVtable = 0xCCF5A0, kBillyDemoVtable = 0xCCFA50;

        /// A row of pl_damage.inl's reaction table: the damage state's kind (changeState(2, kind)) and motions.
        struct Reaction
        {
            int32_t mKind;        ///< +0x00, 1/2 reactions, 5..9 grabs (their enemy drives them), 17..19 deaths
            int32_t mMotionFront; ///< +0x04
            int32_t mMotionBack;  ///< +0x08, -1 none
            float mSpeed;         ///< +0x0C
        };
        struct ReactionGroup
        {
            Reaction* mpBegin;
            Reaction* mpEnd;
        };
        static constexpr int kReactionGroups = 4;

        /// The reaction table onHit() reads by group and index.
        /// @address 0xD8D6F8
        static inline ReactionGroup (&sReactions)[kReactionGroups] = interop::ref<ReactionGroup[kReactionGroups]>(0xD8D6F8);

        /// The kind of row (group, index), or -1 when there is no such row.
        static int32_t reactionKind(uint32_t group, uint32_t index)
        {
            if (group >= static_cast<uint32_t>(kReactionGroups))
                return -1;
            const ReactionGroup& g = sReactions[group];
            return g.mpBegin != nullptr && g.mpEnd > g.mpBegin && index < static_cast<uint32_t>(g.mpEnd - g.mpBegin) ? g.mpBegin[index].mKind : -1;
        }

        /// Plays player motion with the AI's flags (what the partner AI calls).
        /// @address 0x509730
        void animSet(uint32_t motion, uint32_t flags, float interp, float start);

        /// The weapon number used with the player type to select a character resource.
        /// @address 0x50F740
        uint32_t getWeaponNo() const;

        /// The chara type of the weapon in the hand: equipWeapon makes it with sGameChara::create(kWeaponCharaType, weapon),
        /// which binds the resource as it is then (sGameChara::charLoad, once).
        static constexpr int kWeaponCharaType = 0x74;
        /// The molotov's weapon id.
        static constexpr uint32_t kWeaponMolotov = 14;

        /// The hide reason (uGameModel::setModelVisible) of the weapon unit in the hand: hideWeapon (0x50F8B0, e.g. the
        /// molotov's throw) sets it, dispWeapon (0x50D670) and equipFireBottle take it back.
        static constexpr uint32_t kWeaponHideReason = 1;

        /// Lights the molotov's flame (effect 6 of the weapon unit's effect provider) unless its handle mFireBottle is
        /// live, and shows the bottle; a live flame is moved to the bottle's scene (+0x234 of the effect). The game calls
        /// it from equipWeapon, dispWeapon, the throw's relight (0x504462), a hit and resetPlayerState.
        /// @address 0x50D6E0
        void equipFireBottle();

        /// Shows the weapon worn: the hand's parts for it (cPartsSelector +0x67CC), the weapon unit visible, the molotov lit
        /// (equipFireBottle). Nothing for weapon 0. The inventory calls it after equipWeapon (applyPlayerStatus 0x5D7720),
        /// cPlayerThink::notifyActionChange on an action change.
        /// @address 0x50D670
        void dispWeapon();

        /// The hand pose of the weapon worn (vtable +0xC4 on motion layer 3: the handguns, the shotgun's and grenade
        /// launchers' kinds; nothing for the others, the SMG among them). The inventory calls it after dispWeapon.
        /// @address 0x516630
        void resetWeaponAnim();

        /// Wears weapon (an item id: what sItem::ItemtoWeapon gives). The molotov's flame is lit here (equipFireBottle
        /// 0x50D6E0: effect 6 of the bottle unit's effect provider, handle mFireBottle), so it gets nothing unless the
        /// weapon's resource was loaded before (sGameChara::preLoad, then isLoadEnd).
        /// @address 0x50D870
        void equipWeapon(uint32_t weapon);

        /// The condition the life and the poison give (what mCondition gets): 0 Fine, 1 Caution (life under 100, or
        /// poisoned), 2 Danger (life under 40).
        /// @address 0x50A810
        uint32_t checkCondition();

        /// Stores checkCondition() in mCondition and has the think play that condition's motions
        /// (cPlayerThink::changeCondition, 0x4F8960). The inventory calls it when a heal changed the condition (0x5D789D).
        /// Our name.
        /// @address 0x50A710
        void updateCondition();

        /// mStatus &= ~bits, under the lock (+0x67A0).
        /// @address 0x512050
        void offPlayerFlag(uint32_t bits);

        /// A hit (vtable +0x88): routes it through pl_damage.inl's table by group and index.
        /// @address 0x512570
        uint32_t onHit(void* attacker, float* hitPos, uint32_t group, uint32_t index, uint32_t extra);

        /// Sets the grab phase (mGrabPhase) and what goes with it.
        /// @address 0x517340
        void setLeverFlag(uint32_t phase);

        /// onHit through the vtable (+0x88; 0x512570 in all four player vtables), so a hook on the slot runs.
        /// @address vtable +0x88
        uint32_t hit(void* attacker, float* hitPos, uint32_t group, uint32_t index, uint32_t extra)
        {
            return interop::vcall<0x88, &uPlayerBase::hit>(this, attacker, hitPos, group, index, extra);
        }

        uint8_t _67A0[0x67B8 - 0x67A0]; // +0x67A0 the lock of mStatus
        cPlayerThink* mpThink;          ///< +0x67B8
        uint8_t _67BC[0x6838 - 0x67BC];
        uCharaBase* mpWeaponModel; ///< +0x6838, the weapon unit in the hand (a CharaSubInfo: getModel 0x7EB9F0 reads it).
        uint8_t _683C[0x68BC - 0x683C];
        uint32_t mCondition; ///< +0x68BC
        uint8_t _68C0[0x68C4 - 0x68C0];
        uint32_t mStatus; ///< +0x68C4, 0x1 poison, 0x100 a hit only takes life, 0x1C0 cleared by the release (0x516440).
        uint8_t _68C8[0x68FC - 0x68C8];
        uCharaBase* mpAttacker; ///< +0x68FC, the enemy attacking this player.
        uint8_t _6900[0x6950 - 0x6900];
        uint32_t mWeapon; ///< +0x6950, the weapon worn.
        uint32_t mAimDir; ///< +0x6954
        uint8_t _6958[0x69CC - 0x6958];
        uint32_t mGrabPhase; ///< +0x69CC, written by setLeverFlag.
        uint8_t _69D0[0x6A00 - 0x69D0];
        uCharaBase* mpHeld; ///< +0x6A00, the object the player holds (0x5175C0 / 0x516600).
        uint8_t _6A04[0x6A38 - 0x6A04];
        /// +0x6A38, the molotov's flame: equipFireBottle lights it unless it is live, equipWeapon and the throw destroy it.
        effect::sGameEffect::EffectHandle mFireBottle;
        uint8_t _6A40[0x6A44 - 0x6A40];
        /// +0x6A44, a second model of the character's (a uAttachModel, vtable 0xCC1790), made by setCharaResource
        /// (0x516ADA) when the character's resource has it, attached to the player (its +0x30 parent) and moved on
        /// sUnit line 15. Its move (uAttachModel::move, 0x652E80) copies the parent's flags, motions and joints but
        /// not its alpha (+0x158), and updateModelVisible (0x517AC0) copies the visibility. Null without one.
        unit::uGameModel* mpAttachModel;
    };
    static_assert(offsetof(uPlayerBase, mpThink) == 0x67B8);
    static_assert(offsetof(uPlayerBase, mpWeaponModel) == 0x6838);
    static_assert(offsetof(uPlayerBase, mCondition) == 0x68BC);
    static_assert(offsetof(uPlayerBase, mStatus) == 0x68C4);
    static_assert(offsetof(uPlayerBase, mpAttacker) == 0x68FC);
    static_assert(offsetof(uPlayerBase, mWeapon) == 0x6950);
    static_assert(offsetof(uPlayerBase, mAimDir) == 0x6954);
    static_assert(offsetof(uPlayerBase, mGrabPhase) == 0x69CC);
    static_assert(offsetof(uPlayerBase, mpHeld) == 0x6A00);
    static_assert(offsetof(uPlayerBase, mFireBottle) == 0x6A38);
    static_assert(offsetof(uPlayerBase, mpAttachModel) == 0x6A44);
}

#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif
