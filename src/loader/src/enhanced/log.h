#pragma once

#include <windows.h>

namespace enhanced
{
    // Opens <dir>\enhanced.log for appending (never cleared) and writes a dated line marking the new run.
    void LogOpen(const wchar_t* dir);
    void LogClose();

    // printf-style. Lines get a timestamp (ms since start) and thread id; a newline is added.
    void Log(const char* fmt, ...);
    void LogW(const wchar_t* fmt, ...);
}
