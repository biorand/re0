// Mod redirection: when the game opens <game>\nativePC\<path> for reading and a mod has
// nativePC\<path> (mods.cpp; the last mod in load order wins), the mod's file is used instead.
//
// * A folder mod's file: CreateFileA/W open the file in the mod folder instead.
// * A zip mod's file (biorand/re0#178): served straight from the zip through the engine's own file
//   system hook. MtFile::open (0x67EB90) asks a table of 8 callbacks at 0xDD4718 (claim, open, size,
//   read, seek, close, readAsync, wait) before it calls CreateFileA. Only the unused sDLC service
//   ever fills it, so it is null in this build and the loader fills it (InstallZipFileSystem). Two
//   engine bugs get in the way and are patched: read/seek/tell honour the hook only for mode 0x12,
//   so a claimed mode-0x11 open (sync resource loads, movies, .sngw streams) is turned into 0x12;
//   and seek does not store the new position for a hooked file, so it does now.
//
// Existence checks never ask the table (MtFile::exists is GetFileAttributesA, directory scans use
// FindFirstFileA), so those hooks answer for files that are only in a zip.
//
// Every file open is logged so we can see what the engine loads and when. Hooks the exe's imports
// of CreateFileA/W, GetFileAttributesA and FindFirstFileA/FindNextFileA/FindClose. Our own calls
// (log, mod lookups) use kernel32 directly and are not hooked.

#include "hook.h"
#include "loader.h"
#include "log.h"

#include <cstring>
#include <cwchar>
#include <memory>
#include <new>
#include <vector>

namespace
{
    wchar_t s_nativeDir[MAX_PATH * 2]; // <game>\nativePC\ (with trailing backslash)
    size_t s_nativeDirLen;
    bool s_nativeDirOk;
    bool s_zipServed; // the engine's file system hook serves the zip mods (InstallZipFileSystem)

    decltype(&CreateFileA) s_realCreateFileA;
    decltype(&CreateFileW) s_realCreateFileW;
    decltype(&GetFileAttributesA) s_realGetFileAttributesA;
    decltype(&FindFirstFileA) s_realFindFirstFileA;
    decltype(&FindNextFileA) s_realFindNextFileA;
    decltype(&FindClose) s_realFindClose;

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

    // The path in a mod (nativePC\<rel>) of a game path under <game>\nativePC\.
    bool ModPath(const wchar_t* path, wchar_t (&modRel)[MAX_PATH * 2])
    {
        if (!s_nativeDirOk || path == nullptr || !biorand::HaveModFiles())
            return false;
        wchar_t full[MAX_PATH * 2];
        auto rel = RelativeToNative(path, full);
        return rel != nullptr && biorand::FormatPath(modRel, L"nativePC\\%s", rel);
    }

    // Fills overlay with a folder mod's copy of a nativePC path if a folder mod has that file.
    bool FindOverlay(const wchar_t* path, wchar_t (&overlay)[MAX_PATH * 2])
    {
        wchar_t modRel[MAX_PATH * 2];
        return ModPath(path, modRel) && biorand::FindFolderModFile(modRel, overlay) && IsFile(overlay);
    }

    // Whether a nativePC path is served from a zip mod (and its size, time and mod).
    bool FindZipServed(const wchar_t* path, uint32_t* size = nullptr, FILETIME* time = nullptr,
                       const wchar_t** modName = nullptr)
    {
        wchar_t modRel[MAX_PATH * 2];
        return s_zipServed && ModPath(path, modRel) && biorand::FindZipModFile(modRel, size, time, modName);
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

    // Rooms are loaded from arc\room\<stage>\<room>.arc; make them easy to grep for.
    void LogRoomArc(const wchar_t* path)
    {
        if (auto room = wcsstr(path, L"arc\\room\\"))
            biorand::LogW(L"room arc: %s", room + 9);
    }

    void LogOpen(const wchar_t* api, const wchar_t* path, DWORD access, HANDLE h, DWORD error)
    {
        const wchar_t* mode = (access & GENERIC_WRITE) ? L"w" : L"r";
        if (h != INVALID_HANDLE_VALUE)
            biorand::LogW(L"%s %s %s", api, mode, path);
        else
            biorand::LogW(L"%s %s %s -> error %lu", api, mode, path, error);
        LogRoomArc(path);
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
        const wchar_t* modName = nullptr;
        if (haveWide && FindZipServed(wpath, nullptr, nullptr, &modName))
        {
            // MtFile::exists and friends: the file is there, it is just in a zip.
            biorand::LogW(L"GetFileAttributesA %s -> zip %s", wpath, modName);
            SetLastError(ERROR_SUCCESS);
            return FILE_ATTRIBUTE_NORMAL;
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

    // Find handles we return for a zip file (FindFirstFileA with an exact name): each is a block of
    // our own memory, so its address can't be a real find handle.
    CRITICAL_SECTION s_findLock;
    std::vector<void*> s_zipFinds;

    bool IsZipFind(HANDLE h, bool remove)
    {
        EnterCriticalSection(&s_findLock);
        bool found = false;
        for (size_t i = 0; i < s_zipFinds.size() && !found; i++)
        {
            if (s_zipFinds[i] != h)
                continue;
            found = true;
            if (remove)
            {
                delete static_cast<char*>(s_zipFinds[i]);
                s_zipFinds.erase(s_zipFinds.begin() + static_cast<ptrdiff_t>(i));
            }
        }
        LeaveCriticalSection(&s_findLock);
        return found;
    }

    // FindFirstFileA's answer for a file in a zip: one match, the file itself.
    HANDLE FindZipFile(const wchar_t* path, LPWIN32_FIND_DATAA data)
    {
        uint32_t size = 0;
        FILETIME time{};
        const wchar_t* modName = nullptr;
        if (!FindZipServed(path, &size, &time, &modName))
            return INVALID_HANDLE_VALUE;
        WIN32_FIND_DATAA found{};
        found.dwFileAttributes = FILE_ATTRIBUTE_NORMAL;
        found.ftCreationTime = found.ftLastAccessTime = found.ftLastWriteTime = time;
        found.nFileSizeLow = size;
        const wchar_t* name = wcsrchr(path, L'\\');
        const wchar_t* slash = wcsrchr(path, L'/');
        name = slash > name ? slash : name;
        name = name != nullptr ? name + 1 : path;
        if (WideCharToMultiByte(FileApiCodePage(), 0, name, -1, found.cFileName, sizeof(found.cFileName), nullptr, nullptr) == 0)
            return INVALID_HANDLE_VALUE;
        void* handle = new (std::nothrow) char;
        if (handle == nullptr)
            return INVALID_HANDLE_VALUE;
        EnterCriticalSection(&s_findLock);
        s_zipFinds.push_back(handle);
        LeaveCriticalSection(&s_findLock);
        *data = found;
        biorand::LogW(L"FindFirstFileA %s -> zip %s", path, modName);
        return static_cast<HANDLE>(handle);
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
        if (haveWide && data != nullptr && wcspbrk(wpattern, L"*?") == nullptr)
        {
            HANDLE h = FindZipFile(wpattern, data);
            if (h != INVALID_HANDLE_VALUE)
                return h;
        }
        HANDLE h = s_realFindFirstFileA(pattern, data);
        DWORD err = GetLastError();
        biorand::LogW(L"FindFirstFileA %s%s", haveWide ? wpattern : L"(null)",
                      h == INVALID_HANDLE_VALUE ? L" -> no match" : L"");
        SetLastError(err);
        return h;
    }

    BOOL WINAPI Hook_FindNextFileA(HANDLE find, LPWIN32_FIND_DATAA data)
    {
        if (IsZipFind(find, false))
        {
            SetLastError(ERROR_NO_MORE_FILES);
            return FALSE;
        }
        return s_realFindNextFileA(find, data);
    }

    BOOL WINAPI Hook_FindClose(HANDLE find)
    {
        if (IsZipFind(find, true))
            return TRUE;
        return s_realFindClose(find);
    }

    template <typename T>
    void Hook(HMODULE exe, const char* name, T hook, T& real)
    {
        real = reinterpret_cast<T>(biorand::HookImport(exe, "kernel32.dll", name, reinterpret_cast<void*>(hook)));
        biorand::Log("hook %s: %s", name, real != nullptr ? "ok" : "not imported");
    }

    // --- The engine's file system hook (MtFile, Jan 28 2025 build) ------------------------------
    // A handle is an index into s_open. MtFile keeps its own position (+0x10) and clamps reads to
    // the size; ours is kept in step by the seek patch.

    constexpr uintptr_t kFsTable = 0xDD4718; // claim, open, size, read, seek, close, readAsync, wait
    constexpr int kFsSlots = 8;

    struct Site
    {
        const char* name;
        uintptr_t address;
        uint8_t length;
        uint8_t expect[14];
        uint8_t bytes[14];
    };
    // MtFile::open after a claim: `cmp ebp,0x11; je; cmp ebp,0x12; jne fail` becomes
    // `cmp ebp,0x13; jae fail; push 0x12; pop ebp; nop; nop`: write modes still fail, 0x11 reads as 0x12.
    constexpr Site kClaimMode = {"MtFile::open: a claimed mode-0x11 open becomes 0x12", 0x67EC2B, 14,
                                 {0x83, 0xFD, 0x11, 0x74, 0x09, 0x83, 0xFD, 0x12, 0x0F, 0x85, 0x94, 0x01, 0x00, 0x00},
                                 {0x83, 0xFD, 0x13, 0x0F, 0x83, 0x99, 0x01, 0x00, 0x00, 0x6A, 0x12, 0x5D, 0x90, 0x90}};
    // MtFile::seek after the seek callback: `add esp,0xC` becomes `mov [esi+0x10],eax` (the new
    // position); the callback is __stdcall, so it pops its own arguments.
    constexpr Site kSeekPos = {"MtFile::seek: store the hooked position", 0x67F653, 3, {0x83, 0xC4, 0x0C}, {0x89, 0x46, 0x10}};

    CRITICAL_SECTION s_openLock;
    std::vector<std::unique_ptr<biorand::ZipModFile>> s_open;

    // The open file of a handle, or null. Only its user calls with it, so the file stays valid
    // after the lock is released (until that user closes it).
    biorand::ZipModFile* FindOpen(int h)
    {
        EnterCriticalSection(&s_openLock);
        biorand::ZipModFile* file =
            h >= 0 && static_cast<size_t>(h) < s_open.size() ? s_open[static_cast<size_t>(h)].get() : nullptr;
        LeaveCriticalSection(&s_openLock);
        return file;
    }

    // The path in a mod of a path MtFile is given, if a zip mod serves it.
    bool ClaimedPath(const char* path, wchar_t (&wpath)[MAX_PATH * 2], wchar_t (&modRel)[MAX_PATH * 2])
    {
        uint32_t size;
        return ToWide(path, wpath) && ModPath(wpath, modRel) && biorand::FindZipModFile(modRel, &size, nullptr, nullptr);
    }

    // Claim: true for the paths open will serve (a zip mod has them). The raw path, any mode.
    bool __cdecl Fs_Claim(const char* path)
    {
        wchar_t wpath[MAX_PATH * 2], modRel[MAX_PATH * 2];
        return ClaimedPath(path, wpath, modRel);
    }

    // Open: always returns a handle. A file that can't be read (logged) is served empty, so the game
    // sees a failed load rather than the engine's half-hooked state that -1 would give.
    int __cdecl Fs_Open(const char* path)
    {
        wchar_t wpath[MAX_PATH * 2] = L"(?)", modRel[MAX_PATH * 2];
        std::unique_ptr<biorand::ZipModFile> file(new (std::nothrow) biorand::ZipModFile);
        if (file == nullptr)
            return -1;
        bool ok = false;
        try
        {
            ok = ClaimedPath(path, wpath, modRel) && biorand::OpenZipModFile(modRel, *file);
        }
        catch (const std::bad_alloc&)
        {
        }
        if (ok)
        {
            biorand::LogW(L"zip %s <- %s (%s, %lu bytes)", wpath, file->mod, file->inflated ? L"inflated" : L"stored",
                          static_cast<unsigned long>(file->size));
            LogRoomArc(wpath);
        }
        else
        {
            biorand::LogW(L"zip %s: error: could not be read; the game gets an empty file", wpath);
            *file = biorand::ZipModFile{};
        }
        EnterCriticalSection(&s_openLock);
        size_t h = 0;
        while (h < s_open.size() && s_open[h] != nullptr)
            h++;
        try
        {
            if (h == s_open.size())
                s_open.emplace_back();
            s_open[h] = std::move(file);
        }
        catch (const std::bad_alloc&)
        {
            h = static_cast<size_t>(-1);
        }
        LeaveCriticalSection(&s_openLock);
        return static_cast<int>(h);
    }

    uint32_t __cdecl Fs_Size(int h)
    {
        biorand::ZipModFile* file = FindOpen(h);
        return file != nullptr ? file->size : 0;
    }

    uint32_t __cdecl Fs_Read(int h, void* buffer, uint32_t size)
    {
        biorand::ZipModFile* file = FindOpen(h);
        if (file == nullptr)
            return 0;
        uint32_t read = biorand::ReadZipModFile(*file, buffer, size);
        if (read != size && file->pos < file->size)
            biorand::Log("zip: error: read of %u bytes at %u failed (error %lu)", size, file->pos, GetLastError());
        return read;
    }

    // MtFile's origins: 1 set, 2 current (clamped to the size), 3 from the end (size - offset,
    // clamped to 0), as its own mode-0x12 code does. Returns the new position.
    uint32_t __stdcall Fs_Seek(int h, int32_t offset, int origin)
    {
        biorand::ZipModFile* file = FindOpen(h);
        if (file == nullptr)
            return 0;
        auto u = static_cast<uint32_t>(offset);
        switch (origin)
        {
        case 1: file->pos = u; break;
        case 2:
            file->pos += u;
            if (file->pos > file->size)
                file->pos = file->size;
            break;
        case 3: file->pos = file->size > u ? file->size - u : 0; break;
        default: return 0;
        }
        return file->pos;
    }

    void __cdecl Fs_Close(int h)
    {
        std::unique_ptr<biorand::ZipModFile> file;
        EnterCriticalSection(&s_openLock);
        if (h >= 0 && static_cast<size_t>(h) < s_open.size())
            file = std::move(s_open[static_cast<size_t>(h)]);
        LeaveCriticalSection(&s_openLock);
    }

    // The engine's async read: done at once, so wait has nothing to wait for. MtFile moves its
    // position on by the size it asked for.
    void __cdecl Fs_ReadAsync(int h, void* buffer, uint32_t size)
    {
        Fs_Read(h, buffer, size);
    }

    int __cdecl Fs_Wait(int)
    {
        return 0;
    }

    bool CheckSite(const Site& site)
    {
        if (std::memcmp(reinterpret_cast<const void*>(site.address), site.expect, site.length) == 0)
            return true;
        char found[3 * 14 + 1] = {};
        auto p = reinterpret_cast<const uint8_t*>(site.address);
        for (int i = 0; i < site.length; i++)
            std::snprintf(found + i * 3, 4, "%02X ", p[i]);
        biorand::Log("zip: error: unexpected code at 0x%08X (%s): %s", static_cast<unsigned>(site.address), site.name, found);
        return false;
    }
}

namespace biorand
{
    void InstallFileHooks(HMODULE exe)
    {
        InitializeCriticalSection(&s_findLock);
        InitializeCriticalSection(&s_openLock);
        s_nativeDirOk = FormatPath(s_nativeDir, L"%s\\nativePC\\", GameDir());
        s_nativeDirLen = wcslen(s_nativeDir);
        InitMods();

        Hook(exe, "CreateFileW", &Hook_CreateFileW, s_realCreateFileW);
        Hook(exe, "CreateFileA", &Hook_CreateFileA, s_realCreateFileA);
        Hook(exe, "GetFileAttributesA", &Hook_GetFileAttributesA, s_realGetFileAttributesA);
        Hook(exe, "FindFirstFileA", &Hook_FindFirstFileA, s_realFindFirstFileA);
        Hook(exe, "FindNextFileA", &Hook_FindNextFileA, s_realFindNextFileA);
        Hook(exe, "FindClose", &Hook_FindClose, s_realFindClose);
    }

    void InstallZipFileSystem()
    {
        if (!HaveZipMods())
            return;
        auto table = reinterpret_cast<void**>(kFsTable);
        bool ok = true;
        for (int i = 0; i < kFsSlots; i++)
        {
            if (table[i] == nullptr)
                continue;
            Log("zip: error: the file system hook at 0x%08X is in use (slot %d = 0x%08X)", static_cast<unsigned>(kFsTable), i,
                static_cast<unsigned>(reinterpret_cast<uintptr_t>(table[i])));
            ok = false;
        }
        ok = CheckSite(kClaimMode) && ok;
        ok = CheckSite(kSeekPos) && ok;
        ok = InitGameZlib() && ok;
        bool imported = s_realGetFileAttributesA != nullptr && s_realFindFirstFileA != nullptr &&
                        s_realFindNextFileA != nullptr && s_realFindClose != nullptr;
        if (!imported)
            Log("zip: error: the existence checks can't be answered (an import hook is missing)");
        if (!ok || !imported)
        {
            Log("zip: error: zip mods are not loaded");
            return;
        }
        if (!WriteMemory(reinterpret_cast<void*>(kClaimMode.address), kClaimMode.bytes, kClaimMode.length) ||
            !WriteMemory(reinterpret_cast<void*>(kSeekPos.address), kSeekPos.bytes, kSeekPos.length))
        {
            WriteMemory(reinterpret_cast<void*>(kClaimMode.address), kClaimMode.expect, kClaimMode.length);
            WriteMemory(reinterpret_cast<void*>(kSeekPos.address), kSeekPos.expect, kSeekPos.length);
            Log("zip: error: could not patch MtFile (error %lu); zip mods are not loaded", GetLastError());
            return;
        }
        // claim goes in last: MtFile only looks at the others once it claims a path.
        void* const slots[kFsSlots] = {nullptr,
                                       reinterpret_cast<void*>(&Fs_Open),
                                       reinterpret_cast<void*>(&Fs_Size),
                                       reinterpret_cast<void*>(&Fs_Read),
                                       reinterpret_cast<void*>(&Fs_Seek),
                                       reinterpret_cast<void*>(&Fs_Close),
                                       reinterpret_cast<void*>(&Fs_ReadAsync),
                                       reinterpret_cast<void*>(&Fs_Wait)};
        for (int i = 1; i < kFsSlots; i++)
            table[i] = slots[i];
        table[0] = reinterpret_cast<void*>(&Fs_Claim);
        EnableZipMods();
        s_zipServed = true;
        Log("zip: zip mods are served in place through MtFile's file system hook (0x%08X; patched 0x%08X, 0x%08X)",
            static_cast<unsigned>(kFsTable), static_cast<unsigned>(kClaimMode.address), static_cast<unsigned>(kSeekPos.address));
    }
}
