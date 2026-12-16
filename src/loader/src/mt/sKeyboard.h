#pragma once

// mt\device\sKeyboard.cpp (the game's sGameKeyboard derives from it)

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace mt
{
    /// The keyboard: 256-bit sets of keys by virtual-key code, updated once a frame (sKeyboard::updateState 0x807E10).
    /// The keymap's slots read them (cPlayerPad's keyboard half, vtable 0xCE54C0: +0x44 Action held reads mOn, +0x48
    /// and +0x4C read mTrg).
    class sKeyboard
    {
    public:
        uint8_t _00[0x120];
        uint32_t mOn[8];  ///< +0x120, the keys held now.
        uint8_t _140[0x160 - 0x140];
        uint32_t mTrg[8]; ///< +0x160, the keys pressed this frame.

        /// Whether the key with virtual-key code vk is held.
        bool on(uint32_t vk) const { return vk < 256 && ((mOn[vk >> 5] >> (vk & 31)) & 1) != 0; }

        /// The keyboard.
        /// @address 0xE2E148
        static inline sKeyboard*& mpInstance = interop::ref<sKeyboard*>(0xE2E148);
    };
    static_assert(offsetof(sKeyboard, mOn) == 0x120);
    static_assert(offsetof(sKeyboard, mTrg) == 0x160);
}
