#pragma once

// prog\game\gui\uGameGUI.cpp

#include "mt/uGUI.h"

#include <cstdint>

namespace mt
{
    class cGUIInstAnimation;
    class cGUIObject;
}

namespace game::gui
{
    /// The game's GUI units' base (an MT Framework uGUI).
    class uGameGUI : public mt::uGUI
    {
    public:
        /// Plays menu sound id (0x800 decide, 0x801 cancel, 0x802 cursor, 0x805 refused).
        /// @address 0x5EECC0
        static int SC_FXReq(uint32_t id);

        /// The unit's GUI instance number index (in the order of the GUI file), as a cGUIInstAnimation.
        /// @address 0x5EF150
        mt::cGUIInstAnimation* getInstAnimationFromIndex(uint32_t index);

        /// The object number index of inst (children 1, 2, ...: a row's text, its mouse area), as a message object.
        /// @address 0x5EF240
        mt::cGUIObject* getObjMessageGameFromIndex(mt::cGUIInstAnimation* inst, uint32_t index);

        /// The buttons held with key repeat (pad and keyboard; directions 0x10010 up, 0x40040 down).
        /// @address 0x5EF340
        static uint32_t getPadRepeat();

        /// The buttons pressed this frame: the pad's, with Enter or F as Confirm (sPad +0xB6C), Esc as Cancel
        /// (sPad +0xB70) and the arrow keys as directions.
        /// @address 0x5EF420
        static uint32_t getPadTrigger();

        /// Whether the mouse is on area of inst (uGUIPause's rows: their touch_* objects). Our name.
        /// @address 0x5EF7B0
        bool isMouseOn(mt::cGUIInstAnimation* inst, mt::cGUIObject* area, int flag);

        /// Whether the left mouse button was clicked this frame. Our name.
        /// @address 0x5EF9F0
        static bool isMouseClick();

        /// The unit's own per-frame work (animations, input focus); the units' move overrides call it first.
        /// @address 0x5EFB50
        void move();

        /// Puts message id of group type (0 message_commonmsg, 7 message_status_msg) in a message instance (a help
        /// line).
        /// @address 0x5F0090
        void setMessage(void* instMessage, int type, uint32_t id);
    };
}
