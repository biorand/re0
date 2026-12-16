#pragma once

// MT Framework's GUI unit (the game's are game::gui::uGameGUI).

#include <cstdint>

namespace mt
{
    class cGUIInstance;

    /// A GUI unit: an rGUI's instances and objects, drawn and animated.
    class uGUI
    {
    public:
        /// A copy of inst and its children (properties, objects), not attached to the tree: the caller adds it
        /// (cGUIInstance::addChild) and turns it on (setExecute), as uGUIDialLock::onLoadEnd (0x5A61B4) and
        /// uGUIMapCommon::onLoadEnd do. nullptr when it could not make one.
        /// @address 0x8836C0
        cGUIInstance* duplicateInstance(cGUIInstance* inst);
    };
}
