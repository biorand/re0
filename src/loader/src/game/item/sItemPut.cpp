// sItemPut: the folder is a guess (see the header).

#include "game/item/sItemPut.h"

namespace game::chara
{
    uItem* sItemPut::CreateItem(int32_t* item, float* pos, float* rot) { return interop::call<0x4DE500, &sItemPut::CreateItem>(this, item, pos, rot); }

    void sItemPut::DeleteItem(uItem* item) { interop::call<0x4DE730, &sItemPut::DeleteItem>(this, item); }
}
