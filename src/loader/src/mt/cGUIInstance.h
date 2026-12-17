#pragma once

// MT Framework's GUI instances (rGUI's instance tree: a GUI unit draws its instances and their objects).

#include "interop/interop.h"
#include "mt/MtVector4.h"

#include <cstddef>
#include <cstdint>

namespace mt
{
    /// An object of an instance (a text, a texture, a mouse area).
    class cGUIObject
    {
    public:
        /// Sets the object's colour (a number object's: the bag windows' amounts, with uGameGUI::getColor's colour).
        /// Our name.
        /// @address vtable +0x58
        void setColor(const uint32_t* color) { interop::vcall<0x58, &cGUIObject::setColor>(this, color); }

        uint8_t _00[0x80];
        float mPositionX; ///< +0x80, its place in its instance (the inventory adds it to an instance's position)
        float mPositionY; ///< +0x84
    };
    static_assert(offsetof(cGUIObject, mPositionX) == 0x80);
    static_assert(offsetof(cGUIObject, mPositionY) == 0x84);

    /// A node of a GUI's instance tree.
    class cGUIInstance
    {
    public:
        /// Turns the instance's own move on or off (flag 0x8).
        /// @address 0x875030
        void setExecute(bool on);

        /// Appends child to this instance's children (it becomes the last one), as uGUIDialLock::onLoadEnd
        /// (0x5A61C1) does with its duplicated digits. Our name.
        /// @address 0x8758D0
        void addChild(cGUIInstance* child);

        /// Shows or hides the instance (flag 0x1).
        /// @address 0x880D30
        void setVisible(bool visible);

        uint8_t _00[0x54];
        uint32_t mFlags;            ///< +0x54, 0x1 visible, 0x8 executes, 0x10000 its position changed.
        uint8_t _58[0x60 - 0x58];
        cGUIInstance* mpChild;      ///< +0x60, its first child
        cGUIInstance* mpNext;       ///< +0x64, the next child of its parent
        cGUIInstance* mpParent;     ///< +0x68
    };
    static_assert(offsetof(cGUIInstance, mFlags) == 0x54);
    static_assert(offsetof(cGUIInstance, mpChild) == 0x60);
    static_assert(offsetof(cGUIInstance, mpParent) == 0x68);

    /// An instance with a place.
    class cGUIInstNull : public cGUIInstance
    {
    public:
        /// Moves it to pos (x, y; z and w as given) in the GUI's 1280x720 space (relative to its parent).
        /// @address 0x880590
        void setPosition(const MtVector4& pos);

        /// Moves it to x in the GUI's 1280x720 space (relative to its parent).
        /// @address 0x880610
        void setPositionX(float x);

        /// Moves it to y (in the GUI's 1280x720 space).
        /// @address 0x880640
        void setPositionY(float y);

        /// Scales it horizontally (its children too).
        /// @address 0x880A20
        void setScaleX(float x);

        /// Scales it vertically (its children too).
        /// @address 0x880A50
        void setScaleY(float y);

        /// Its position (mPositionX, mPositionY and the two floats after them), as setPosition takes it: what
        /// the inventory passes to put its cursor on a slot.
        const MtVector4& position() const { return *reinterpret_cast<const MtVector4*>(&mPositionX); }

        uint8_t _6C[0xA0 - 0x6C];
        float mPositionX; ///< +0xA0
        float mPositionY; ///< +0xA4
        float mPositionZ; ///< +0xA8, the third float of its position (setPosition sets it)
        float mPositionW; ///< +0xAC, the fourth float of its position (setPosition sets it)
    };
    static_assert(offsetof(cGUIInstNull, mPositionY) == 0xA4);

    /// An instance that plays an animation (a menu row, a cursor).
    class cGUIInstAnimation : public cGUIInstNull
    {
    public:
        /// Plays the sequence with this id. The inventory sets 1000000 to close its item window.
        /// @address 0x880C70
        void setSequenceId(uint32_t id);

        /// Whether its sequence has played to its end. The game's name is not known: this is ours, for the slot at
        /// vtable +0x24 of cGUIInstAnimation (0x87D870).
        /// @return not 0 (al) when it has.
        /// @address vtable +0x24
        uint8_t isEnd() { return interop::vcall<0x24, &cGUIInstAnimation::isEnd>(this); }
    };
}
