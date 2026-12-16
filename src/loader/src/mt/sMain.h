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

        /// One frame of the main loop: the units' moves (some move lines run on job threads and are waited for).
        /// sGameMain::move (0x67CD00, vtable 0xCF8278 + 0x18) calls it first (0x67CD09), on the game thread.
        /// @address 0x759C70
        void move();

        /// The main loop.
        /// @address 0xE2D904
        static inline sMain*& mpInstance = interop::ref<sMain*>(0xE2D904);
    };
    static_assert(offsetof(sMain, mFps) == 0x38);
}
