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
}
