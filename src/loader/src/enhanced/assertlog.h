#pragma once

// The game's fatal asserts in the log (assertlog.cpp).

namespace enhanced
{
    // Logs the game's fatal asserts (0x401F50: it writes to address 0 after formatting its message) with the code
    // addresses on the stack, before the game crashes on them.
    void InstallAssertLog();
}
