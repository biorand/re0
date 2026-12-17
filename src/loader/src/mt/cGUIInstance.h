#pragma once

// MT Framework's GUI instances (rGUI's instance tree: a GUI unit draws its instances and their objects).

#include <cstddef>
#include <cstdint>

namespace mt
{
    /// An object of an instance (a text, a texture, a mouse area). Opaque here.
    class cGUIObject
    {
    };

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

        uint8_t _6C[0xA0 - 0x6C];
        float mPositionX; ///< +0xA0
        float mPositionY; ///< +0xA4
    };
    static_assert(offsetof(cGUIInstNull, mPositionY) == 0xA4);

    /// An instance that plays an animation (a menu row, a cursor).
    class cGUIInstAnimation : public cGUIInstNull
    {
    };
}
