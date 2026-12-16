#pragma once

// sMain: MT Framework's main loop (sMain::move 0x759C70).

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace mt
{
    /// The main loop. The game counts its sound fades in frames of mFps.
    class sMain
    {
    public:
        uint8_t _00[0x38];
        float mFps; ///< +0x38, frames a second (the pause menu's volume fades are its mFadeTime x mFps frames)

        /// The main loop.
        /// @address 0xE2D904
        static inline sMain*& mpInstance = interop::ref<sMain*>(0xE2D904);
    };
    static_assert(offsetof(sMain, mFps) == 0x38);
}
