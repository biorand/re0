#pragma once

// prog\game\sound\sBH0Sound.cpp: the path is a guess, next to prog\game\sound\SoundData.cpp. The game's sound system
// (MT Framework's sSound under it); the sound bank functions 0x645790 and 0x647E60 are its too.

#include "game/sound/sSoundManager.h"
#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::sound
{
    /// The sound system: the BGM and the sound effects (its DTI's parent is sSoundManager's).
    class sBH0Sound : public sSoundManager
    {
    public:
        /// Plays the BGM the BGM flags (0x812..0x8DF) ask for. Op SetBGMFlag (0x2D) calls it after setting one
        /// (0x577E5C).
        /// @address 0x643490
        void BgmPlay();

        /// Brings the BGM and ambience volumes back over `frames`, after the pause menu's start turned them down to 30%
        /// (0x643C10, 0x5CCC2A). The pause menu's phaseGameReset (0x5CCA04) calls it with uGUIPause::mFadeTime x
        /// mt::sMain::mFps. Our name (between DemoBGMFade and DemoMasterVolSet in the exe's name order).
        /// @address 0x643B00
        void DemoMasterVolReset(uint16_t frames);

        /// Plays sound effect se at pos (x, y, z, w).
        /// @address 0x644740
        void FXReq3D(const float* pos, uint32_t se, uint32_t volume, uint32_t flags);

        /// Plays sound effect se (not placed). The single-player character change (0x60712C) plays 0xA4B and 0xA4C with
        /// (0xFF, 0xFF, 0x7F); the meaning of the three is not known.
        /// @address 0x644940
        void FXReq(uint32_t se, uint8_t a, uint8_t b, uint8_t c);

        /// The sound system.
        /// @address 0xDD20A0
        static inline sBH0Sound*& mpInstance = interop::ref<sBH0Sound*>(0xDD20A0);
    };
}
