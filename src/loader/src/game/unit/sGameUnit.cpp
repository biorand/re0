// sGameUnit: the folder is a guess (see the header).

#include "game/unit/sGameUnit.h"

namespace game
{
    void sGameUnit::setPauseMode(int mode, int on) { interop::call<0x652CE0, &sGameUnit::setPauseMode>(this, mode, on); }
}
