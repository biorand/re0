// prog\game\gui\uGameGUI.cpp

#include "game/gui/uGameGUI.h"

#include "interop/interop.h"

namespace game::gui
{
    int uGameGUI::SC_FXReq(uint32_t id) { return interop::call<0x5EECC0, &uGameGUI::SC_FXReq>(id); }
}
