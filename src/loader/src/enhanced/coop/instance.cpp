// Co-op: let several re0hd.exe processes run on one PC (two players on one machine for testing).
//
// The game refuses a second instance. With a session on the command line (--host / --join) or a [coop]
// section in enhanced-debug.ini (main.cpp), the named kernel objects the game creates get a per-instance suffix and FindWindowW does not see the other instance's window.

#include "../coop/coop.h"
#include "../hook.h"
#include "../log.h"

#include <cstdio>
#include <cstring>

namespace
{
    using CreateMutexAFn = HANDLE(WINAPI*)(LPSECURITY_ATTRIBUTES, BOOL, LPCSTR);
    using FindWindowWFn = HWND(WINAPI*)(LPCWSTR, LPCWSTR);
    CreateMutexAFn s_realCreateMutexA;
    FindWindowWFn s_realFindWindowW;

    HANDLE WINAPI Hook_CreateMutexA(LPSECURITY_ATTRIBUTES sa, BOOL owner, LPCSTR name)
    {
        if (name == nullptr)
            return s_realCreateMutexA(sa, owner, name);
        char renamed[MAX_PATH];
        sprintf_s(renamed, "%s.re0-enhanced-%u", name, static_cast<unsigned>(GetCurrentProcessId()));
        HANDLE h = s_realCreateMutexA(sa, owner, renamed);
        enhanced::Log("coop: CreateMutexA(\"%s\") -> \"%s\" (%p, err %lu)", name, renamed, h, GetLastError());
        return h;
    }

    HWND WINAPI Hook_FindWindowW(LPCWSTR cls, LPCWSTR title)
    {
        HWND h = s_realFindWindowW(cls, title);
        enhanced::LogW(L"coop: FindWindowW(%s, %s) -> %p, reported as none",
                      (reinterpret_cast<uintptr_t>(cls) >> 16) ? cls : L"<atom>", title ? title : L"<null>", h);
        return nullptr;
    }
}

namespace enhanced::coop
{
    void InstallInstanceHooks(HMODULE exe)
    {
        s_realCreateMutexA = reinterpret_cast<CreateMutexAFn>(
            HookImport(exe, "kernel32.dll", "CreateMutexA", reinterpret_cast<void*>(&Hook_CreateMutexA)));
        s_realFindWindowW = reinterpret_cast<FindWindowWFn>(
            HookImport(exe, "user32.dll", "FindWindowW", reinterpret_cast<void*>(&Hook_FindWindowW)));
        Log("coop: multi-instance hooks: CreateMutexA %s, FindWindowW %s", s_realCreateMutexA ? "ok" : "FAILED",
            s_realFindWindowW ? "ok" : "FAILED");
    }
}
