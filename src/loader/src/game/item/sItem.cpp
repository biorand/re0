// sItem: the folder is a guess (see the header).

#include "game/item/sItem.h"

namespace game::chara
{
    int32_t cBaggage::EquipWeapon(int32_t slot) { return interop::call<0x4DB2F0, &cBaggage::EquipWeapon>(this, slot); }

    int cBaggage::GetItem(int id, int amount) { return interop::call<0x4DB4C0, &cBaggage::GetItem>(this, id, amount); }

    uint32_t cBaggage::ReloadBullet() { return interop::call<0x4DB6B0, &cBaggage::ReloadBullet>(this); }

    int cBaggage::SubItem(int id, int amount) { return interop::call<0x4DB910, &cBaggage::SubItem>(this, id, amount); }

    uint32_t cBaggage::UseBulletNum(uCharaBase* unit, uint32_t n) { return interop::call<0x4DB9C0, &cBaggage::UseBulletNum>(this, unit, n); }

    uint8_t cBaggage::UseRecoveryItem(uPlayerBase* player, int32_t id) { return interop::call<0x4DBBE0, &cBaggage::UseRecoveryItem>(this, player, id); }

    cBaggage* sItem::GetCharBag(int32_t charaId) { return interop::call<0x4DC8B0, &sItem::GetCharBag>(this, charaId); }

    int32_t sItem::ItemtoWeapon(int32_t charId, int32_t item) { return interop::call<0x4DD580, &sItem::ItemtoWeapon>(this, charId, item); }

    void sItem::trade(int mainSlot, int partnerSlot) { interop::call<0x4DDFC0, &sItem::trade>(this, mainSlot, partnerSlot); }
}
