// prog\game\gui\uGameGUI.cpp

#include "game/gui/uGameGUI.h"

#include "interop/interop.h"

namespace game::gui
{
    int uGameGUI::SC_FXReq(uint32_t id) { return interop::call<0x5EECC0, &uGameGUI::SC_FXReq>(id); }
    uint32_t* uGameGUI::getColor(uint32_t* out, uint32_t rgba) { return interop::call<0x5EF0F0, &uGameGUI::getColor>(out, rgba); }
    mt::cGUIInstAnimation* uGameGUI::getInstAnimationFromIndex(uint32_t index) { return interop::call<0x5EF150, &uGameGUI::getInstAnimationFromIndex>(this, index); }
    mt::MtVector3* uGameGUI::getMousePos(mt::MtVector3* out) { return interop::call<0x5EF170, &uGameGUI::getMousePos>(out); }
    mt::cGUIObject* uGameGUI::getObjMessageGameFromIndex(mt::cGUIInstAnimation* inst, uint32_t index) { return interop::call<0x5EF240, &uGameGUI::getObjMessageGameFromIndex>(this, inst, index); }
    uint32_t uGameGUI::getPadOn() { return interop::call<0x5EF260, &uGameGUI::getPadOn>(); }
    uint32_t uGameGUI::getPadRepeat() { return interop::call<0x5EF340, &uGameGUI::getPadRepeat>(); }
    uint32_t uGameGUI::getPadTrigger() { return interop::call<0x5EF420, &uGameGUI::getPadTrigger>(); }
    uint8_t uGameGUI::isEndSequence(mt::cGUIInstAnimation* inst, uint32_t id) { return interop::call<0x5EF620, &uGameGUI::isEndSequence>(this, inst, id); }
    bool uGameGUI::isHitMouse(mt::cGUIInstAnimation* inst, mt::cGUIObject* area, const mt::MtVector3& pos, bool visible) { return interop::call<0x5EF730, &uGameGUI::isHitMouse>(this, inst, area, pos, visible); }
    bool uGameGUI::isMouseOn(mt::cGUIInstAnimation* inst, mt::cGUIObject* area, int flag) { return interop::call<0x5EF7B0, &uGameGUI::isMouseOn>(this, inst, area, flag); }
    bool uGameGUI::isMouseClick() { return interop::call<0x5EF9F0, &uGameGUI::isMouseClick>(); }
    bool uGameGUI::isMouseRepeatL() { return interop::call<0x5EFA30, &uGameGUI::isMouseRepeatL>(); }
    bool uGameGUI::isMouseWheelDown() { return interop::call<0x5EFA40, &uGameGUI::isMouseWheelDown>(); }
    bool uGameGUI::isMouseWheelUp() { return interop::call<0x5EFA60, &uGameGUI::isMouseWheelUp>(); }
    void uGameGUI::move() { interop::call<0x5EFB50, &uGameGUI::move>(this); }
    void uGameGUI::setCurrentFrameForce(mt::cGUIInstAnimation* inst, float frame) const { interop::call<0x5EFFA0, &uGameGUI::setCurrentFrameForce>(this, inst, frame); }
    void uGameGUI::setInstActiveEx(mt::cGUIInstance* inst, bool active) { interop::call<0x5F0030, &uGameGUI::setInstActiveEx>(this, inst, active); }
    void uGameGUI::setMessage(void* instMessage, int type, uint32_t id) { interop::call<0x5F0090, &uGameGUI::setMessage>(this, instMessage, type, id); }
}
