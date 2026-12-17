#pragma once

// prog\game\flag\sFlagManager.cpp: the exe has no path for it, so the path is a guess.

#include "interop/interop.h"

#include <cstdint>

namespace game::flag
{
    /// The story flags (2272 bits, saved with the game).
    /// @address vtable 0xCD9184
    class sFlagManager
    {
    public:
        /// The value of flag id: 0 or 1.
        /// @address 0x59B8D0
        uint32_t get(uint32_t id);

        /// The story flags.
        /// @address 0xDCC014
        static inline sFlagManager*& m_instance = interop::ref<sFlagManager*>(0xDCC014);
    };
}
