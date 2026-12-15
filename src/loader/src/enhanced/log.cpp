#include "log.h"
#include "loader.h"

#include <cstdarg>
#include <cstdio>

namespace enhanced
{
    static HANDLE s_file = INVALID_HANDLE_VALUE;
    static CRITICAL_SECTION s_lock;
    static ULONGLONG s_start;

    void LogOpen(const wchar_t* dir)
    {
        InitializeCriticalSection(&s_lock);
        s_start = GetTickCount64();
        wchar_t path[MAX_PATH * 2];
        if (!FormatPath(path, L"%s\\enhanced.log", dir))
            return;
        // The last runs' logs are kept: enhanced-prev.log (the last run), then enhanced-prev2.log ..
        // enhanced-prev5.log, so a player who restarts the game a few times after a problem still has
        // the log of the run it happened in.
        constexpr int kKeep = 5;
        wchar_t from[MAX_PATH * 2], to[MAX_PATH * 2];
        for (int n = kKeep; n >= 2; n--)
        {
            bool ok = n - 1 == 1 ? FormatPath(from, L"%s\\enhanced-prev.log", dir) : FormatPath(from, L"%s\\enhanced-prev%d.log", dir, n - 1);
            if (ok && FormatPath(to, L"%s\\enhanced-prev%d.log", dir, n))
                MoveFileExW(from, to, MOVEFILE_REPLACE_EXISTING);
        }
        if (FormatPath(to, L"%s\\enhanced-prev.log", dir))
            MoveFileExW(path, to, MOVEFILE_REPLACE_EXISTING);
        // Called before any file hooks are installed, so this is the real CreateFileW.
        s_file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                             CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    }

    void LogClose()
    {
        if (s_file != INVALID_HANDLE_VALUE)
        {
            CloseHandle(s_file);
            s_file = INVALID_HANDLE_VALUE;
        }
    }

    static void WriteLine(const char* text)
    {
        if (s_file == INVALID_HANDLE_VALUE)
            return;
        char line[2048];
        auto elapsed = GetTickCount64() - s_start;
        int n = snprintf(line, sizeof(line), "[%6llu.%03llu %5lu] %s\r\n", elapsed / 1000, elapsed % 1000,
                         GetCurrentThreadId(), text);
        if (n < 0)
            return;
        if (n >= static_cast<int>(sizeof(line)))
            n = sizeof(line) - 1;
        EnterCriticalSection(&s_lock);
        DWORD written;
        WriteFile(s_file, line, static_cast<DWORD>(n), &written, nullptr);
        LeaveCriticalSection(&s_lock);
    }

    void Log(const char* fmt, ...)
    {
        char buf[1900];
        va_list args;
        va_start(args, fmt);
        vsnprintf(buf, sizeof(buf), fmt, args);
        va_end(args);
        WriteLine(buf);
    }

    void LogW(const wchar_t* fmt, ...)
    {
        wchar_t wbuf[1900];
        va_list args;
        va_start(args, fmt);
        _vsnwprintf_s(wbuf, _TRUNCATE, fmt, args);
        va_end(args);
        char buf[1900 * 3];
        if (WideCharToMultiByte(CP_UTF8, 0, wbuf, -1, buf, sizeof(buf), nullptr, nullptr) == 0)
            buf[0] = '\0';
        WriteLine(buf);
    }
}
