// sItem: the folder is a guess (see the header).

#include "game/item/sItem.h"

namespace game::chara
{
    void sItem::BagFill() { interop::call<0x4DC710, &sItem::BagFill>(this); }
    int sItem::GetBlock(int id) { return interop::call<0x4DC820, &sItem::GetBlock>(this, id); }
    cBaggage* sItem::GetMainBag() { return interop::call<0x4DC8E0, &sItem::GetMainBag>(this); }
    uint32_t sItem::GetPrintColor(int id) { return interop::call<0x4DC9C0, &sItem::GetPrintColor>(this, id); }
    cBaggage* sItem::GetSubBag() { return interop::call<0x4DCA00, &sItem::GetSubBag>(this); }
    bool sItem::IsLayDown(int id) { return interop::call<0x4DCA70, &sItem::IsLayDown>(this, id); }
    bool sItem::IsLayDownEvent(uint32_t area, int id) { return interop::call<0x4DCAC0, &sItem::IsLayDownEvent>(this, area, id); }
    float sItem::Item2LeaveHeight(int id) { return interop::call<0x4DCB20, &sItem::Item2LeaveHeight>(this, id); }
    int sItem::ItemtoDivSrc(int id) { return interop::call<0x4DD470, &sItem::ItemtoDivSrc>(this, id); }
    uint8_t sItem::isSuitCase(bool isMain) { return interop::call<0x4DDD20, &sItem::isSuitCase>(this, isMain); }
    void sItem::trade(int mainSlot, int subSlot) { interop::call<0x4DDFC0, &sItem::trade>(this, mainSlot, subSlot); }
}
