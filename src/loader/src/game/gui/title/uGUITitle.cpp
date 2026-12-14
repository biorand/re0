// prog\game\gui\title\uGUITitle.cpp: the path is a guess, after gui\save\uGUISave and gui\file\uGUIFile.

#include "game/gui/title/uGUITitle.h"

#include "interop/interop.h"

namespace game
{
    void uGUITitle::intro() { interop::call<0x5EB280, &uGUITitle::intro>(this); }

    void uGUITitle::toTitle() { interop::call<0x5EDA00, &uGUITitle::toTitle>(this); }
}
