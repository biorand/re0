// prog\game\unit\uGameModel.cpp

#include "game/unit/uGameModel.h"

namespace game
{
    void uGameModel::setHideReason(uint32_t bit, bool visible) { interop::call<0x6534F0, &uGameModel::setHideReason>(this, bit, visible); }
}
