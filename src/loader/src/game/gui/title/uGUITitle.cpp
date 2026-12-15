// prog\game\gui\title\uGUITitle.cpp: the path is a guess, after gui\save\uGUISave and gui\file\uGUIFile.

#include "game/gui/title/uGUITitle.h"

#include "interop/interop.h"

namespace game
{
    void uGUITitle::createPrompt() { interop::call<0x5EAB80, &uGUITitle::createPrompt>(this); }

    void uGUITitle::intro() { interop::call<0x5EB280, &uGUITitle::intro>(this); }

    void uGUITitle::update() { interop::call<0x5EBAD0, &uGUITitle::update>(this); }

    void uGUITitle::toTitle() { interop::call<0x5EDA00, &uGUITitle::toTitle>(this); }

    void uGUITitle::Menu::playSequence(uint32_t seq, uint32_t restart) { interop::call<0x881860, &uGUITitle::Menu::playSequence>(this, seq, restart); }
}
