#pragma once

// MT Framework's GUI unit (the game's are game::gui::uGameGUI).

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace mt
{
    class cGUIInstance;

    /// A GUI unit: an rGUI's instances and objects, drawn and animated.
    class uGUI
    {
    public:
        /// A flow of the GUI (nGUI::FLOW): what getPlayingFlow returns. Only its kind is laid out.
        struct Flow
        {
            uint8_t _00[0x04];
            int32_t mType; ///< +0x04, 2 while an animation flow plays (isEndFlowAnimation asks for 2)
        };

        /// A copy of inst and its children (properties, objects), not attached to the tree: the caller adds it
        /// (cGUIInstance::addChild) and turns it on (setExecute), as uGUIDialLock::onLoadEnd (0x5A61B4) and
        /// uGUIMapCommon::onLoadEnd do. nullptr when it could not make one.
        /// @address 0x8836C0
        cGUIInstance* duplicateInstance(cGUIInstance* inst);

        /// Whether the flow that plays has reached its end (always true when no animation flow plays). flag is the
        /// original's argument; the inventory's state machine passes false.
        /// @return not 0 (al) when it has.
        /// @address 0x883BC0
        uint8_t isEndFlowAnimation(bool flag);

        /// The flow that plays (the GUI's field at +0x120), or null.
        /// @address vtable +0xA8
        Flow* getPlayingFlow() { return interop::vcall<0xA8, &uGUI::getPlayingFlow>(this); }
    };
    static_assert(offsetof(uGUI::Flow, mType) == 0x04);
}
