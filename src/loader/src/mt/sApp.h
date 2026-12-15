#pragma once

// mt\system\sApp.cpp

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace mt
{
    /// The application.
    class sApp
    {
    public:
        uint8_t _00[0x20];
        uint8_t mRunInBackground; ///< +0x20, 0: the main loop skips frames while the window is unfocused.

        /// The application.
        /// @address 0xE2D82C
        static inline sApp*& mpInstance = interop::ref<sApp*>(0xE2D82C);
    };
    static_assert(offsetof(sApp, mRunInBackground) == 0x20);
}
