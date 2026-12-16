// MT Framework's GUI instances (see the header).

#include "mt/cGUIInstance.h"

#include "interop/interop.h"

namespace mt
{
    void cGUIInstance::setExecute(bool on) { interop::call<0x875030, &cGUIInstance::setExecute>(this, on); }
    void cGUIInstance::addChild(cGUIInstance* child) { interop::call<0x8758D0, &cGUIInstance::addChild>(this, child); }
    void cGUIInstNull::setPositionY(float y) { interop::call<0x880640, &cGUIInstNull::setPositionY>(this, y); }
    void cGUIInstance::setVisible(bool visible) { interop::call<0x880D30, &cGUIInstance::setVisible>(this, visible); }
}
