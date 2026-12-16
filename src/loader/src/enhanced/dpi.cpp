// High-DPI displays: the game declares no DPI awareness, so on a monitor scaled above 100% Windows
// stretches its window (a 1920x1080 window on a 200% 4K monitor fills the screen, blurred), and the
// sizes the game reads are scaled down to match. Declaring the process per-monitor DPI aware before
// the game makes its window gives the game real pixels: a 1080p window is 1920x1080 pixels on any
// monitor, and the desktop size it sees is the monitor's real one. Runs in the deferred init, at the
// CRT's start, before WinMain creates the window (once a window exists the awareness can't change).

#include "loader.h"
#include "log.h"

#include <windows.h>

namespace enhanced
{
    namespace
    {
        // DPI_AWARENESS_CONTEXT values (a HANDLE), spelled out so the loader needs no WINVER >= 0x0605.
        const HANDLE kPerMonitorV2 = reinterpret_cast<HANDLE>(static_cast<INT_PTR>(-4));
        const HANDLE kPerMonitor = reinterpret_cast<HANDLE>(static_cast<INT_PTR>(-3));
        using SetContextFn = BOOL(WINAPI*)(HANDLE); // DPI_AWARENESS_CONTEXT
        using GetDpiForSystemFn = UINT(WINAPI*)();
        using SetAwareFn = BOOL(WINAPI*)();
    }

    void InstallDpiAwareness()
    {
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        if (user32 == nullptr)
            user32 = LoadLibraryW(L"user32.dll");
        if (user32 == nullptr)
        {
            Log("dpi: user32.dll not loaded; the game keeps Windows' scaling");
            return;
        }
        auto setContext = reinterpret_cast<SetContextFn>(GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
        auto getDpi = reinterpret_cast<GetDpiForSystemFn>(GetProcAddress(user32, "GetDpiForSystem"));
        const char* how = nullptr;
        DWORD err = 0;
        if (setContext != nullptr)
        {
            if (setContext(kPerMonitorV2))
                how = "per-monitor v2";
            else if ((err = GetLastError()) != ERROR_ACCESS_DENIED && setContext(kPerMonitor))
                how = "per-monitor";
            else if (err == 0)
                err = GetLastError();
        }
        else if (auto setAware = reinterpret_cast<SetAwareFn>(GetProcAddress(user32, "SetProcessDPIAware")); setAware != nullptr && setAware())
            how = "system (an older Windows)";
        if (how != nullptr)
            Log("dpi: the game is DPI aware (%s): no stretching by Windows; system DPI %u", how, getDpi != nullptr ? getDpi() : 0u);
        else if (err == ERROR_ACCESS_DENIED)
            Log("dpi: the awareness was already set (the exe's manifest or a compatibility setting); left as it is");
        else
            Log("dpi: setting the DPI awareness failed (error %lu); the game keeps Windows' scaling", err);
    }
}
