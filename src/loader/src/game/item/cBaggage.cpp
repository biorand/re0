// cBaggage: the folder is a guess (see the header).

#include "game/item/cBaggage.h"

namespace game::chara
{
    void cBaggage::ChangeItem(int slot, int id, uint32_t amount) { interop::call<0x4DAF30, &cBaggage::ChangeItem>(this, slot, id, amount); }
    void cBaggage::DelItem(int slot) { interop::call<0x4DB270, &cBaggage::DelItem>(this, slot); }
    int32_t cBaggage::EquipWeapon(int32_t slot) { return interop::call<0x4DB2F0, &cBaggage::EquipWeapon>(this, slot); }
    int cBaggage::GetFreeNum() { return interop::call<0x4DB480, &cBaggage::GetFreeNum>(this); }
    int cBaggage::GetItem(int id, uint32_t amount) { return interop::call<0x4DB4C0, &cBaggage::GetItem>(this, id, amount); }
    uint8_t cBaggage::UseRecoveryItem(uPlayerBase* player, int32_t id) { return interop::call<0x4DBBE0, &cBaggage::UseRecoveryItem>(this, player, id); }
    uint32_t cBaggage::getItemNumForUI(uint32_t slot) { return interop::call<0x4DC290, &cBaggage::getItemNumForUI>(this, slot); }
}
