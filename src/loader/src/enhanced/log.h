#pragma once

#include <windows.h>

namespace enhanced
{
    // Opens <dir>\enhanced.log; the last runs' logs become enhanced-prev.log, enhanced-prev2.log .. enhanced-prev5.log.
    void LogOpen(const wchar_t* dir);
    void LogClose();

    // printf-style. Lines get a timestamp (ms since start) and thread id; a newline is added.
    void Log(const char* fmt, ...);
    void LogW(const wchar_t* fmt, ...);
}
