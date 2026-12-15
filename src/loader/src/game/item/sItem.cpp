// sItem: the folder is a guess (see the header).

#include "game/item/sItem.h"

namespace game
{
    int sItem::Bag::addItem(int id, int amount) { return interop::call<0x4DB4C0, &sItem::Bag::addItem>(this, id, amount); }

    uint32_t sItem::Bag::reload() { return interop::call<0x4DB6B0, &sItem::Bag::reload>(this); }

    int sItem::Bag::removeItem(int id, int amount) { return interop::call<0x4DB910, &sItem::Bag::removeItem>(this, id, amount); }

    uint32_t sItem::Bag::useAmmo(uCharaBase* unit, uint32_t n) { return interop::call<0x4DB9C0, &sItem::Bag::useAmmo>(this, unit, n); }

    int32_t sItem::weaponOf(int32_t charId, int32_t item) { return interop::call<0x4DD580, &sItem::weaponOf>(this, charId, item); }
}
