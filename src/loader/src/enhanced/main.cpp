// Resident Evil 0: Enhanced, a mod loader and enhancements for Resident Evil 0 HD
// (re0hd.exe, MasterRelease Jan 28 2025).
//
// The game imports dinput8.dll, so Windows loads this proxy before the game starts.
// re0hd.exe is wrapped in SteamStub: its .text section is encrypted until the stub
// has run. Import table hooks are safe to install from DllMain because the import
// table is not encrypted. Anything that reads or patches game code waits for the
// game's first call to GetSystemTimeAsFileTime, which the CRT makes right at the
// original entry point (__security_init_cookie), after .text has been decrypted.

#include "deathreload.h"
#include "hook.h"
#include "loader.h"
#include "log.h"
#include "coop/coop.h"
#include "version.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <exception>
#include <string>
#include <vector>

namespace
{
    constexpr char kExpectedBuild[] = "MasterRelease Jan 28 2025";

    wchar_t s_gameDir[MAX_PATH];
    HMODULE s_exe;
    bool s_enabled;
    char s_build[64] = "unknown";
    CRITICAL_SECTION s_deferredLock;
    bool s_deferredStarted;
    bool s_loggedWaitingForDecrypt;
    volatile LONG s_deferredDone;

    using GetSystemTimeAsFileTimeFn = void(WINAPI*)(LPFILETIME);
    GetSystemTimeAsFileTimeFn s_realGetSystemTimeAsFileTime;
    using SteamApiShutdownFn = void(__cdecl*)();
    SteamApiShutdownFn s_realSteamApiShutdown;

    const BYTE* FindBytes(const BYTE* begin, const BYTE* end, const char* needle, size_t len)
    {
        for (auto p = begin; p + len <= end; p++)
            if (*p == static_cast<BYTE>(needle[0]) && std::memcmp(p, needle, len) == 0)
                return p;
        return nullptr;
    }

    // Looks for the build string ("MasterRelease <date> <time>") in the exe's
    // non-executable sections (.text may still be encrypted) and checks the date.
    bool CheckBuild(HMODULE exe)
    {
        auto base = reinterpret_cast<const BYTE*>(exe);
        auto nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
        auto section = IMAGE_FIRST_SECTION(nt);
        for (WORD i = 0; i < nt->FileHeader.NumberOfSections; i++, section++)
        {
            if (section->Characteristics & IMAGE_SCN_MEM_EXECUTE)
                continue;
            auto begin = base + section->VirtualAddress;
            auto end = begin + section->Misc.VirtualSize;
            constexpr char prefix[] = "MasterRelease ";
            for (auto p = begin; (p = FindBytes(p, end, prefix, sizeof(prefix) - 1)) != nullptr; p++)
            {
                size_t n = 0;
                while (n < sizeof(s_build) - 1 && p + n < end && p[n] >= 0x20 && p[n] < 0x7F)
                    n++;
                if (n < sizeof(prefix) + 10)
                    continue;
                std::memcpy(s_build, p, n);
                s_build[n] = '\0';
                return std::strncmp(s_build, kExpectedBuild, sizeof(kExpectedBuild) - 1) == 0;
            }
        }
        return false;
    }

    void LogBytes(const char* what, uintptr_t address, size_t count)
    {
        char hex[3 * 16 + 1] = {};
        auto p = reinterpret_cast<const BYTE*>(address);
        for (size_t i = 0; i < count && i < 16; i++)
            sprintf_s(hex + i * 3, 4, "%02X ", p[i]);
        enhanced::Log("%s at 0x%08X: %s", what, static_cast<unsigned>(address), hex);
    }

    bool HasAsiExtension(const wchar_t* name)
    {
        size_t len = std::wcslen(name);
        return len > 4 && _wcsicmp(name + len - 4, L".asi") == 0;
    }

    // Loads <game>\*.asi in name order (FindFirstFile's order depends on the file system).
    void LoadAsiFiles()
    {
        wchar_t pattern[MAX_PATH * 2];
        if (!enhanced::FormatPath(pattern, L"%s\\*.asi", s_gameDir))
            return;
        std::vector<std::wstring> names;
        WIN32_FIND_DATAW fd;
        HANDLE find = FindFirstFileW(pattern, &fd);
        if (find == INVALID_HANDLE_VALUE)
            return;
        do
        {
            // *.asi also matches through 8.3 short names (e.g. x.asix), so check the long name.
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && HasAsiExtension(fd.cFileName))
                names.emplace_back(fd.cFileName);
        } while (FindNextFileW(find, &fd));
        FindClose(find);

        std::sort(names.begin(), names.end(),
                  [](const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
        for (const auto& name : names)
        {
            wchar_t path[MAX_PATH * 2];
            if (!enhanced::FormatPath(path, L"%s\\%s", s_gameDir, name.c_str()))
            {
                enhanced::LogW(L"error: plugin path too long: %s", name.c_str());
                continue;
            }
            HMODULE mod = LoadLibraryW(path);
            if (mod != nullptr)
                enhanced::LogW(L"loaded plugin %s", name.c_str());
            else
                enhanced::LogW(L"error: could not load plugin %s (%lu)", name.c_str(), GetLastError());
        }
    }

    // One step of the deferred init. An exception (out of memory) must not unwind into the game's
    // GetSystemTimeAsFileTime call with s_deferredLock held: it is logged and the next step runs.
    template <typename F>
    bool RunStep(const char* name, F step)
    {
        try
        {
            step();
            return true;
        }
        catch (const std::exception& e)
        {
            enhanced::Log("deferred init: error: %s failed (%s)", name, e.what());
        }
        catch (...)
        {
            enhanced::Log("deferred init: error: %s failed", name);
        }
        return false;
    }

    void WINAPI Hook_GetSystemTimeAsFileTime(LPFILETIME ft)
    {
        enhanced::RunDeferredInit();
        s_realGetSystemTimeAsFileTime(ft);
    }

    // M19: the game shuts Steam down as it closes (the window's X, Alt+F4, Exit). Co-op stops first: its
    // network thread called the Steam client's interfaces after this and crashed every close of a co-op
    // game (an access violation at address 0, WER BEX).
    void __cdecl Hook_SteamAPI_Shutdown()
    {
        enhanced::coop::OnGameExit("the game is closing (SteamAPI_Shutdown)");
        if (s_realSteamApiShutdown != nullptr)
            s_realSteamApiShutdown();
        enhanced::Log("shutdown: Steam shut down; the game exits");
    }
}

namespace enhanced
{
    const wchar_t* GameDir()
    {
        return s_gameDir;
    }

    void RunDeferredInit()
    {
        if (InterlockedCompareExchange(&s_deferredDone, 0, 0) != 0)
            return;

        EnterCriticalSection(&s_deferredLock);
        if (s_deferredDone != 0 || s_deferredStarted)
        {
            LeaveCriticalSection(&s_deferredLock);
            return;
        }

        if (!s_enabled)
        {
            s_deferredStarted = true;
            wchar_t msg[512];
            swprintf_s(msg,
                       L"Resident Evil 0: Enhanced does not support this version of the game.\n\n"
                       L"Expected: %hs\nFound: %hs\n\nMods and enhancements are disabled.",
                       kExpectedBuild, s_build);
            MessageBoxW(nullptr, msg, L"Resident Evil 0: Enhanced", MB_OK | MB_ICONWARNING);
            InterlockedExchange(&s_deferredDone, 1);
            LeaveCriticalSection(&s_deferredLock);
            return;
        }

        if (IsExeTextEncrypted(s_exe))
        {
            if (!s_loggedWaitingForDecrypt)
            {
                s_loggedWaitingForDecrypt = true;
                Log("deferred init: .text still encrypted; waiting for unpack");
            }
            LeaveCriticalSection(&s_deferredLock);
            return;
        }

        s_deferredStarted = true;
        Log("deferred init (game code running)");
        // Sanity check that .text is decrypted before reading fixed addresses (0x00C48248, 0x00610C60).
        if (IsExeTextDecrypted(s_exe))
        {
            LogBytes("entry point", 0xC48248, 8);
            LogBytes("moveRoom", 0x610C60, 8);
            // First: the zip mods' files (mod.ini, patches.dat, game files) are read through it.
            if (!RunStep("zip mods", [] { InstallZipFileSystem(); }))
                RunStep("dropping zip mods", [] { DropZipMods("their setup failed"); });
        }
        else
        {
            Log("warning: unexpected base (0x%08X) or encrypted/invalid OEP at 0x00C48248",
                static_cast<unsigned>(reinterpret_cast<uintptr_t>(s_exe)));
            RunStep("dropping zip mods", [] { DropZipMods("the game's code is not as expected"); });
        }
        RunStep("dpi", [] { InstallDpiAwareness(); }); // before WinMain makes the window
        RunStep("mod.ini", [] { LoadModSettings(); });
        RunStep("patches.dat", [] { ApplyMemoryPatches(s_exe); });
        RunStep("room hooks", [] { InstallRoomHooks(); });
        RunStep("co-op game hooks", [] { coop::InstallGameHooks(); });
        RunStep("config save", [] { InstallConfigSave(); });
        RunStep("saved options", [] { InstallSavedOptionsWatch(); });
        RunStep("options menu", [] { InstallOptionsMenu(); });
        RunStep("display", [] { InstallDisplay(); }); // before WinMain makes the window and the device
        RunStep("door skip", [] { InstallDoorSkip(); });
        RunStep("title", [] { InstallTitleHooks(); });
        RunStep("pause menu", [] { InstallPauseMenu(); });
        RunStep("death reload", [] { InstallDeathReload(); });
        RunStep("audio", [] { InstallAudioFollow(); });
        RunStep("*.asi plugins", [] { LoadAsiFiles(); });
        RunStep("item box", [] { InstallItemBox(); });
        RunStep("co-op network", [] {
            coop::SetExeBuild(s_build);
            coop::StartNetwork(s_build); // a session from the command line
            coop::InvitesInit(); // #176: Steam invites (single-player until someone joins)
        });
        InterlockedExchange(&s_deferredDone, 1);
        LeaveCriticalSection(&s_deferredLock);
    }
}

static void Init(HMODULE self)
{
    InitializeCriticalSection(&s_deferredLock);
    s_exe = GetModuleHandleW(nullptr);
    GetModuleFileNameW(nullptr, s_gameDir, MAX_PATH);
    if (auto slash = wcsrchr(s_gameDir, L'\\'))
        *slash = L'\0';

    enhanced::LogOpen(s_gameDir);
    enhanced::Log("Resident Evil 0: Enhanced " ENHANCED_VERSION " (commit " ENHANCED_COMMIT ", built " __DATE__ " " __TIME__ ")");
    wchar_t selfPath[MAX_PATH];
    GetModuleFileNameW(self, selfPath, MAX_PATH);
    enhanced::LogW(L"loader: %s", selfPath);
    enhanced::LogW(L"game folder: %s", s_gameDir);

    s_enabled = CheckBuild(s_exe);
    enhanced::Log("exe build: %s (%s)", s_build, s_enabled ? "supported" : "NOT SUPPORTED, loader disabled");

    s_realGetSystemTimeAsFileTime = reinterpret_cast<GetSystemTimeAsFileTimeFn>(
        enhanced::HookImport(s_exe, "kernel32.dll", "GetSystemTimeAsFileTime",
                            reinterpret_cast<void*>(&Hook_GetSystemTimeAsFileTime)));
    if (s_realGetSystemTimeAsFileTime == nullptr)
        enhanced::Log("warning: could not hook GetSystemTimeAsFileTime; deferred init runs at CreateFileA / DirectInput8Create");

    if (s_enabled)
    {
        enhanced::InstallFileHooks(s_exe);
        s_realSteamApiShutdown = reinterpret_cast<SteamApiShutdownFn>(enhanced::HookImport(
            s_exe, "steam_api.dll", "SteamAPI_Shutdown", reinterpret_cast<void*>(&Hook_SteamAPI_Shutdown)));
        enhanced::Log("hook SteamAPI_Shutdown: %s", s_realSteamApiShutdown != nullptr ? "ok" : "not imported");
    }

    // Co-op: Steam invites, a session from the command line (--host / --join), and the test switches
    // in enhanced-debug.ini's [coop] section. Several game processes may run on one PC with either of
    // the last two; the network starts in the deferred init.
    if (s_enabled)
    {
        std::string coopArgs;
        std::vector<std::string> coopArgWarnings;
        const wchar_t* cmd = GetCommandLineW();
        int n = cmd != nullptr ? WideCharToMultiByte(CP_UTF8, 0, cmd, -1, nullptr, 0, nullptr, nullptr) : 0;
        if (n > 1)
        {
            std::string utf8(static_cast<size_t>(n), '\0');
            WideCharToMultiByte(CP_UTF8, 0, cmd, -1, utf8.data(), n, nullptr, nullptr);
            utf8.resize(static_cast<size_t>(n - 1));
            auto args = enhanced::coop::SplitCommandLine(utf8);
            coopArgs = enhanced::coop::CoopArgsToSettings(args, &coopArgWarnings);
            enhanced::coop::InvitesSetCommandLine(args); // +connect_lobby <id> (#176)
        }
        wchar_t debugIni[MAX_PATH * 2];
        bool haveDebugIni = enhanced::DebugIniPath(debugIni);
        if (enhanced::coop::LoadConfig(haveDebugIni ? debugIni : nullptr, coopArgs, coopArgWarnings))
        {
            enhanced::coop::InstallInstanceHooks(s_exe);
            enhanced::coop::InstallSaveRedirect(s_exe);
        }
    }}

// extern "C": MinGW otherwise links its own empty DllMain instead.
extern "C" BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(inst);
        Init(inst);
    }
    else if (reason == DLL_PROCESS_DETACH)
    {
        // Only tear down the pipe worker thread when the DLL is explicitly unloaded; during
        // process termination OS threads are already killed and Wait/EnterCriticalSection could deadlock.
        if (reserved == nullptr)
            enhanced::ShutdownBotChannel();
        enhanced::Log("unloading");
        enhanced::LogClose();
    }
    return TRUE;
}
