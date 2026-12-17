// sGameUnit: the folder is a guess (see the header).

#include "game/unit/sGameUnit.h"

namespace game::unit
{
    bool sGameUnit::isPauseType(int mode) { return interop::call<0x652BC0, &sGameUnit::isPauseType>(this, mode); }
    void sGameUnit::setPauseType(int mode, int on) { interop::call<0x652CE0, &sGameUnit::setPauseType>(this, mode, on); }
    uint8_t sGameUnit::addBottom(int line, void* unit, uint32_t arg3, uint32_t arg4) { return interop::call<0x726EC0, &sGameUnit::addBottom>(this, line, unit, arg3, arg4); }
}
