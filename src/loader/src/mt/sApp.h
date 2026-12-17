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

        /// mRequest: a Direct3D call the main thread makes for another thread (doRequest).
        enum Request : uint32_t
        {
            kRequestNone = 0,
            kRequestCreateDevice = 3,           ///< IDirect3D9::CreateDevice: mpRequestTarget the IDirect3D9, mpCreateArgs
            kRequestReset = 4,                  ///< IDirect3DDevice9::Reset: mpRequestTarget the device, mpResetParams
            kRequestTestCooperativeLevel = 5,   ///< IDirect3DDevice9::TestCooperativeLevel
        };

        /// mpCreateArgs: IDirect3D9::CreateDevice's arguments.
        struct CreateArgs
        {
            uint32_t mAdapter;
            uint32_t mDeviceType;
            void* mhFocusWindow;
            uint32_t mBehaviorFlags;
            void* mpParams;   ///< D3DPRESENT_PARAMETERS*
            void** mppDevice; ///< IDirect3DDevice9**
        };

        uint8_t _00[0x20];
        uint8_t mRunInBackground; ///< +0x20, 0: the main loop skips frames while the window is unfocused.
        uint8_t _21[0x12C - 0x21];
        /// +0x12C, the game's window (class registered at 0x7569B0, its window procedure 0x7547D0; Unicode). The
        /// procedure sends every WM_SYSKEYDOWN, WM_SYSCHAR and WM_SYSCOMMAND to DefWindowProcW, so Alt alone (or F10)
        /// makes SC_KEYMENU, and the window enters menu mode for its system menu.
        void* mhWnd;
        uint8_t _130[0x144 - 0x130];
        Item* mpItem[256];        ///< +0x144, the settings
        uint32_t mItemNum;        ///< +0x544, how many of mpItem are used
        uint8_t _548[0x2551 - 0x548];
        uint8_t mActive;          ///< +0x2551, the window is active (WM_ACTIVATE, 0x756CC0); the keyboard isn't read while 0
        uint8_t _2552[0x2680 - 0x2552];
        /// +0x2680, Request: the requester sets the arguments and this, then sleeps until the main thread's doRequest
        /// sets it back to 0. The requester's own thread is not the main thread (the frame loop, a job thread).
        uint32_t mRequest;
        uint8_t _2684[0x268C - 0x2684];
        void* mpRequestTarget;    ///< +0x268C, the IDirect3D9 or the IDirect3DDevice9
        CreateArgs* mpCreateArgs; ///< +0x2690, kRequestCreateDevice
        void* mpResetParams;      ///< +0x2694, kRequestReset: the D3DPRESENT_PARAMETERS
        int32_t mRequestResult;   ///< +0x2698, the HRESULT

        /// Writes every item to config.ini, section by section (table 0xD1DEE8: GAME, GRAPHICS, DISPLAY, ETC, DEVELOP,
        /// SOUNDS, CPU, JOYPAD), one key at a time (MtRegistry::setString, WritePrivateProfileStringA), so keys and
        /// sections it doesn't know stay. Our name (the Switch build has loadItem only).
        /// @address 0x756A40
        void saveItem();

        /// Makes the Direct3D call mRequest asks for, if any, on the main thread, and sets mRequest to 0; then the
        /// cursor changes asked for. Called by sApp::run's message loop (0x755A59, 0x755AE0) and while WM_PAINT waits
        /// for the renderer (0x722DEF). Our name.
        /// @address 0x757420
        void doRequest();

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
    static_assert(offsetof(sApp, mhWnd) == 0x12C);
    static_assert(offsetof(sApp, mActive) == 0x2551);
    static_assert(offsetof(sApp, mRequest) == 0x2680);
    static_assert(offsetof(sApp, mpRequestTarget) == 0x268C);
    static_assert(offsetof(sApp, mpCreateArgs) == 0x2690);
    static_assert(offsetof(sApp, mpResetParams) == 0x2694);
    static_assert(offsetof(sApp, mRequestResult) == 0x2698);
    static_assert(offsetof(sApp::CreateArgs, mpParams) == 0x10);
}
