// Full screen and Alt (src/enhanced/display_logic.h): the picture's rect in a borderless window, the mouse in the
// picture, the window messages eaten, and Alt+Enter's Enter kept from the game.
#include "enhanced/display_logic.h"

#include <cstdio>
#include <cstring>
#include <initializer_list>

using namespace enhanced::display;

namespace
{
    int g_failures = 0;

#define CHECK(expr)                                                                                                    \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(expr))                                                                                                   \
        {                                                                                                              \
            std::fprintf(stderr, "FAIL (%s:%d): %s\n", __FILE__, __LINE__, #expr);                                     \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (false)

    bool Is(const Rect& r, int left, int top, int right, int bottom)
    {
        return r == Rect{left, top, right, bottom};
    }

    void FitKeepsTheAspect()
    {
        // The same aspect: the whole client area, scaled up or down.
        CHECK(Is(FitRect(1920, 1080, 2560, 1440), 0, 0, 2560, 1440));
        CHECK(Is(FitRect(1920, 1080, 1920, 1080), 0, 0, 1920, 1080));
        CHECK(Is(FitRect(3840, 2160, 1920, 1080), 0, 0, 1920, 1080));
        // 16:9 on 16:10: bars above and below.
        CHECK(Is(FitRect(1920, 1080, 1920, 1200), 0, 60, 1920, 1140));
        // 4:3 on 16:9: bars left and right.
        CHECK(Is(FitRect(1024, 768, 1920, 1080), 240, 0, 1680, 1080));
        CHECK(Is(FitRect(640, 480, 2560, 1440), 320, 0, 2240, 1440));
        // 16:9 on an ultrawide 21:9.
        CHECK(Is(FitRect(1920, 1080, 3440, 1440), 440, 0, 3000, 1440));
        // 1366x768 is not exactly 16:9: a bar of one pixel is not worth it.
        CHECK(Is(FitRect(1366, 768, 1920, 1080), 0, 0, 1920, 1080));
        // Nothing to fit: the whole client area.
        CHECK(Is(FitRect(0, 0, 1920, 1080), 0, 0, 1920, 1080));
        CHECK(Is(FitRect(1920, 1080, 0, 0), 0, 0, 0, 0));
    }

    void MouseGoesToTheBackBuffer()
    {
        // 1920x1080 on 2560x1440: scaled by 3/4.
        Rect fit = FitRect(1920, 1080, 2560, 1440);
        int x = 2560, y = 1440;
        ClientToBackBuffer(fit, 1920, 1080, x, y);
        CHECK(x == 1920 && y == 1080);
        x = 1280, y = 720;
        ClientToBackBuffer(fit, 1920, 1080, x, y);
        CHECK(x == 960 && y == 540);
        // 4:3 pillarboxed: the left bar is left of the picture.
        fit = FitRect(1024, 768, 1920, 1080);
        x = 240, y = 0;
        ClientToBackBuffer(fit, 1024, 768, x, y);
        CHECK(x == 0 && y == 0);
        x = 1680, y = 1080;
        ClientToBackBuffer(fit, 1024, 768, x, y);
        CHECK(x == 1024 && y == 768);
        x = 100, y = 540;
        ClientToBackBuffer(fit, 1024, 768, x, y);
        CHECK(x < 0 && y == 384);
        x = 1900;
        ClientToBackBuffer(fit, 1024, 768, x, y);
        CHECK(x > 1024);
        // The same size: unchanged.
        fit = FitRect(1920, 1080, 1920, 1080);
        x = 123, y = 456;
        ClientToBackBuffer(fit, 1920, 1080, x, y);
        CHECK(x == 123 && y == 456);
        // Just left of the picture rounds down to -1, not 0.
        fit = FitRect(1024, 768, 1920, 1080);
        x = 239, y = 0;
        ClientToBackBuffer(fit, 1024, 768, x, y);
        CHECK(x == -1);
    }

    void AltMessages()
    {
        const uintptr_t altEnter = 0x201C0001, altEnterRepeat = 0x601C0001, enter = 0x001C0001;
        CHECK(ClassifyMessage(kWmSysKeyDown, kVkReturn, altEnter) == KeyAction::Toggle);
        CHECK(ClassifyMessage(kWmSysKeyDown, kVkReturn, altEnterRepeat) == KeyAction::Eat);
        CHECK(ClassifyMessage(kWmSysKeyDown, kVkReturn, enter) == KeyAction::Pass); // F10 held then Enter: no Alt
        CHECK(ClassifyMessage(kWmSysChar, '\r', altEnter) == KeyAction::Eat);
        CHECK(ClassifyMessage(kWmSysChar, 'a', 0x201E0001) == KeyAction::Pass);
        // Alt alone, F10, Alt+Space: SC_KEYMENU, with its low bits too.
        CHECK(ClassifyMessage(kWmSysCommand, kScKeyMenu, 0) == KeyAction::Eat);
        CHECK(ClassifyMessage(kWmSysCommand, kScKeyMenu | 0x3, ' ') == KeyAction::Eat);
        // Alt+F4: its key down and SC_CLOSE go on; so do Alt itself, the other system commands and other messages.
        CHECK(ClassifyMessage(kWmSysKeyDown, 0x73, 0x203E0001) == KeyAction::Pass);
        CHECK(ClassifyMessage(kWmSysCommand, 0xF060, 0) == KeyAction::Pass);  // SC_CLOSE
        CHECK(ClassifyMessage(kWmSysCommand, 0xF020, 0) == KeyAction::Pass);  // SC_MINIMIZE
        CHECK(ClassifyMessage(kWmSysKeyDown, kVkMenu, 0x20380001) == KeyAction::Pass);
        CHECK(ClassifyMessage(0x0100, kVkReturn, enter) == KeyAction::Pass); // WM_KEYDOWN Enter
    }

    void EnterKeptFromTheGame()
    {
        EnterFilter f;
        // Enter alone: the game gets it.
        CHECK(!f.step(false, true, true));
        CHECK(!f.step(false, true, false));
        CHECK(!f.step(false, false, false));
        // Alt, then Enter: taken out while Enter is held, also once Alt is let go.
        CHECK(!f.step(true, false, false));
        CHECK(f.step(true, true, true));
        CHECK(f.step(true, true, false));
        CHECK(f.step(false, true, false));
        // Let go: back to the game.
        CHECK(!f.step(false, false, false));
        CHECK(!f.step(false, true, true));
        // Enter held first, then Alt: the game had that Enter already; a new press with Alt is taken out.
        f = EnterFilter{};
        CHECK(!f.step(false, true, true));
        CHECK(!f.step(true, true, false));
        CHECK(!f.step(true, false, false));
        CHECK(f.step(true, true, true));
        // Pressed and let go within one frame (the press with no hold): nothing stays latched.
        f = EnterFilter{};
        CHECK(!f.step(true, false, true));
        CHECK(!f.latched);
    }

    void Set(uint32_t (&set)[8], uint32_t vk)
    {
        set[vk >> 5] |= 1u << (vk & 31);
    }

    void AltNeverReachesTheGame()
    {
        // Alt alone, as sKeyboard::move leaves it (DirectInput's left Alt: VK_LMENU, folded into VK_MENU).
        KeyArrays k{};
        for (uint32_t vk : {kVkMenu, kVkLMenu})
        {
            Set(k.on, vk);
            Set(k.trg, vk);
            Set(k.chg, vk);
            Set(k.rep, vk);
        }
        EnterFilter f;
        CHECK(!FilterGameKeyboard(k, f));
        KeyArrays none{};
        CHECK(std::memcmp(&k, &none, sizeof(k)) == 0);
        // Right Alt, released this frame: gone too.
        k = KeyArrays{};
        Set(k.old, kVkRMenu);
        Set(k.old, kVkMenu);
        Set(k.rel, kVkRMenu);
        Set(k.rel, kVkMenu);
        FilterGameKeyboard(k, f);
        CHECK(std::memcmp(&k, &none, sizeof(k)) == 0);
        // Alt+Enter: both gone, and Enter stays gone while held after Alt is let go.
        k = KeyArrays{};
        Set(k.on, kVkMenu);
        Set(k.on, kVkLMenu);
        Set(k.on, kVkReturn);
        Set(k.trg, kVkReturn);
        CHECK(FilterGameKeyboard(k, f));
        CHECK(std::memcmp(&k, &none, sizeof(k)) == 0);
        k = KeyArrays{};
        Set(k.on, kVkReturn);
        CHECK(FilterGameKeyboard(k, f));
        CHECK(!Has(k.on, kVkReturn));
        k = KeyArrays{};
        CHECK(!FilterGameKeyboard(k, f));
        // Esc, Shift, Enter and the others stay, with or without Alt.
        k = KeyArrays{};
        for (uint32_t vk : {kVkEscape, 0x10u, kVkReturn, 0x46u, 0xA0u})
        {
            Set(k.on, vk);
            Set(k.trg, vk);
        }
        CHECK(!FilterGameKeyboard(k, f));
        for (uint32_t vk : {kVkEscape, 0x10u, kVkReturn, 0x46u, 0xA0u})
            CHECK(Has(k.on, vk) && Has(k.trg, vk));
        Set(k.on, kVkMenu);
        Set(k.trg, kVkEscape);
        FilterGameKeyboard(k, f);
        CHECK(Has(k.trg, kVkEscape) && !Has(k.on, kVkMenu));
    }
    void BorderlessParameters()
    {
        CHECK(MakeBorderless(FullscreenMode::Borderless, false));
        CHECK(!MakeBorderless(FullscreenMode::Borderless, true)); // windowed: as it is
        CHECK(!MakeBorderless(FullscreenMode::Exclusive, false));
        CHECK(!MakeBorderless(FullscreenMode::Exclusive, true));
    }
}

int main()
{
    FitKeepsTheAspect();
    MouseGoesToTheBackBuffer();
    AltMessages();
    EnterKeptFromTheGame();
    AltNeverReachesTheGame();
    BorderlessParameters();
    if (g_failures != 0)
    {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("display_logic_test: all passed\n");
    return 0;
}
