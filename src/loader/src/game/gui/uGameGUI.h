#pragma once

// prog\game\gui\uGameGUI.cpp

#include "mt/MtVector3.h"
#include "mt/uGUI.h"

#include <cstdint>

namespace mt
{
    class cGUIInstance;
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

        /// An amount's colour for the bag windows' number objects, from sItem::GetPrintColor's 0xRRGGBBAA. The original
        /// returns an MtColor through a hidden pointer: here it is out, which it returns.
        /// @address 0x5EF0F0
        static uint32_t* getColor(uint32_t* out, uint32_t rgba);

        /// The mouse's position (sMouse +0x20, +0x24) as floats, z and w 0. The original returns the MtVector3 by
        /// value: out is its hidden return pointer (__cdecl), and the function returns it.
        /// @address 0x5EF170
        static mt::MtVector3* getMousePos(mt::MtVector3* out);

        /// The object number index of inst (children 1, 2, ...: a row's text, its mouse area), as a message object.
        /// @address 0x5EF240
        mt::cGUIObject* getObjMessageGameFromIndex(mt::cGUIInstAnimation* inst, uint32_t index);

        /// The buttons held (pad and keyboard).
        /// @address 0x5EF260
        static uint32_t getPadOn();

        /// The buttons held with key repeat (pad and keyboard; directions 0x10010 up, 0x40040 down).
        /// @address 0x5EF340
        static uint32_t getPadRepeat();

        /// The buttons pressed this frame: the pad's, with Enter or F as Confirm (sPad +0xB6C), Esc as Cancel
        /// (sPad +0xB70) and the arrow keys as directions.
        /// @address 0x5EF420
        static uint32_t getPadTrigger();

        /// Whether inst has finished sequence id (or plays another one).
        /// @return not 0 (al) when it has.
        /// @address 0x5EF620
        uint8_t isEndSequence(mt::cGUIInstAnimation* inst, uint32_t id);

        /// Whether pos (a mouse position, getMousePos) is on area of inst. With visible, only when inst is shown and
        /// executes and area is shown. isMouseOn passes the mouse's position.
        /// @address 0x5EF730
        bool isHitMouse(mt::cGUIInstAnimation* inst, mt::cGUIObject* area, const mt::MtVector3& pos, bool visible);

        /// Whether the mouse is on area of inst (uGUIPause's rows: their touch_* objects). Our name.
        /// @address 0x5EF7B0
        bool isMouseOn(mt::cGUIInstAnimation* inst, mt::cGUIObject* area, int flag);

        /// Whether the left mouse button was clicked this frame. Our name.
        /// @address 0x5EF9F0
        static bool isMouseClick();

        /// Whether the left mouse button repeats this frame (sMouse +0x4C bit 0): held, with key repeat.
        /// @address 0x5EFA30
        static bool isMouseRepeatL();

        /// Whether the mouse wheel turned down this frame (sMouse +0xB8 bit 5).
        /// @address 0x5EFA40
        static bool isMouseWheelDown();

        /// Whether the mouse wheel turned up this frame (sMouse +0xB8 bit 4).
        /// @address 0x5EFA60
        static bool isMouseWheelUp();

        /// The unit's own per-frame work (animations, input focus); the units' move overrides call it first.
        /// @address 0x5EFB50
        void move();

        /// Sets inst's animation to frame now, even when it is already there.
        /// @address 0x5EFFA0
        void setCurrentFrameForce(mt::cGUIInstAnimation* inst, float frame) const;

        /// Turns inst on or off: shown and executing.
        /// @address 0x5F0030
        void setInstActiveEx(mt::cGUIInstance* inst, bool active);

        /// Puts message id of group type (0 message_commonmsg, 7 message_status_msg) in a message instance (a help
        /// line).
        /// @address 0x5F0090
        void setMessage(void* instMessage, int type, uint32_t id);
    };
}
