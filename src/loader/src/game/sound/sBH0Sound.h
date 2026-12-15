#pragma once

// prog\game\sound\sBH0Sound.cpp: the path is a guess, next to prog\game\sound\SoundData.cpp. The game's sound system
// (MT Framework's sSound under it); the sound bank functions 0x645790 and 0x647E60 are its too.

#include "interop/interop.h"

#include <cstdint>

namespace game::sound
{
    /// The sound system: the BGM and the sound effects.
    class sBH0Sound
    {
    public:
        /// Plays the BGM the BGM flags (0x812..0x8DF) ask for. Op SetBGMFlag (0x2D) calls it after setting one
        /// (0x577E5C).
        /// @address 0x643490
        void BgmPlay();

        /// Plays sound effect se at pos (x, y, z, w).
        /// @address 0x644740
        void FXReq3D(const float* pos, uint32_t se, uint32_t volume, uint32_t flags);

        /// The sound system.
        /// @address 0xDD20A0
        static inline sBH0Sound*& mpInstance = interop::ref<sBH0Sound*>(0xDD20A0);
    };
}
