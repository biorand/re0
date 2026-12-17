#pragma once

// sKeyboard: MT Framework's keyboard (the game's is game::keyboard::sGameKeyboard, with no fields of its own here).

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace mt
{
    /// The keyboard, read through DirectInput each frame (move 0x807A40, updateState 0x807E10). Keys are Windows
    /// virtual-key codes (the DIK codes go through the table at +0x20); bit n of word n / 32 of each array is key n.
    /// VK_SHIFT, VK_CONTROL and VK_MENU (0x10..0x12) also stand for their left and right keys.
    class sKeyboard
    {
    public:
        static constexpr uint32_t kWords = 8;

        /// Whether key vk went down this frame.
        bool pressed(uint32_t vk) const { return vk < 256 && (mTrigger[vk / 32] >> (vk % 32) & 1) != 0; }

        /// Whether key vk is down.
        bool held(uint32_t vk) const { return vk < 256 && (mOn[vk / 32] >> (vk % 32) & 1) != 0; }

        uint8_t _00[0x120];
        uint32_t mOn[kWords];      ///< +0x120, down this frame
        uint32_t mOld[kWords];     ///< +0x140, down the frame before
        /// +0x160, went down this frame. The game reads Esc (0x1B) as Cancel (uGameGUI::getPadTrigger), Enter as
        /// Confirm, Alt (0x12) as the pause key (sGamePause, 0x601807), and Shift, Alt or Esc as a movie's skip.
        uint32_t mTrigger[kWords];
        uint32_t mRelease[kWords]; ///< +0x180, went up this frame
        uint32_t mChange[kWords];  ///< +0x1A0, went down or up this frame
        uint32_t mRepeat[kWords];  ///< +0x1C0, held long enough to repeat this frame (timers from +0x1E0)

        /// One frame: mOld = mOn, mOn from DirectInput (updateState, only while sApp::mActive), then mTrigger, mRelease,
        /// mChange and mRepeat from them. sGameKeyboard::move (0x5F5CF0, vtable 0xCE45E8 + 0x18) calls it first (0x5F5CF9)
        /// and then clears the mouse buttons (VK 1, 2, 4) while the cursor is off the picture.
        /// @address 0x807A40
        void move();

        /// The keyboard (a game::keyboard::sGameKeyboard).
        /// @address 0xE2E148
        static inline sKeyboard*& mpInstance = interop::ref<sKeyboard*>(0xE2E148);
    };
    static_assert(offsetof(sKeyboard, mOn) == 0x120);
    static_assert(offsetof(sKeyboard, mTrigger) == 0x160);
    static_assert(offsetof(sKeyboard, mRelease) == 0x180);
    static_assert(offsetof(sKeyboard, mChange) == 0x1A0);
    static_assert(offsetof(sKeyboard, mRepeat) == 0x1C0);
}
