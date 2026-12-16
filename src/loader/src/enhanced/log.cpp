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
        // One log, appended to and never cleared: each run starts with a dated header line, so no run's log
        // is ever lost to a restart. Called before any file hooks are installed, so this is the real
        // CreateFileW. FILE_APPEND_DATA makes every write land at the end, even with the file open elsewhere.
        s_file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                             OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (s_file == INVALID_HANDLE_VALUE)
            return;
        SYSTEMTIME t;
        GetLocalTime(&t);
        char header[160];
        int n = snprintf(header, sizeof(header), "\r\n======== %04u-%02u-%02u %02u:%02u:%02u  new run (pid %lu) ========\r\n",
                         t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, GetCurrentProcessId());
        if (n > 0 && n < static_cast<int>(sizeof(header)))
        {
            DWORD written;
            WriteFile(s_file, header, static_cast<DWORD>(n), &written, nullptr);
        }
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
        // [<local wall clock> <seconds since the run's start> <thread id>]: the wall clock lines the two players'
        // logs up with each other and with what they saw. tools/ parses this prefix.
        char line[2048];
        auto elapsed = GetTickCount64() - s_start;
        SYSTEMTIME t;
        GetLocalTime(&t);
        int n = snprintf(line, sizeof(line), "[%02u:%02u:%02u.%03u %6llu.%03llu %5lu] %s\r\n", t.wHour, t.wMinute,
                         t.wSecond, t.wMilliseconds, elapsed / 1000, elapsed % 1000, GetCurrentThreadId(), text);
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
