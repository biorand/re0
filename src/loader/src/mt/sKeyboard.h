#pragma once

// mt\device\sKeyboard.cpp (the game's sGameKeyboard derives from it)

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace mt
{
    /// The keyboard: 256-bit sets of keys by virtual-key code, updated once a frame through DirectInput (move
    /// 0x807A40, updateState 0x807E10; the DIK codes go through the table at +0x20). VK_SHIFT, VK_CONTROL and VK_MENU
    /// (0x10..0x12) also stand for their left and right keys. The keymap's slots read them (cPlayerPad's keyboard half,
    /// vtable 0xCE54C0: +0x44 Action held reads mOn, +0x48 and +0x4C read mTrg).
    class sKeyboard
    {
    public:
        static constexpr uint32_t kWords = 8;

        uint8_t _00[0x120];
        uint32_t mOn[kWords];  ///< +0x120, the keys held now.
        uint32_t mOld[kWords]; ///< +0x140, the keys held the frame before.
        /// +0x160, the keys pressed this frame. The game reads Esc (0x1B) as Cancel (uGameGUI::getPadTrigger), Enter
        /// as Confirm, Alt (0x12) as the pause key (sGamePause, 0x601807; the loader hides it from that check, pausemenu.cpp),
        /// and Shift, Alt or Esc as a movie's skip.
        uint32_t mTrg[kWords];
        uint32_t mRelease[kWords]; ///< +0x180, the keys released this frame.
        uint32_t mChange[kWords];  ///< +0x1A0, the keys pressed or released this frame.
        uint32_t mRepeat[kWords];  ///< +0x1C0, the keys held long enough to repeat this frame (timers from +0x1E0).

        /// Whether the key with virtual-key code vk is held.
        bool on(uint32_t vk) const { return vk < 256 && ((mOn[vk >> 5] >> (vk & 31)) & 1) != 0; }

        /// Whether the key with virtual-key code vk went down this frame.
        bool pressed(uint32_t vk) const { return vk < 256 && ((mTrg[vk >> 5] >> (vk & 31)) & 1) != 0; }

        /// One frame: mOld = mOn, mOn from DirectInput (updateState, only while sApp::mActive), then mTrg, mRelease,
        /// mChange and mRepeat from them. sGameKeyboard::move (0x5F5CF0, vtable 0xCE45E8 + 0x18) calls it first (0x5F5CF9)
        /// and then clears the mouse buttons (VK 1, 2, 4) while the cursor is off the picture.
        /// @address 0x807A40
        void move();

        /// The keyboard (a game::keyboard::sGameKeyboard).
        /// @address 0xE2E148
        static inline sKeyboard*& mpInstance = interop::ref<sKeyboard*>(0xE2E148);
    };
    static_assert(offsetof(sKeyboard, mOn) == 0x120);
    static_assert(offsetof(sKeyboard, mTrg) == 0x160);
    static_assert(offsetof(sKeyboard, mRelease) == 0x180);
    static_assert(offsetof(sKeyboard, mChange) == 0x1A0);
    static_assert(offsetof(sKeyboard, mRepeat) == 0x1C0);
}
