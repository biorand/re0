#pragma once

// mt\system\sApp.cpp

#include "interop/interop.h"
#include "mt/MtProperty.h"

#include <cstddef>
#include <cstdint>

namespace mt
{
    /// The application. Its items are the settings kept in config.ini (%LOCALAPPDATA%\CAPCOM\RESIDENT EVIL 0 HD
    /// REMASTER\config.ini, through the MtRegistry at 0xDC1FA0): the game thread reads them (loadItem) and writes them
    /// all once when it starts (0x755D76); sApp::run writes them again after its message loop sees WM_QUIT (0x755A6C),
    /// on the main thread, and then deletes the items. Nothing else writes them.
    class sApp
    {
    public:
        /// A setting: one key of config.ini.
        /// @address vtable 0xD1E198
        class Item
        {
        public:
            /// mType: how saveItem writes the value.
            enum Type : uint8_t
            {
                kEnum = 1,  ///< a name from mpNames, by getS32
                kFlags = 2, ///< the names of the bits set, by getS32, joined with " | "
                kReal = 3,  ///< getF64 with "%f"
                kInt = 4,   ///< getS32 with "%d"
                kBool = 5,  ///< getBool: ON or OFF
            };

            uint8_t _00[0x04];
            uint16_t mSection;     ///< +0x04, the sections it is written in (bits: GAME 0x1 ... JOYPAD 0x80)
            uint8_t mType;         ///< +0x06, Type
            uint8_t _07;
            MtProperty mProperty;  ///< +0x08, the value
            const void* mpNames;   ///< +0x40, kEnum and kFlags: {const char* name, u32 value} pairs, up to a null name
        };

        uint8_t _00[0x20];
        uint8_t mRunInBackground; ///< +0x20, 0: the main loop skips frames while the window is unfocused.
        uint8_t _21[0x144 - 0x21];
        Item* mpItem[256];        ///< +0x144, the settings
        uint32_t mItemNum;        ///< +0x544, how many of mpItem are used

        /// Writes every item to config.ini, section by section (table 0xD1DEE8: GAME, GRAPHICS, DISPLAY, ETC, DEVELOP,
        /// SOUNDS, CPU, JOYPAD), one key at a time (MtRegistry::setString, WritePrivateProfileStringA), so keys and
        /// sections it doesn't know stay. Our name (the Switch build has loadItem only).
        /// @address 0x756A40
        void saveItem();

        /// The application.
        /// @address 0xE2D82C
        static inline sApp*& mpInstance = interop::ref<sApp*>(0xE2D82C);
    };
    static_assert(offsetof(sApp::Item, mSection) == 0x04);
    static_assert(offsetof(sApp::Item, mType) == 0x06);
    static_assert(offsetof(sApp::Item, mProperty) == 0x08);
    static_assert(offsetof(sApp::Item, mpNames) == 0x40);
    static_assert(offsetof(sApp, mRunInBackground) == 0x20);
    static_assert(offsetof(sApp, mpItem) == 0x144);
    static_assert(offsetof(sApp, mItemNum) == 0x544);
}
