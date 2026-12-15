// sItem: the folder is a guess (see the header).

#include "game/item/sItem.h"

namespace game::chara
{
    int cBaggage::GetItem(int id, int amount) { return interop::call<0x4DB4C0, &cBaggage::GetItem>(this, id, amount); }

    uint32_t cBaggage::ReloadBullet() { return interop::call<0x4DB6B0, &cBaggage::ReloadBullet>(this); }

    int cBaggage::SubItem(int id, int amount) { return interop::call<0x4DB910, &cBaggage::SubItem>(this, id, amount); }

    uint32_t cBaggage::UseBulletNum(uCharaBase* unit, uint32_t n) { return interop::call<0x4DB9C0, &cBaggage::UseBulletNum>(this, unit, n); }

    int32_t sItem::ItemtoWeapon(int32_t charId, int32_t item) { return interop::call<0x4DD580, &sItem::ItemtoWeapon>(this, charId, item); }
}
