#pragma once

// mt\graphics\sRender.cpp (the folder is ours: the exe has no path for MT Framework's files)

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace mt
{
    /// The renderer: the Direct3D 9 device and the screen's size and mode. A display change (the Options' Video page,
    /// the loader's Alt+Enter) is a request in mChangeRequest; the game thread's frame loop applies it (0x723270, called
    /// at 0x755DFE): the present parameters (D3DFMT_A8R8G8B8, one back buffer of mWidth x mHeight, Windowed = !mFullScreen,
    /// the display mode's refresh rate when full screen), IDirect3DDevice9::Reset, which sApp runs on the main thread
    /// (sApp::doRequest), then the window: WS_POPUP at (0, 0, SM_CXSCREEN, SM_CYSCREEN) when full screen, else the style
    /// sApp +0x140 at the rect kept from before (SetWindowLongA, SetWindowPos with HWND_NOTOPMOST and
    /// SWP_FRAMECHANGED | SWP_SHOWWINDOW). A resolution the adapter has no display mode for turns full screen off
    /// (0x723333).
    /// @address vtable 0xD1B278
    class sRender
    {
    public:
        /// mChangeRequest's bits.
        enum : uint32_t
        {
            kChangeFullScreen = 0x1, ///< mFullScreen changed: the windowed rect is kept (going full screen) or used again
            kChangeWindow = 0x4,     ///< the present parameters and the window again (setFullScreen sets it with every change)
        };

        uint8_t _00[0x22];
        /// +0x22, full screen: config.ini [DISPLAY] FullScreen=ON/OFF (the sApp item's getter, 0x602C50, reads it, and
        /// its setter is setFullScreen). The mouse (sMouse::move, 0x8088F2) takes the client area as mWidth x mHeight
        /// while it is set, and scales from GetClientRect otherwise.
        uint8_t mFullScreen;
        uint8_t _23[0x98 - 0x23];
        void* mpDevice; ///< +0x98, the IDirect3DDevice9.
        uint8_t _9C[0x433E50 - 0x9C];
        int32_t mWidth;  ///< +0x433E50, the resolution (config.ini Resolution): the back buffer's width.
        int32_t mHeight; ///< +0x433E54, its height.
        uint8_t _433E58[0x433E94 - 0x433E58];
        /// +0x433E94, the display change to apply (kChange*); the frame loop applies it and sets it to 0 (0x7236E4).
        /// setFullScreen sets it from a job thread (the Video page runs on move line 22).
        uint32_t mChangeRequest;
        uint8_t _433E98[0x447DE8 - 0x433E98];
        uint8_t mFullScreenEnable; ///< +0x447DE8, 1 from the start (0x7219A8): setFullScreen(true) does nothing while 0.

        /// Turns full screen on or off: when on differs from mFullScreen, asks the device's state on the main thread
        /// (sApp::doRequest, request 5: TestCooperativeLevel, waited for), sets mFullScreen and mChangeRequest
        /// (kChangeWindow, and kChangeFullScreen). The FullScreen item's setter. Our name. Never call it on the main
        /// thread: it waits for the main thread.
        /// @address 0x724560
        void setFullScreen(bool on);

        /// The renderer.
        /// @address 0xE2D40C
        static inline sRender*& mpInstance = interop::ref<sRender*>(0xE2D40C);
    };
    static_assert(offsetof(sRender, mFullScreen) == 0x22);
    static_assert(offsetof(sRender, mpDevice) == 0x98);
    static_assert(offsetof(sRender, mWidth) == 0x433E50);
    static_assert(offsetof(sRender, mHeight) == 0x433E54);
    static_assert(offsetof(sRender, mChangeRequest) == 0x433E94);
    static_assert(offsetof(sRender, mFullScreenEnable) == 0x447DE8);
}
