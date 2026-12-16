// prog\game\gui\sub\uGUISubMenu.cpp

#include "game/gui/sub/uGUISubMenu.h"
#include "game/gui/cGUIObjMessageGame.h"

namespace game::gui
{
    void uGUISubMenu::setupItemBag() { interop::call<0x5E7240, &uGUISubMenu::setupItemBag>(this); }
    void uGUISubMenu::setupItemBagOnDivide() { interop::call<0x5E7370, &uGUISubMenu::setupItemBagOnDivide>(this); }
    void uGUISubMenu::setupPermit() { interop::call<0x5E7940, &uGUISubMenu::setupPermit>(this); }
    void uGUISubMenu::setupPlayerStatus() { interop::call<0x5E7C30, &uGUISubMenu::setupPlayerStatus>(this); }

    void uGUISubMenu::cancelDivision()
    {
        setupItemBag();
        mState = 7;
        for (auto message : mpDivisionMessages)
            if (message != nullptr)
                message->clearMessageGame();
    }
}
