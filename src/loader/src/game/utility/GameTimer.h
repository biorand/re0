#pragma once

// prog\game\utility\GameTimer.cpp: the path is a guess, from the namespace (game::utility).

#include <cstddef>
#include <cstdint>

namespace game::utility
{
    /// A countdown timer, as the title's idle timer (uGUITitle +0x28C). Not an MtObject: no DTI.
    class GameTimer
    {
    public:
        /// Advances the timer if it is running. True once it has run out, or when it isn't running (mFlags & 1
        /// clear); false while it runs or is paused (mFlags & 4).
        /// @address 0x65E600
        bool updateSecond();

        uint8_t _00[0x10]; // +0x04 the time it restarts from, +0x08 the time left (types not known yet)
        uint32_t mFlags;   ///< +0x10, 1 running, 2 expired, 4 paused.
    };
    static_assert(offsetof(GameTimer, mFlags) == 0x10);
}
