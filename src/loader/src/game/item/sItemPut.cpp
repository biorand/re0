// sItemPut: the folder is a guess (see the header).

#include "game/item/sItemPut.h"

namespace game
{
    uItem* sItemPut::put(int32_t* item, float* pos, float* rot) { return interop::call<0x4DE500, &sItemPut::put>(this, item, pos, rot); }

    void sItemPut::pickup(uItem* item) { interop::call<0x4DE730, &sItemPut::pickup>(this, item); }
}
