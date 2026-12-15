#pragma once

// prog\game\flag\sFlagManager.cpp: the exe has no path for it, so the path is a guess.

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::flag
{
    /// The story flags: 2272 bits (0x47 words), saved with the game (see the Co-op wiki page, Shared state). The
    /// constructor is 0x59B6F0.
    /// @address vtable 0xCD9184
    class sFlagManager
    {
    public:
        /// Sets flag id to value with its side effects (an enemy flag spawns its enemy at once, a room's flags
        /// update its state). What script ops, items, rooms and the new game call (83 callers).
        /// @address 0x59BD50
        void set(uint32_t id, uint32_t value);

        /// Sets an enemy flag (0x312..0x411) the way op SetEnemyFlag (0x27) does: it first asks for the enemy's
        /// resources (mLoadState 1) and sets the flag, spawning the enemy, on a later call once they have loaded.
        /// @return not 0 (al) once the flag is set.
        /// @address 0x59C320
        uint8_t setEnemyAsync(uint32_t id, uint32_t value);

        /// Sets the bit only, without side effects.
        /// @address 0x59CD20
        void setWithoutCheck(uint32_t id, uint32_t value);

        uint8_t _00[0x20];
        uint32_t mBits[0x47]; ///< +0x20, the flags: flag n is bit n & 31 of word n >> 5.
        /// +0x13C, setEnemyAsync's load: 0 idle, 1 loading. One for every caller: whichever call comes next once
        /// the resources have loaded sets its flag.
        int32_t mLoadState;

        /// The story flags.
        /// @address 0xDCC014
        static inline sFlagManager*& m_instance = interop::ref<sFlagManager*>(0xDCC014);
    };
    static_assert(offsetof(sFlagManager, mBits) == 0x20);
    static_assert(offsetof(sFlagManager, mLoadState) == 0x13C);
}
