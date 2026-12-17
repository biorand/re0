#pragma once

// The rules of display.cpp that need no game: where the picture goes in a borderless full screen window, where the
// mouse is in the picture, which window messages Alt makes the loader eat, and the game's keyboard without Alt (and
// without Alt+Enter's Enter).
// No Windows headers: tested natively (test/display_logic_test.cpp).

#include <cstddef>
#include <cstdint>

namespace enhanced::display
{
    struct Rect
    {
        int left, top, right, bottom;

        int width() const { return right - left; }
        int height() const { return bottom - top; }
        bool operator==(const Rect& o) const
        {
            return left == o.left && top == o.top && right == o.right && bottom == o.bottom;
        }
    };

    // The picture (a back buffer of bbW x bbH) in a client area of clientW x clientH: as large as fits with its
    // aspect kept, centred; the rest is black bars. The whole client area when the aspects match (within a pixel) or a
    // size is 0.
    inline Rect FitRect(int bbW, int bbH, int clientW, int clientH)
    {
        Rect whole{0, 0, clientW, clientH};
        if (bbW <= 0 || bbH <= 0 || clientW <= 0 || clientH <= 0)
            return whole;
        // Compare clientW / clientH with bbW / bbH without division.
        int64_t a = static_cast<int64_t>(clientW) * bbH, b = static_cast<int64_t>(clientH) * bbW;
        if (a == b)
            return whole;
        if (a > b)
        {
            // Wider than the picture: bars left and right.
            int w = static_cast<int>((static_cast<int64_t>(clientH) * bbW + bbH / 2) / bbH);
            if (w >= clientW - 1) // a bar of one pixel isn't worth it
                return whole;
            int left = (clientW - w) / 2;
            return {left, 0, left + w, clientH};
        }
        int h = static_cast<int>((static_cast<int64_t>(clientW) * bbH + bbW / 2) / bbW);
        if (h >= clientH - 1)
            return whole;
        int top = (clientH - h) / 2;
        return {0, top, clientW, top + h};
    }

    // A point of the client area (x, y) to the back buffer's pixels, through the picture's rect: the mouse as the game
    // reads it while it thinks the client area is the back buffer (full screen). Outside the picture the point goes
    // outside the back buffer too (the game drops clicks there).
    inline void ClientToBackBuffer(const Rect& fit, int bbW, int bbH, int& x, int& y)
    {
        if (fit.width() <= 0 || fit.height() <= 0 || bbW <= 0 || bbH <= 0)
            return;
        int64_t dx = static_cast<int64_t>(x - fit.left) * bbW, dy = static_cast<int64_t>(y - fit.top) * bbH;
        // Rounded down, also below 0.
        auto floorDiv = [](int64_t n, int64_t d) { return static_cast<int>(n >= 0 ? n / d : -((-n + d - 1) / d)); };
        x = floorDiv(dx, fit.width());
        y = floorDiv(dy, fit.height());
    }

    // Window messages (the values of winuser.h).
    constexpr uint32_t kWmSysKeyDown = 0x0104, kWmSysChar = 0x0106, kWmSysCommand = 0x0112;
    constexpr uint32_t kScKeyMenu = 0xF100;
    constexpr uint32_t kVkReturn = 0x0D, kVkMenu = 0x12;
    constexpr uint32_t kAltDown = 1u << 29;   // lParam: the context code (Alt held)
    constexpr uint32_t kWasDown = 1u << 30;   // lParam: the key was down before (auto repeat)

    enum class KeyAction
    {
        Pass,   // to the game's window procedure
        Eat,    // nothing happens (return 0)
        Toggle, // eaten, and full screen goes on or off
    };

    // What the loader does with a window message before the game's procedure sees it:
    //  * Alt+Enter (WM_SYSKEYDOWN VK_RETURN with Alt held) toggles full screen, once per press (not its repeats); its
    //    WM_SYSCHAR is eaten too, or DefWindowProc would beep for a menu key it doesn't know;
    //  * SC_KEYMENU, which DefWindowProc sends for Alt alone, F10, Alt+Space or Alt+<letter>, is eaten: the window
    //    doesn't enter menu mode, so no system menu opens and the next key goes to the game;
    //  * everything else (Alt+F4's WM_SYSKEYDOWN VK_F4 → SC_CLOSE among them) goes on as before.
    inline KeyAction ClassifyMessage(uint32_t msg, uintptr_t wParam, uintptr_t lParam)
    {
        switch (msg)
        {
        case kWmSysKeyDown:
            if (wParam == kVkReturn && (lParam & kAltDown) != 0)
                return (lParam & kWasDown) != 0 ? KeyAction::Eat : KeyAction::Toggle;
            return KeyAction::Pass;
        case kWmSysChar:
            return wParam == '\r' ? KeyAction::Eat : KeyAction::Pass;
        case kWmSysCommand:
            return (wParam & 0xFFF0) == kScKeyMenu ? KeyAction::Eat : KeyAction::Pass;
        default:
            return KeyAction::Pass;
        }
    }

    // Alt+Enter's Enter kept from the game (it is Confirm, and a key binding may be on it): from a frame where Enter
    // goes down while Alt is held, Enter is taken out of the game's keyboard until it is let go, even if Alt is let go
    // first. Fed once a frame with the keyboard as the game read it.
    struct EnterFilter
    {
        bool latched = false;

        // Whether Enter is to be taken out this frame.
        bool step(bool altHeld, bool enterHeld, bool enterPressed)
        {
            if (enterPressed && altHeld)
                latched = true;
            if (!enterHeld)
                latched = false;
            return latched;
        }
    };

    // The game's keyboard as sKeyboard keeps it (+0x120): bit sets by virtual-key code, 8 words each.
    struct KeyArrays
    {
        uint32_t on[8], old[8], trg[8], rel[8], chg[8], rep[8];
    };
    static_assert(sizeof(KeyArrays) == 0xC0, "sKeyboard +0x120 .. +0x1E0");

    constexpr uint32_t kVkEscape = 0x1B, kVkLMenu = 0xA4, kVkRMenu = 0xA5;

    inline bool Has(const uint32_t (&set)[8], uint32_t vk)
    {
        return vk < 256 && ((set[vk >> 5] >> (vk & 31)) & 1) != 0;
    }

    inline void TakeOut(KeyArrays& k, uint32_t vk)
    {
        uint32_t mask = ~(1u << (vk & 31));
        size_t w = vk >> 5;
        k.on[w] &= mask;
        k.old[w] &= mask;
        k.trg[w] &= mask;
        k.rel[w] &= mask;
        k.chg[w] &= mask;
        k.rep[w] &= mask;
    }

    // One frame of the game's keyboard, right after the game read it (sKeyboard::move), before anything uses it:
    //  * Alt+Enter's Enter goes (EnterFilter);
    //  * Alt itself goes, VK_MENU and the left and right VK_LMENU / VK_RMENU: Alt is only for the Alt+Enter chord, which
    //    the window procedure handles. Every check of the game that took Alt (the pause menu's key and its Cancel, the
    //    movie and cutscene skips, the "any key" checks, the frame loop's own Alt+Enter, a key binding on Alt) sees no
    //    Alt; those that took Alt take Esc too (the pause menu's: Esc through the loader in play and as Cancel).
    // Returns whether Enter was taken out.
    inline bool FilterGameKeyboard(KeyArrays& k, EnterFilter& enter)
    {
        bool alt = Has(k.on, kVkMenu) || Has(k.on, kVkLMenu) || Has(k.on, kVkRMenu);
        bool dropEnter = enter.step(alt, Has(k.on, kVkReturn), Has(k.trg, kVkReturn));
        if (dropEnter)
            TakeOut(k, kVkReturn);
        TakeOut(k, kVkMenu);
        TakeOut(k, kVkLMenu);
        TakeOut(k, kVkRMenu);
        return dropEnter;
    }
    // The Fullscreen setting.
    enum class FullscreenMode
    {
        Borderless = 0, // a borderless window covering the monitor; no display mode change (the default)
        Exclusive = 1,  // the game's own full screen (D3D9 exclusive mode)
    };

    // Whether the present parameters the game asks for get Windowed = TRUE (and no refresh rate): the game wants full
    // screen and the setting is borderless.
    inline bool MakeBorderless(FullscreenMode mode, bool gameWindowed)
    {
        return mode == FullscreenMode::Borderless && !gameWindowed;
    }
}
