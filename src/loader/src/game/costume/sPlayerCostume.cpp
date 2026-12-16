#include "game/costume/sPlayerCostume.h"

namespace game::costume
{
    const sPlayerCostume::Costume* sPlayerCostume::getCurrentCostume(uint32_t charaId) const { return interop::call<0x546B20, &sPlayerCostume::getCurrentCostume>(this, charaId); }
    bool sPlayerCostume::setCostume(uint32_t charaId, uint8_t costume) { return interop::call<0x547130, &sPlayerCostume::setCostume>(this, charaId, costume); }
}
