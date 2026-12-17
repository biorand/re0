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

        // The menus' message box (the line at the bottom of the inventory, its Yes/No questions).

        /// Keeps the message when it ends (a Mes_Start2 that waits for a key).
        /// @address 0x5D4E50
        void Mes_DisableClearOnEnd();

        /// Clears the message.
        /// @address 0x5D4E70
        void Mes_Done();

        /// Runs a question: 0 once it is answered, with the choice (1-based) in selection.
        /// @address 0x5D4EC0
        int Mes_Main(int* selection);

        /// Puts the question's cursor on choice index.
        /// @address 0x5D4F00
        void Mes_SetSelection(uint32_t index);

        /// Shows message id of group type with message id2 of group type2 in it (an item's name), param -1 for none.
        /// @address 0x5D4F20
        void Mes_Start2(int type, uint32_t id, int type2, uint32_t id2, int param);

        /// Whether a message waits for a key: the menus do nothing else meanwhile.
        /// @address 0x5D50F0
        bool Mes_isPadWait();

        /// The message (group 2) of item id: its name.
        /// @address 0x5D63D0
        uint32_t getItemMessageId(int id);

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
