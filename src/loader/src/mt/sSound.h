#pragma once

// sSound: the name is a guess. The wiki's Enemy Spawn Format page calls the sound bank functions 0x645790 and
// 0x647E60 sSound's; the functions below are next to them and run on the same object. MT Framework has an sSound.

#include "interop/interop.h"

#include <cstdint>

namespace mt
{
    /// The sound system: the BGM and the sound effects.
    class sSound
    {
    public:
        /// Plays the BGM the BGM flags (0x812..0x8DF) ask for. Op SetBGMFlag (0x2D) calls it after setting one
        /// (0x577E5C).
        /// @address 0x643490
        void refreshBgm();

        /// Plays sound effect se at pos (x, y, z, w).
        /// @address 0x644740
        void playSe(const float* pos, uint32_t se, uint32_t volume, uint32_t flags);

        /// The sound system.
        /// @address 0xDD20A0
        static inline sSound*& instance = interop::ref<sSound*>(0xDD20A0);
    };
}
