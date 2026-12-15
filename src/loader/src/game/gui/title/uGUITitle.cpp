// prog\game\gui\title\uGUITitle.cpp: the path is a guess, after gui\save\uGUISave and gui\file\uGUIFile.

#include "game/gui/title/uGUITitle.h"

#include "interop/interop.h"

namespace game::gui
{
    void uGUITitle::createPrompt() { interop::call<0x5EAB80, &uGUITitle::createPrompt>(this); }

    void uGUITitle::initMovie() { interop::call<0x5EB280, &uGUITitle::initMovie>(this); }

    void uGUITitle::update() { interop::call<0x5EBAD0, &uGUITitle::update>(this); }

    void uGUITitle::movieToPressStart() { interop::call<0x5EDA00, &uGUITitle::movieToPressStart>(this); }

    void uGUITitle::Menu::playSequence(uint32_t seq, uint32_t restart) { interop::call<0x881860, &uGUITitle::Menu::playSequence>(this, seq, restart); }
}
