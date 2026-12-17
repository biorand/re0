// MT Framework's GUI resource (see the header).

#include "mt/rGUI.h"

namespace mt
{
    rTexture* rGUI::replaceTexture(uint32_t id, rTexture* texture) { return interop::call<0x885D40, &rGUI::replaceTexture>(this, id, texture); }
}
