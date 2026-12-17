// sItemPut: the folder is a guess (see the header).

#include "game/item/sItemPut.h"

namespace game::chara
{
    int sItemPut::CheckNumLimit(scene::SceneInfo* sceneInfo) { return interop::call<0x4DE4A0, &sItemPut::CheckNumLimit>(this, sceneInfo); }
    uItem* sItemPut::CreateItem(ItemData* item, const mt::MtVector3* pos, const mt::MtVector3* rot) { return interop::call<0x4DE500, &sItemPut::CreateItem>(this, item, pos, rot); }
    void sItemPut::GetAreaMatrix(mt::MtMatrix* out, const mt::MtMatrix* in, int area) { interop::call<0x4DE860, &sItemPut::GetAreaMatrix>(this, out, in, area); }
    int sItemPut::GetFreeArea(int id) { return interop::call<0x4DEC90, &sItemPut::GetFreeArea>(this, id); }
}
