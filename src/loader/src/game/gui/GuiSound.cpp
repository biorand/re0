// Our name (see GuiSound.h).

#include "game/gui/GuiSound.h"
#include "interop/interop.h"

namespace game
{
    int playGuiSound(int id) { return interop::call<0x5EECC0, &playGuiSound>(id); }
}
