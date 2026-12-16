#pragma once

// mt\system\sMain.cpp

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
        float mFps; ///< +0x38
        uint8_t _3C[0x68 - 0x3C];
        float mDelta; ///< +0x68, the frame's length in target frames.

        /// One frame of the main loop: the units' moves (some move lines run on job threads and are waited for).
        /// sGameMain::move (0x67CD00, vtable 0xCF8278 + 0x18) calls it first (0x67CD09), on the game thread.
        /// @address 0x759C70
        void move();

        /// The main loop.
        /// @address 0xE2D904
        static inline sMain*& mpInstance = interop::ref<sMain*>(0xE2D904);
    };
    static_assert(offsetof(sMain, mFps) == 0x38);
    static_assert(offsetof(sMain, mDelta) == 0x68);
}
