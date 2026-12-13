#pragma once

#include <windows.h>

namespace biorand
{
    // Opens <dir>\biorand.log; the previous run's log becomes biorand-prev.log.
    void LogOpen(const wchar_t* dir);
    void LogClose();

    // printf-style. Lines get a timestamp (ms since start) and thread id; a newline is added.
    void Log(const char* fmt, ...);
    void LogW(const wchar_t* fmt, ...);
}
