#pragma once

// prog\game\gui\cGUIObjMessageGame.cpp: the path is a guess (the class is game::gui::cGUIObjMessageGame).

#include "mt/cGUIInstance.h"

namespace game::gui
{
    /// A text object of a game GUI (a menu row's label, a value).
    class cGUIObjMessageGame : public mt::cGUIObject
    {
    public:
        /// Clears the displayed game message.
        /// @address 0x5F2670
        void clearMessageGame();

        /// Shows text (UTF-8, with the message tags such as <CNTR>) instead of a message. It keeps the pointer, so the
        /// text must outlive the object (the Options menu's Video page values use it, 0x5F2E40 in optionsmenu.cpp).
        /// @address 0x5F2E40
        void setMessage(const char* text);
    };
}
