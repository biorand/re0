// prog\game\gui\title\uGUITitle.cpp: the path is a guess, after gui\save\uGUISave and gui\file\uGUIFile.

#include "game/gui/title/uGUITitle.h"

#include "interop/interop.h"

namespace game::gui
{
    void uGUITitle::createPrompt() { interop::call<0x5EAB80, &uGUITitle::createPrompt>(this); }

    void uGUITitle::initMovie() { interop::call<0x5EB280, &uGUITitle::initMovie>(this); }

    void uGUITitle::move() { interop::call<0x5EBAD0, &uGUITitle::move>(this); }

    void uGUITitle::movieToPressStart() { interop::call<0x5EDA00, &uGUITitle::movieToPressStart>(this); }
}
