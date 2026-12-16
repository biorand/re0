#pragma once

// prog\game\gui\sGameGUI.cpp

#include "interop/interop.h"
#include "mt/rGUIMessage.h"

#include <cstddef>
#include <cstdint>

namespace game::gui
{
    /// The in-game message (the room's start caption and the like).
    class uGUIInGameMessage
    {
    public:
        uint8_t _00[0x284];
        int32_t mPhase; ///< +0x284, 0 the text typing, 5 the full text held for mHoldLeft s, 6 / 7 closed.
        uint8_t _288[0x294 - 0x288];
        float mHoldLeft; ///< +0x294
        uint8_t _298[0x2AF - 0x298];
        uint8_t mAgain; ///< +0x2AF, 0: phase 5's end closes it.
    };
    static_assert(offsetof(uGUIInGameMessage, mPhase) == 0x284);
    static_assert(offsetof(uGUIInGameMessage, mHoldLeft) == 0x294);
    static_assert(offsetof(uGUIInGameMessage, mAgain) == 0x2AF);

    /// The game's GUI system; co-op uses its messages: the loaded message groups and the in-game message.
    class sGameGUI
    {
    public:
        static constexpr int kGroupCount = 19;

        /// The text language's short name ("eng", "jpn", "fre", "ger", "ita", "spa", "chS", "chT"), from +0x28.
        /// @address 0x5D6400
        const char* getLanguageShortName();

        uint8_t _00[0x158];
        mt::rGUIMessage* mpGroups[kGroupCount]; ///< +0x158, by group (0x11 win\hd_saveload).
        int32_t mGroupRefs[kGroupCount];    ///< +0x1A4, 0: the group isn't loaded.
        uint8_t _1F0[0x3B0 - 0x1F0];
        uGUIInGameMessage* mpInGameMessage; ///< +0x3B0

        /// The game's GUI system: MT Framework's sGUI singleton (sGUI::mpInstance), which is an sGameGUI.
        /// @address 0xE2DAA4
        static inline sGameGUI*& mpInstance = interop::ref<sGameGUI*>(0xE2DAA4);
    };
    static_assert(offsetof(sGameGUI, mpGroups) == 0x158);
    static_assert(offsetof(sGameGUI, mGroupRefs) == 0x1A4);
    static_assert(offsetof(sGameGUI, mpInGameMessage) == 0x3B0);
}
