// sGameUnit: the folder is a guess (see the header).

#include "game/unit/sGameUnit.h"

namespace game::unit
{
    void sGameUnit::setPauseType(int mode, int on) { interop::call<0x652CE0, &sGameUnit::setPauseType>(this, mode, on); }
}
