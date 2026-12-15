// prog\game\unit\uGameModel.cpp

#include "game/unit/uGameModel.h"

namespace game::unit
{
    void uGameModel::setModelVisible(uint32_t bit, bool visible) { interop::call<0x6534F0, &uGameModel::setModelVisible>(this, bit, visible); }
}
