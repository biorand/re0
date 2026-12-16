#pragma once

// aTitle: the exe has no path for it; the folder is a guess.

#include "interop/interop.h"
#include "mt/MtDTI.h"

#include <cstddef>
#include <cstdint>

namespace game::gui
{
    class uGUITitle;
}

namespace game::area
{
    /// The title screen's area.
    /// @address vtable 0xCB5DA0
    class aTitle
    {
    public:
        /// Its vtable: an area's first word.
        static constexpr uintptr_t kVtable = 0xCB5DA0;

        /// Its type, to change to it (mt::sArea::jump).
        /// @address 0xDCC140
        static inline mt::MtDTI& DTI = interop::ref<mt::MtDTI>(0xDCC140);

        /// Set when a game goes back to the title so that it opens at its main menu (state 0x1F): the game over
        /// (sGameOver::youAreDeadUpdate, 0x5AE775), the pause menu's Quit Game (0x6017BA), the Options' Quit Game
        /// (0x5CBEA7). cRoomPhaseExit goes to the title only while it is 1.
        /// @address 0xDCC131
        static inline uint8_t& msbGameReset = interop::ref<uint8_t>(0xDCC131);

        uint8_t _00[0x38];
        /// +0x38, the title's GUI (its init, 0x4082E0, makes it; aTitle::move reads it here).
        gui::uGUITitle* mpGUI;
    };
    static_assert(offsetof(aTitle, mpGUI) == 0x38);
}
