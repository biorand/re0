// Mod redirection: when the game opens <game>\nativePC\<path> for reading and a mod has
// nativePC\<path> (mods.cpp; the last mod in load order wins), the mod's file is opened instead:
// the file in a folder mod, or the extracted copy of a zip mod in mods\.cache\. Every file open
// is logged so we can see what the engine loads and when.
//
// Hooks the exe's imports of CreateFileA/W, GetFileAttributesA and FindFirstFileA.
// Our own calls (log, mod lookups) use kernel32 directly and are not hooked.

#include "hook.h"
#include "loader.h"
#include "log.h"

#include <cwchar>

namespace
{
    wchar_t s_nativeDir[MAX_PATH * 2]; // <game>\nativePC\ (with trailing backslash)
    size_t s_nativeDirLen;
    bool s_nativeDirOk;

    decltype(&CreateFileA) s_realCreateFileA;
    decltype(&CreateFileW) s_realCreateFileW;
    decltype(&GetFileAttributesA) s_realGetFileAttributesA;
    decltype(&FindFirstFileA) s_realFindFirstFileA;

    bool IsFile(const wchar_t* path)
    {
        DWORD attr = GetFileAttributesW(path);
        return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
    }

    // Path relative to nativePC\, or nullptr if the path is not under nativePC.
    // full receives the absolute path.
    const wchar_t* RelativeToNative(const wchar_t* path, wchar_t (&full)[MAX_PATH * 2])
    {
        DWORD n = GetFullPathNameW(path, MAX_PATH * 2, full, nullptr);
        if (n == 0 || n >= MAX_PATH * 2)
            return nullptr;
        for (auto p = full; *p != L'\0'; p++)
            if (*p == L'/')
                *p = L'\\';
        if (_wcsnicmp(full, s_nativeDir, s_nativeDirLen) != 0)
            return nullptr;
        return full + s_nativeDirLen;
    }

    // Fills overlay with a mod's copy of a nativePC path if a mod has that file.
    bool FindOverlay(const wchar_t* path, wchar_t (&overlay)[MAX_PATH * 2])
    {
        if (!s_nativeDirOk || path == nullptr)
            return false;
        wchar_t full[MAX_PATH * 2];
        auto rel = RelativeToNative(path, full);
        if (rel == nullptr)
            return false;
        // Files the loader builds itself (optionstex.cpp: the option arcs with the "Enhanced" label).
        if (biorand::FindGeneratedFile(rel, overlay))
            return true;
        if (!biorand::HaveModFiles())
            return false;
        wchar_t modRel[MAX_PATH * 2];
        if (!biorand::FormatPath(modRel, L"nativePC\\%s", rel) || !biorand::FindModFile(modRel, overlay))
            return false;
        return IsFile(overlay);
    }

    // The code page the *A file APIs use (SetFileApisToOEM switches it).
    UINT FileApiCodePage()
    {
        return AreFileApisANSI() ? CP_ACP : CP_OEMCP;
    }

    bool ToWide(const char* s, wchar_t (&out)[MAX_PATH * 2])
    {
        return s != nullptr && MultiByteToWideChar(FileApiCodePage(), 0, s, -1, out, MAX_PATH * 2) != 0;
    }

    // Anything that could modify or delete the file is never redirected.
    bool IsWrite(DWORD access, DWORD disposition, DWORD flags)
    {
        constexpr DWORD kWriteAccess = GENERIC_WRITE | GENERIC_ALL | MAXIMUM_ALLOWED | FILE_WRITE_DATA |
                                       FILE_APPEND_DATA | FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES | DELETE |
                                       WRITE_DAC | WRITE_OWNER;
        return (access & kWriteAccess) != 0 || (flags & FILE_FLAG_DELETE_ON_CLOSE) != 0 ||
               disposition == CREATE_ALWAYS || disposition == CREATE_NEW || disposition == TRUNCATE_EXISTING;
    }

    void LogOpen(const wchar_t* api, const wchar_t* path, DWORD access, HANDLE h, DWORD error)
    {
        const wchar_t* mode = (access & GENERIC_WRITE) ? L"w" : L"r";
        if (h != INVALID_HANDLE_VALUE)
            biorand::LogW(L"%s %s %s", api, mode, path);
        else
            biorand::LogW(L"%s %s %s -> error %lu", api, mode, path, error);

        // Rooms are loaded from arc\room\<stage>\<room>.arc; make them easy to grep for.
        if (auto room = wcsstr(path, L"arc\\room\\"))
            biorand::LogW(L"room arc: %s", room + 9);
    }

    HANDLE OpenCommon(const wchar_t* api, const wchar_t* wpath, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa,
                      DWORD disposition, DWORD flags, HANDLE templ, bool* redirected)
    {
        *redirected = false;
        wchar_t overlay[MAX_PATH * 2];
        if (!IsWrite(access, disposition, flags) && FindOverlay(wpath, overlay))
        {
            *redirected = true;
            HANDLE h = CreateFileW(overlay, access, share, sa, disposition, flags, templ);
            DWORD err = GetLastError();
            biorand::LogW(L"redirect %s -> %s%s", wpath, overlay,
                          h == INVALID_HANDLE_VALUE ? L" (open failed)" : L"");
            LogOpen(api, overlay, access, h, err);
            SetLastError(err);
            return h;
        }
        return INVALID_HANDLE_VALUE;
    }

    HANDLE WINAPI Hook_CreateFileW(LPCWSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa,
                                   DWORD disposition, DWORD flags, HANDLE templ)
    {
        bool redirected;
        HANDLE h = OpenCommon(L"CreateFileW", path, access, share, sa, disposition, flags, templ, &redirected);
        if (redirected)
            return h;
        h = s_realCreateFileW(path, access, share, sa, disposition, flags, templ);
        DWORD err = GetLastError();
        LogOpen(L"CreateFileW", path != nullptr ? path : L"(null)", access, h, err);
        SetLastError(err);
        return h;
    }

    HANDLE WINAPI Hook_CreateFileA(LPCSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa,
                                   DWORD disposition, DWORD flags, HANDLE templ)
    {
        // Fallback only for when the GetSystemTimeAsFileTime hook fails to install;
        // CreateFileA may run on a resource-loader thread while the main thread is running.
        biorand::RunDeferredInit();
        wchar_t wpath[MAX_PATH * 2];
        bool haveWide = ToWide(path, wpath);
        if (haveWide)
        {
            bool redirected;
            HANDLE h = OpenCommon(L"CreateFileA", wpath, access, share, sa, disposition, flags, templ, &redirected);
            if (redirected)
                return h;
        }
        HANDLE h = s_realCreateFileA(path, access, share, sa, disposition, flags, templ);
        DWORD err = GetLastError();
        LogOpen(L"CreateFileA", haveWide ? wpath : L"(null)", access, h, err);
        SetLastError(err);
        return h;
    }

    DWORD WINAPI Hook_GetFileAttributesA(LPCSTR path)
    {
        wchar_t wpath[MAX_PATH * 2], overlay[MAX_PATH * 2];
        bool haveWide = ToWide(path, wpath);
        if (haveWide && FindOverlay(wpath, overlay))
        {
            DWORD attr = GetFileAttributesW(overlay);
            biorand::LogW(L"GetFileAttributesA %s -> overlay %s", wpath, overlay);
            return attr;
        }
        DWORD attr = s_realGetFileAttributesA(path);
        DWORD err = GetLastError();
        if (attr == INVALID_FILE_ATTRIBUTES)
            biorand::LogW(L"GetFileAttributesA %s -> error %lu", haveWide ? wpath : L"(null)", err);
        else
            biorand::LogW(L"GetFileAttributesA %s -> 0x%lX", haveWide ? wpath : L"(null)", attr);
        SetLastError(err);
        return attr;
    }

    HANDLE WINAPI Hook_FindFirstFileA(LPCSTR pattern, LPWIN32_FIND_DATAA data)
    {
        wchar_t wpattern[MAX_PATH * 2], overlay[MAX_PATH * 2];
        bool haveWide = ToWide(pattern, wpattern);
        // Only exact names (no wildcards) are redirected.
        if (haveWide && wcspbrk(wpattern, L"*?") == nullptr && FindOverlay(wpattern, overlay))
        {
            // A lossy conversion could turn a character into '?', a wildcard; only use an exact one.
            char overlayA[MAX_PATH * 2];
            // (UTF-8 is lossless, and rejects these flags.)
            BOOL lossy = FALSE;
            UINT cp = FileApiCodePage();
            bool utf8 = cp == CP_UTF8 || (cp == CP_ACP && GetACP() == CP_UTF8);
            if (WideCharToMultiByte(cp, utf8 ? 0 : WC_NO_BEST_FIT_CHARS, overlay, -1, overlayA, sizeof(overlayA),
                                    nullptr, utf8 ? nullptr : &lossy) != 0 &&
                !lossy)
            {
                biorand::LogW(L"FindFirstFileA %s -> overlay %s", wpattern, overlay);
                return s_realFindFirstFileA(overlayA, data);
            }
        }
        HANDLE h = s_realFindFirstFileA(pattern, data);
        DWORD err = GetLastError();
        biorand::LogW(L"FindFirstFileA %s%s", haveWide ? wpattern : L"(null)",
                      h == INVALID_HANDLE_VALUE ? L" -> no match" : L"");
        SetLastError(err);
        return h;
    }

    template <typename T>
    void Hook(HMODULE exe, const char* name, T hook, T& real)
    {
        real = reinterpret_cast<T>(biorand::HookImport(exe, "kernel32.dll", name, reinterpret_cast<void*>(hook)));
        biorand::Log("hook %s: %s", name, real != nullptr ? "ok" : "not imported");
    }
}

namespace biorand
{
    void InstallFileHooks(HMODULE exe)
    {
        s_nativeDirOk = FormatPath(s_nativeDir, L"%s\\nativePC\\", GameDir());
        s_nativeDirLen = wcslen(s_nativeDir);
        InitMods();

        Hook(exe, "CreateFileW", &Hook_CreateFileW, s_realCreateFileW);
        Hook(exe, "CreateFileA", &Hook_CreateFileA, s_realCreateFileA);
        Hook(exe, "GetFileAttributesA", &Hook_GetFileAttributesA, s_realGetFileAttributesA);
        Hook(exe, "FindFirstFileA", &Hook_FindFirstFileA, s_realFindFirstFileA);
    }
}
