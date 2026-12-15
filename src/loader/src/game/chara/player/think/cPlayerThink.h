#pragma once

// prog\game\chara\player\think\cPlayerThink.cpp

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game
{
    class uPlayerBase;

    /// A player's think: the controlled player's (vtable 0xCCBBE8, 0xD0 bytes) reads the controls, the partner's
    /// is a cPlayerSubThink (vtable 0xCC99B8), the AI. Both have the state below (see the Co-op wiki page).
    /// @address vtable 0xCCBBE8
    class cPlayerThink
    {
    public:
        /// The think's sub (mSub). Enemies ask it of their target's think (a zombie: is the player held in a grab,
        /// sub 6?).
        /// @address 0x4F9BE0
        int sub();
        static constexpr uintptr_t kSub = 0x4F9BE0;

        /// The think's state (mState); the function is a shared "+8" getter that other classes use too. Enemies
        /// ask it of their target's think (a Hunter's follow-up blow wants the player in a damage state, a Lurker
        /// swallows only a player not in one).
        /// @address 0x8FBD10
        int state();
        static constexpr uintptr_t kState = 0x8FBD10;

        /// Changes the think's state: 0 idle, 1 weapon (sub 5 fire, 6 reload), 2 damage, 3 dying.
        /// @address 0x4FB2A0
        void changeState(int state, int sub, int step);

        /// The cPlayerSubThink's think (its vtable +0x14): the partner AI, called from the player's update
        /// (0x513190).
        /// @address 0x4F7E30
        void subThink(uPlayerBase* unit);

        /// The controlled player's think (vtable +0x14): the controls.
        /// @address 0x5077E0
        void think(uPlayerBase* unit);

        /// Whether its player struggles this frame (in a grab or a pin). The controlled player's think asks the
        /// controls (0x4FAC20: a struggle button pressed); the AI's rolls by HP (0x4F56C0). What
        /// uEnemyBase::targetStruggles asks of the controlled player.
        /// @address vtable +0x34
        bool struggles() { return interop::vcall<0x34, &cPlayerThink::struggles>(this); }

        uint8_t _00[0x04];
        uPlayerBase* mpOwner; ///< +0x04, the unit it thinks for.
        int32_t mState; ///< +0x08
        int32_t mSub;   ///< +0x0C
        int32_t mStep;  ///< +0x10
    };
    static_assert(offsetof(cPlayerThink, mpOwner) == 0x04);
    static_assert(offsetof(cPlayerThink, mState) == 0x08);
    static_assert(offsetof(cPlayerThink, mSub) == 0x0C);
    static_assert(offsetof(cPlayerThink, mStep) == 0x10);

    /// The partner AI's think (0x1A0 bytes; ctor 0x4F3540). Its think (0x4F7E30) runs SubThinkTable[mAiType]
    /// (0xD89988, 21 routines) unless the state is 2 or 3. Routine 5 (0x4EF350, the fight) reads its unit's attacker
    /// (uPlayerBase +0x68FC) at step 6 with no null check (0x4EF702); its own way out to routine 0 zeroes mAiType,
    /// mAiStep and +0xFC (0x4EF3DD).
    /// @address vtable 0xCC99B8
    class cPlayerSubThink : public cPlayerThink
    {
    public:
        static constexpr uintptr_t kVtable = 0xCC99B8;
        static constexpr int32_t kAiFight = 5; ///< routine 5 (0x4EF350): shoots, aims at the attacker

        uint8_t _14[0xD0 - 0x14];
        int32_t mAiType; ///< +0xD0, the SubThinkTable index (0..20)
        int32_t mAiStep; ///< +0xD4
        uint8_t _D8[0xFC - 0xD8];
        int32_t mAiFC;   ///< +0xFC, zeroed with the two above
    };
    static_assert(offsetof(cPlayerSubThink, mAiType) == 0xD0);
    static_assert(offsetof(cPlayerSubThink, mAiStep) == 0xD4);
    static_assert(offsetof(cPlayerSubThink, mAiFC) == 0xFC);
}
