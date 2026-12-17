// prog\game\gui\costume\uGUICostume.cpp: the path is a guess (see the header).

#include "game/gui/costume/uGUICostume.h"

namespace game::gui
{
    uGUICostume* uGUICostume::construct() { return interop::call<0x5A0F10, &uGUICostume::construct>(this); }
    void* uGUICostume::operatorNew(uint32_t size, uint32_t align) { return interop::call<0x5A15E0, &uGUICostume::operatorNew>(size, align); }
}
