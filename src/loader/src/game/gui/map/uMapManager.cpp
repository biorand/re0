#include "game/gui/map/uMapManager.h"

namespace game::gui
{
    void uMapManager::getRoomOffset(uint16_t stage, int floor, int room, float* x, float* y) { interop::call<0x5BB8C0, &uMapManager::getRoomOffset>(this, stage, floor, room, x, y); }
    void uMapManager::setPlayerItemHosei(int stage, int floor, int room, float* x, float* y) { interop::call<0x5BD390, &uMapManager::setPlayerItemHosei>(this, stage, floor, room, x, y); }
}
