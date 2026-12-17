// MT Framework's GUI instances (see the header).

#include "mt/cGUIInstance.h"

#include "interop/interop.h"

namespace mt
{
    void cGUIInstance::setExecute(bool on) { interop::call<0x875030, &cGUIInstance::setExecute>(this, on); }
    void cGUIInstance::addChild(cGUIInstance* child) { interop::call<0x8758D0, &cGUIInstance::addChild>(this, child); }
    void cGUIInstNull::setPosition(const MtVector4& pos) { interop::call<0x880590, &cGUIInstNull::setPosition>(this, pos); }
    void cGUIInstNull::setPositionX(float x) { interop::call<0x880610, &cGUIInstNull::setPositionX>(this, x); }
    void cGUIInstNull::setPositionY(float y) { interop::call<0x880640, &cGUIInstNull::setPositionY>(this, y); }
    void cGUIInstNull::setScaleX(float x) { interop::call<0x880A20, &cGUIInstNull::setScaleX>(this, x); }
    void cGUIInstNull::setScaleY(float y) { interop::call<0x880A50, &cGUIInstNull::setScaleY>(this, y); }
    void cGUIInstAnimation::setSequenceId(uint32_t id) { interop::call<0x880C70, &cGUIInstAnimation::setSequenceId>(this, id); }
    void cGUIInstance::setVisible(bool visible) { interop::call<0x880D30, &cGUIInstance::setVisible>(this, visible); }
}
