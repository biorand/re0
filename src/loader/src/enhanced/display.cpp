// Full screen: borderless or exclusive, and Alt+Enter (Loader wiki page, "Full screen and Alt").
//
//  * The Enhanced setting Fullscreen (optionsmenu.cpp, [ENHANCED] Fullscreen=BORDERLESS/EXCLUSIVE, borderless by
//    default) says what the game's own FullScreen setting (config.ini [DISPLAY] FullScreen, mt::sRender::mFullScreen)
//    does. Exclusive: the game's full screen as it always was (D3D9 exclusive mode, the display mode changes).
//    Borderless: the device stays windowed (Windowed = TRUE, no refresh rate) and the window is a WS_POPUP covering
//    the monitor it is on, at the monitor's own resolution; the display mode never changes. The game still renders at
//    its Resolution (the back buffer keeps mWidth x mHeight) and Present scales the picture to the monitor with its
//    aspect kept (black bars when the aspects differ). Rendering at the monitor's resolution instead would mean
//    changing the game's Resolution (it is the size of every render target, kept in config.ini, and the Video page
//    offers only its own list), so the picture is scaled: that is what the game's windowed mode does with a resized
//    window, and Direct3D 9's windowed Present does it in the same blit.
//  * The game thinks it is full screen: mFullScreen stays as the player set it, so the Options and config.ini show
//    FullScreen=ON. Four things follow it:
//     - the present parameters: every CreateDevice and Reset is made on the main thread by sApp::doRequest (the
//       frame loop and job threads ask for it and wait); its three call sites are redirected, and when the game asks
//       for full screen in borderless mode the call gets a windowed copy of the parameters;
//     - the window: the frame loop's display change (0x723270) makes the window WS_POPUP and moves it to
//       (0, 0, SM_CXSCREEN, SM_CYSCREEN), the primary monitor; the exe's SetWindowPos import (only that function calls
//       it) is hooked, and for the game's window in borderless full screen the rect becomes the monitor the window was
//       on when the device was reset. SWP_NOACTIVATE is added to the game's calls but in exclusive mode (there Direct3D's
//       focus window must stay in front): the window is active already when the player changes the mode, and a
//       test instance must not take the focus;
//     - the picture: IDirect3DDevice9::Present (its vtable slot, set right after CreateDevice; debugdraw.cpp's hook
//       goes on top of it later) gets the picture's rect in the client area (display_logic.h FitRect);
//     - the mouse: with mFullScreen set, sMouse::move takes the client area as the back buffer (no scaling,
//       0x8088F2); the exe's ScreenToClient import (only sMouse::move calls it, 0x808953) is hooked to give the point
//       in the back buffer's pixels through the same rect.
//    A change of the setting while full screen asks the frame loop for its display change again (kChangeWindow): the
//    device is reset in the new mode and the window placed again. No exe restart.
//  * Alt+Enter: the game's window procedure (0x7547D0) is subclassed after CreateDevice. WM_SYSKEYDOWN VK_RETURN with
//    Alt asks the game thread to call sRender::setFullScreen(!mFullScreen), the FullScreen item's own setter (it must
//    not run on the main thread: it waits for it), as the Video page does; once the frame loop has applied it,
//    configsave.cpp writes config.ini, so FullScreen=ON/OFF is kept even if the game is killed. The Enter itself never
//    reaches the game: the call of sKeyboard::move in sGameKeyboard::move (0x5F5CF9) is redirected, and from a frame
//    where Enter goes down with Alt held until Enter is let go, Enter is taken out of the game's keyboard (it is
//    Confirm, and may be a key binding).
//  * Alt opens nothing: the procedure eats SC_KEYMENU (Alt alone, F10, Alt+Space: the window's menu mode and its system
//    menu). And Alt does nothing in the game: the same redirected sKeyboard::move takes VK_MENU, VK_LMENU and VK_RMENU
//    out of the game's keyboard every frame (display_logic.h FilterGameKeyboard). The game read Alt as the pause menu's
//    key and Cancel, as a movie or cutscene skip, as "any key", and in its own Alt+Enter (the frame loop, 0x755DB2);
//    each of those but the pause menu's also takes Esc, and Esc opens (in play, pausemenu.cpp) and cancels the pause
//    menu. Alt+F4 (a window message) still closes; Alt+Tab is Windows'.

#include "display_logic.h"
#include "guard.h"
#include "hook.h"
#include "loader.h"
#include "log.h"
#include "mt/sApp.h"
#include "mt/sKeyboard.h"
#include "mt/sRender.h"

#include <windows.h>
#include <d3d9.h>

#include <cstddef>
#include <cstdio>
#include <cstring>

namespace
{
    namespace dl = enhanced::display;
    using mt::sApp;
    using mt::sKeyboard;
    using mt::sRender;

    // Hook sites (Jan 28 2025 build).
    constexpr uintptr_t kDoRequestSites[] = {0x722DEF, 0x755A59, 0x755AE0}; // call sApp::doRequest
    constexpr uintptr_t kDoRequest = 0x757420;
    constexpr uintptr_t kKeyboardMoveSite = 0x5F5CF9;                       // sGameKeyboard::move: call sKeyboard::move
    constexpr uintptr_t kKeyboardMove = 0x807A40;
    constexpr int kPresentIndex = 17;                                       // IDirect3DDevice9::Present

    using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
    using SetWindowPosFn = BOOL(WINAPI*)(HWND, HWND, int, int, int, int, UINT);
    using ScreenToClientFn = BOOL(WINAPI*)(HWND, LPPOINT);

    bool s_installed;
    PresentFn s_realPresent;
    SetWindowPosFn s_realSetWindowPos;
    ScreenToClientFn s_realScreenToClient;
    WNDPROC s_gameProc;

    // Written by the main thread after each CreateDevice / Reset, read by the others.
    volatile LONG s_borderless;      // the device is windowed for a borderless full screen
    volatile LONG s_appliedMode = -1; // the device's mode: -1 windowed (FullScreen off), else dl::FullscreenMode
    volatile LONG s_bbWidth, s_bbHeight;
    RECT s_monitor;                  // the borderless window's rect (read after the reset the frame loop waited for)

    volatile LONG s_toggle;          // Alt+Enter: main thread → game thread
    volatile LONG s_toggles;         // how many were applied (the bot's report)
    bool s_configPending;            // game thread: write config.ini once the change is applied
    dl::EnterFilter s_enterFilter;   // game thread
    dl::Rect s_lastFit{};            // render thread

    HWND GameWindow()
    {
        sApp* app = sApp::mpInstance;
        return app != nullptr ? static_cast<HWND>(app->mhWnd) : nullptr;
    }

    dl::FullscreenMode Mode()
    {
        return enhanced::FullscreenExclusiveSetting() ? dl::FullscreenMode::Exclusive : dl::FullscreenMode::Borderless;
    }

    const char* ModeName(LONG mode)
    {
        return mode < 0 ? "windowed" : mode == static_cast<LONG>(dl::FullscreenMode::Exclusive) ? "exclusive" : "borderless";
    }

    // The picture's rect in the game window's client area.
    bool CurrentFit(HWND window, dl::Rect& fit)
    {
        RECT client;
        if (window == nullptr || !GetClientRect(window, &client))
            return false;
        fit = dl::FitRect(s_bbWidth, s_bbHeight, client.right, client.bottom);
        return true;
    }

    // --- The window ----------------------------------------------------------------------------------------------

    void CaptureMonitor(HWND window)
    {
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
        if (monitor != nullptr && GetMonitorInfoW(monitor, &info))
            s_monitor = info.rcMonitor;
        else
            s_monitor = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    }

    // Main thread: the window as a borderless popup over the monitor (the game's own SetWindowPos, if it follows,
    // gets the same rect).
    void PlaceBorderless(HWND window)
    {
        LONG style = GetWindowLongW(window, GWL_STYLE);
        LONG popup = WS_POPUP | (style & (WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS));
        if (style != popup)
            SetWindowLongW(window, GWL_STYLE, popup);
        s_realSetWindowPos(window, nullptr, s_monitor.left, s_monitor.top, s_monitor.right - s_monitor.left,
                           s_monitor.bottom - s_monitor.top, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }

    BOOL WINAPI Hook_SetWindowPos(HWND window, HWND after, int x, int y, int cx, int cy, UINT flags)
    {
        if (window != nullptr && window == GameWindow())
        {
            sRender* render = sRender::mpInstance;
            bool fullScreen = render != nullptr && render->mFullScreen != 0;
            // Exclusive mode as the game always did it (Direct3D's focus window must stay in front).
            if (!fullScreen || s_appliedMode != static_cast<LONG>(dl::FullscreenMode::Exclusive))
                flags |= SWP_NOACTIVATE;
            if (s_borderless != 0 && fullScreen)
            {
                x = s_monitor.left;
                y = s_monitor.top;
                cx = s_monitor.right - s_monitor.left;
                cy = s_monitor.bottom - s_monitor.top;
                flags &= ~(SWP_NOMOVE | SWP_NOSIZE);
            }
        }
        return s_realSetWindowPos(window, after, x, y, cx, cy, flags);
    }

    BOOL WINAPI Hook_ScreenToClient(HWND window, LPPOINT point)
    {
        BOOL ok = s_realScreenToClient(window, point);
        if (ok && point != nullptr && s_borderless != 0 && window == GameWindow())
        {
            dl::Rect fit;
            if (CurrentFit(window, fit))
            {
                int x = point->x, y = point->y;
                dl::ClientToBackBuffer(fit, s_bbWidth, s_bbHeight, x, y);
                point->x = x;
                point->y = y;
            }
        }
        return ok;
    }

    // --- The picture ---------------------------------------------------------------------------------------------

    HRESULT STDMETHODCALLTYPE Hook_Present(IDirect3DDevice9* device, const RECT* src, const RECT* dst, HWND window,
                                           const RGNDATA* dirty)
    {
        if (s_borderless != 0 && src == nullptr && dst == nullptr && window == nullptr)
        {
            HWND game = GameWindow();
            dl::Rect fit;
            if (CurrentFit(game, fit))
            {
                RECT client;
                GetClientRect(game, &client);
                if (!(fit == s_lastFit))
                {
                    // The bars: the class's black brush, once (a mode or size change).
                    s_lastFit = fit;
                    InvalidateRect(game, nullptr, TRUE);
                }
                if (fit.left != 0 || fit.top != 0 || fit.right != client.right || fit.bottom != client.bottom)
                {
                    RECT to{fit.left, fit.top, fit.right, fit.bottom};
                    return s_realPresent(device, nullptr, &to, nullptr, dirty);
                }
            }
        }
        return s_realPresent(device, src, dst, window, dirty);
    }

    void HookPresent(IDirect3DDevice9* device)
    {
        if (device == nullptr || s_realPresent != nullptr)
            return;
        void** vtable = *reinterpret_cast<void***>(device);
        void* hook = reinterpret_cast<void*>(&Hook_Present);
        if (vtable[kPresentIndex] == hook)
            return;
        s_realPresent = reinterpret_cast<PresentFn>(vtable[kPresentIndex]);
        bool ok = enhanced::WriteMemory(&vtable[kPresentIndex], &hook, sizeof(hook));
        if (!ok)
            s_realPresent = nullptr;
        enhanced::Log("display: hook IDirect3DDevice9::Present: %s", ok ? "ok" : "failed");
    }

    // --- The window procedure (main thread) ----------------------------------------------------------------------

    LRESULT CALLBACK DisplayWndProc(HWND window, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        switch (dl::ClassifyMessage(msg, wParam, static_cast<uintptr_t>(lParam)))
        {
        case dl::KeyAction::Toggle:
            InterlockedExchange(&s_toggle, 1);
            return 0;
        case dl::KeyAction::Eat:
            return 0;
        case dl::KeyAction::Pass:
            break;
        }
        return CallWindowProcW(s_gameProc, window, msg, wParam, lParam);
    }

    void Subclass(HWND window)
    {
        if (window == nullptr || s_gameProc != nullptr)
            return;
        s_gameProc = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&DisplayWndProc)));
        enhanced::Log("display: Alt+Enter and Alt (the window procedure): %s", s_gameProc != nullptr ? "ok" : "failed");
    }

    // --- CreateDevice and Reset (main thread) --------------------------------------------------------------------

    void DeviceRequest(sApp* app, uint32_t request)
    {
        auto pp = static_cast<D3DPRESENT_PARAMETERS*>(request == sApp::kRequestCreateDevice
                                                          ? (app->mpCreateArgs != nullptr ? app->mpCreateArgs->mpParams : nullptr)
                                                          : app->mpResetParams);
        if (pp == nullptr)
        {
            app->doRequest();
            return;
        }
        HWND window = static_cast<HWND>(app->mhWnd);
        dl::FullscreenMode mode = Mode();
        bool borderless = dl::MakeBorderless(mode, pp->Windowed != FALSE);
        D3DPRESENT_PARAMETERS copy = *pp;
        if (borderless)
        {
            CaptureMonitor(window);
            copy.Windowed = TRUE;
            copy.FullScreen_RefreshRateInHz = 0;
            if (request == sApp::kRequestCreateDevice)
                app->mpCreateArgs->mpParams = &copy;
            else
                app->mpResetParams = &copy;
        }
        app->doRequest();
        if (borderless)
        {
            // What the call wrote back, but the game's own Windowed and refresh rate.
            BOOL windowed = pp->Windowed;
            UINT refresh = pp->FullScreen_RefreshRateInHz;
            *pp = copy;
            pp->Windowed = windowed;
            pp->FullScreen_RefreshRateInHz = refresh;
            if (request == sApp::kRequestCreateDevice)
                app->mpCreateArgs->mpParams = pp;
            else
                app->mpResetParams = pp;
        }

        bool ok;
        IDirect3DDevice9* device = nullptr;
        if (request == sApp::kRequestCreateDevice)
        {
            device = app->mpCreateArgs->mppDevice != nullptr ? static_cast<IDirect3DDevice9*>(*app->mpCreateArgs->mppDevice)
                                                             : nullptr;
            ok = device != nullptr;
        }
        else
            ok = app->mRequestResult >= 0;
        if (!ok)
        {
            enhanced::Log("display: %s (%s) failed: 0x%08X", request == sApp::kRequestCreateDevice ? "CreateDevice" : "Reset",
                          borderless ? "borderless" : pp->Windowed ? "windowed" : "exclusive",
                          static_cast<unsigned>(app->mRequestResult));
            return;
        }
        InterlockedExchange(&s_bbWidth, static_cast<LONG>(pp->BackBufferWidth));
        InterlockedExchange(&s_bbHeight, static_cast<LONG>(pp->BackBufferHeight));
        InterlockedExchange(&s_borderless, borderless ? 1 : 0);
        InterlockedExchange(&s_appliedMode, pp->Windowed ? -1 : static_cast<LONG>(mode));
        if (request == sApp::kRequestCreateDevice)
        {
            HookPresent(device);
            Subclass(window);
        }
        if (borderless)
            PlaceBorderless(window);
        enhanced::Log("display: %s: %s, %ux%u", request == sApp::kRequestCreateDevice ? "CreateDevice" : "Reset",
                      ModeName(s_appliedMode), pp->BackBufferWidth, pp->BackBufferHeight);
        if (borderless)
            enhanced::Log("display: borderless window on the monitor at %ld,%ld %ldx%ld", s_monitor.left, s_monitor.top,
                          s_monitor.right - s_monitor.left, s_monitor.bottom - s_monitor.top);
    }

    void __fastcall Hook_DoRequest(sApp* app)
    {
        uint32_t request = app->mRequest;
        if (request == sApp::kRequestCreateDevice || request == sApp::kRequestReset)
        {
            bool done = enhanced::Guarded([&] { DeviceRequest(app, request); });
            // A fault before the call: make it as the game would (after it, mRequest is 0 and this does nothing but
            // the cursor's work again).
            if (!done && app->mRequest == request)
                app->doRequest();
            return;
        }
        app->doRequest();
    }

    // --- The game thread, every frame ----------------------------------------------------------------------------

    // The game's keyboard arrays (+0x120 .. +0x1E0) as display_logic.h's KeyArrays.
    dl::KeyArrays& Keys(sKeyboard* keyboard)
    {
        static_assert(offsetof(sKeyboard, mRepeat) - offsetof(sKeyboard, mOn) == offsetof(dl::KeyArrays, rep));
        return *reinterpret_cast<dl::KeyArrays*>(keyboard->mOn);
    }

    void Toggle()
    {
        sRender* render = sRender::mpInstance;
        if (render == nullptr)
            return;
        bool on = render->mFullScreen == 0;
        render->setFullScreen(on);
        bool done = (render->mFullScreen != 0) == on;
        if (done)
        {
            s_configPending = true;
            InterlockedIncrement(&s_toggles);
        }
        enhanced::Log("display: Alt+Enter: full screen %s%s", on ? "on" : "off",
                      done ? (on ? (Mode() == dl::FullscreenMode::Exclusive ? " (exclusive)" : " (borderless)") : "")
                           : ": refused by the game");
    }

    void Frame(sKeyboard* keyboard)
    {
        // Alt out of the game's keyboard, and Alt+Enter's Enter (display_logic.h).
        dl::FilterGameKeyboard(Keys(keyboard), s_enterFilter);

        if (InterlockedExchange(&s_toggle, 0) != 0)
            Toggle();
        sRender* render = sRender::mpInstance;
        if (render == nullptr)
            return;
        if (s_configPending && render->mChangeRequest == 0)
        {
            s_configPending = false;
            enhanced::RequestConfigWrite("Alt+Enter");
        }
        // The setting changed while full screen: the display change again, in the new mode.
        LONG applied = s_appliedMode;
        LONG wanted = static_cast<LONG>(Mode());
        if (render->mFullScreen != 0 && applied >= 0 && applied != wanted && render->mChangeRequest == 0)
        {
            InterlockedExchange(&s_appliedMode, wanted); // asked once; the reset sets it for real
            InterlockedOr(reinterpret_cast<volatile LONG*>(&render->mChangeRequest), sRender::kChangeWindow);
            enhanced::Log("display: Fullscreen setting %s to %s: the device again", ModeName(applied), ModeName(wanted));
        }
    }

    void __fastcall Hook_KeyboardMove(sKeyboard* keyboard)
    {
        keyboard->move();
        enhanced::Guarded([&] { Frame(keyboard); });
    }

    int GuiMenuMode(HWND window)
    {
        GUITHREADINFO info{};
        info.cbSize = sizeof(info);
        DWORD thread = window != nullptr ? GetWindowThreadProcessId(window, nullptr) : 0;
        if (thread == 0 || !GetGUIThreadInfo(thread, &info))
            return -1;
        return (info.flags & (GUI_INMENUMODE | GUI_POPUPMENUMODE | GUI_SYSTEMMENUMODE)) != 0 ? 1 : 0;
    }
}

namespace enhanced
{
    void InstallDisplay()
    {
        HMODULE exe = GetModuleHandleW(nullptr);
        for (uintptr_t site : kDoRequestSites)
            if (!BranchGoesTo(site, kCallRel32, kDoRequest))
            {
                Log("display: unexpected code at 0x%08X; borderless full screen and Alt+Enter not installed",
                    static_cast<unsigned>(site));
                return;
            }
        if (!BranchGoesTo(kKeyboardMoveSite, kCallRel32, kKeyboardMove))
        {
            Log("display: unexpected code at 0x%08X; not installed", static_cast<unsigned>(kKeyboardMoveSite));
            return;
        }
        s_realSetWindowPos = reinterpret_cast<SetWindowPosFn>(
            HookImport(exe, "user32.dll", "SetWindowPos", reinterpret_cast<void*>(&Hook_SetWindowPos)));
        s_realScreenToClient = reinterpret_cast<ScreenToClientFn>(
            HookImport(exe, "user32.dll", "ScreenToClient", reinterpret_cast<void*>(&Hook_ScreenToClient)));
        if (s_realSetWindowPos == nullptr || s_realScreenToClient == nullptr)
        {
            if (s_realSetWindowPos != nullptr)
                HookImport(exe, "user32.dll", "SetWindowPos", reinterpret_cast<void*>(s_realSetWindowPos));
            if (s_realScreenToClient != nullptr)
                HookImport(exe, "user32.dll", "ScreenToClient", reinterpret_cast<void*>(s_realScreenToClient));
            Log("display: SetWindowPos / ScreenToClient not imported; not installed");
            return;
        }
        size_t done = 0;
        for (uintptr_t site : kDoRequestSites)
        {
            if (!RedirectBranch(site, kCallRel32, kDoRequest, CodeAddress(&Hook_DoRequest)))
                break;
            done++;
        }
        bool ok = done == sizeof(kDoRequestSites) / sizeof(kDoRequestSites[0]) &&
                  RedirectBranch(kKeyboardMoveSite, kCallRel32, kKeyboardMove, CodeAddress(&Hook_KeyboardMove));
        if (!ok)
        {
            for (size_t i = 0; i < done; i++)
                RedirectBranch(kDoRequestSites[i], kCallRel32, CodeAddress(&Hook_DoRequest), kDoRequest);
            HookImport(exe, "user32.dll", "SetWindowPos", reinterpret_cast<void*>(s_realSetWindowPos));
            HookImport(exe, "user32.dll", "ScreenToClient", reinterpret_cast<void*>(s_realScreenToClient));
            Log("display: could not write the hooks; not installed");
            return;
        }
        s_installed = true;
        Log("display: borderless full screen, Alt+Enter and Alt: ok (Fullscreen=%s)",
            Mode() == dl::FullscreenMode::Exclusive ? "EXCLUSIVE" : "BORDERLESS");
    }

    bool DisplayInstalled()
    {
        return s_installed;
    }

    bool DisplayTest(int op, int arg, char* out, size_t size)
    {
        HWND window = GameWindow();
        sRender* render = sRender::mpInstance;
        if (out == nullptr || size == 0)
            return false;
        out[0] = '\0';
        if (!s_installed || window == nullptr)
        {
            std::snprintf(out, size, "%s", !s_installed ? "not installed" : "no window");
            return false;
        }
        switch (op)
        {
        case 0:
        {
            RECT r{}, c{};
            GetWindowRect(window, &r);
            GetClientRect(window, &c);
            std::snprintf(out, size, "fs%d %s st%08lX %ld,%ld %ldx%ld cl%ldx%ld t%ld",
                          render != nullptr ? render->mFullScreen : -1, ModeName(s_appliedMode),
                          static_cast<unsigned long>(GetWindowLongW(window, GWL_STYLE)), r.left, r.top, r.right - r.left,
                          r.bottom - r.top, c.right, c.bottom, s_toggles);
            break;
        }
        case 1: // Alt+Enter, as the window gets it
            PostMessageW(window, WM_SYSKEYDOWN, VK_RETURN, 0x201C0001);
            PostMessageW(window, WM_SYSCHAR, '\r', 0x201C0001);
            PostMessageW(window, WM_SYSKEYUP, VK_RETURN, 0xE01C0001);
            std::snprintf(out, size, "posted Alt+Enter");
            break;
        case 2: // Alt alone: DefWindowProc would make SC_KEYMENU of its key up
            PostMessageW(window, WM_SYSKEYDOWN, VK_MENU, 0x20380001);
            PostMessageW(window, WM_SYSKEYUP, VK_MENU, 0xC0380001);
            std::snprintf(out, size, "posted Alt");
            break;
        case 3: // SC_KEYMENU itself (arg: its key, 0 for Alt alone, ' ' for Alt+Space)
            PostMessageW(window, WM_SYSCOMMAND, SC_KEYMENU, arg);
            std::snprintf(out, size, "posted SC_KEYMENU %d", arg);
            break;
        case 4: // the Fullscreen setting: arg 0 borderless, 1 exclusive (saved, as the Options do)
            SetFullscreenExclusiveSetting(arg != 0);
            std::snprintf(out, size, "Fullscreen=%s", arg != 0 ? "EXCLUSIVE" : "BORDERLESS");
            break;
        case 5:
        {
            dl::Rect fit{};
            CurrentFit(window, fit);
            std::snprintf(out, size, "mon %ld,%ld %ldx%ld bb %ldx%ld fit %d,%d %dx%d menu%d", s_monitor.left,
                          s_monitor.top, s_monitor.right - s_monitor.left, s_monitor.bottom - s_monitor.top, s_bbWidth,
                          s_bbHeight, fit.left, fit.top, fit.width(), fit.height(), GuiMenuMode(window));
            break;
        }
        case 6: // the game's ScreenToClient (hooked) on the screen point arg = x | y << 16: the mouse as the game reads it
        {
            POINT p{arg & 0xFFFF, (arg >> 16) & 0xFFFF};
            POINT in = p;
            BOOL ok = Hook_ScreenToClient(window, &p);
            std::snprintf(out, size, "stc %ld,%ld -> %ld,%ld%s", in.x, in.y, p.x, p.y, ok ? "" : " failed");
            break;
        }
        default:
            return false;
        }
        return true;
    }
}
