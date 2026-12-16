#pragma once

// prog\game\chara\player\think\cPlayerSubThink.cpp

#include "game/chara/player/think/cPlayerThink.h"

namespace game::chara
{
    /// The partner AI's think (0x1A0 bytes; ctor 0x4F3540). Its updatePad runs SubThinkTable[mAiType]
    /// (0xD89988, 21 routines) unless the state is 2 or 3. Routine 5 (0x4EF350, the fight) reads its unit's attacker
    /// (uPlayerBase +0x68FC) at step 6 with no null check (0x4EF702); its own way out to routine 0 zeroes mAiType,
    /// mAiStep and +0xFC (0x4EF3DD).
    /// @address vtable 0xCC99B8
    class cPlayerSubThink : public cPlayerThink
    {
    public:
        /// The partner AI's think (vtable +0x14), called from the player's update (0x513190).
        /// @address 0x4F7E30
        void updatePad(uPlayerBase* unit);

        static constexpr uintptr_t kVtable = 0xCC99B8;
        static constexpr int32_t kAiEscape = 4; ///< routine 4 (0x4EEB50): away from the target; asserts with none (0x4F4E9B)
        static constexpr int32_t kAiFight = 5;  ///< routine 5 (0x4EF350): shoots, aims at the attacker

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
