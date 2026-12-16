// prog\game\gui\sGameGUI.cpp

#include "game/gui/sGameGUI.h"

namespace game::gui
{
    const char* sGameGUI::getLanguageShortName() { return interop::call<0x5D6400, &sGameGUI::getLanguageShortName>(this); }
}
