// config.ini written when the Options menu closes (Options Menu wiki page, "config.ini when the Options close").
//
// The game keeps Video (resolution, ...) and Controls (key and pad bindings) as sApp items, which it writes to
// config.ini only when its game thread starts and when it closes cleanly (sApp::run, after WM_QUIT): a change was lost
// when the game was killed or crashed. The Options' other settings go to data0.bin when the menu closes. Now, when an
// Options menu closes (from the title, the status screen or the pause menu), the items are compared with what
// config.ini holds as far as we know, and written by the game's own writer (sApp::saveItem) if any changed, so the
// file's format stays the same.
//
//  * uOptionManager::move (vtable 0xCDFDA8 + 0x20) is hooked: after the game's move, mState tells whether the menu
//    closed (configsave_logic.h). It runs on a job thread (move line 22), so it only reports the close.
//  * The game thread does the rest: the call of sMain::move at the start of sGameMain::move (0x67CD09, every frame,
//    on the title and in game) is redirected; after the frame's moves, the first frame snapshots the items (what the
//    game wrote just before its frame loop), and a frame after a close compares and writes.
//  * Alt+Enter (display.cpp) asks for the same compare and write once its full screen change is applied
//    (RequestConfigWrite), so config.ini's FullScreen follows it.
//  * The exit write runs on the main thread while the game thread may still run, and then deletes the items: the call
//    at 0x755A6C is redirected to take our lock and mark the exit first, so our write never overlaps it and never runs
//    after it.
//  * Debug only (enhanced-debug.ini config_ini=<path>): the game's config.ini reads and writes (and the [ENHANCED]
//    ones) go to that file instead, so a test instance doesn't change the player's settings.

#include "configsave_logic.h"
#include "hook.h"
#include "loader.h"
#include "log.h"

#include "game/gui/option/uOptionManager.h"
#include "mt/MtRegistry.h"
#include "mt/sApp.h"
#include "mt/sMain.h"

#include <windows.h>
#include <shlobj.h>

#include <cstring>
#include <string>
#include <vector>

using game::gui::uOptionManager;
using mt::MtRegistry;
using mt::sApp;
using mt::sMain;

namespace
{
    using namespace enhanced;
    using namespace enhanced::configsave;

    constexpr uintptr_t kManagerMoveSlot = 0xCDFDC8; // uOptionManager vtable 0xCDFDA8 + 0x20
    constexpr uintptr_t kManagerMove = 0x5CB5A0;     // uOptionManager::move, what the slot holds
    constexpr uintptr_t kMainMoveSite = 0x67CD09;    // sGameMain::move: call sMain::move
    constexpr uintptr_t kMainMove = 0x759C70;        // sMain::move
    constexpr uintptr_t kExitWriteSite = 0x755A6C;   // sApp::run: call sApp::saveItem after the message loop
    constexpr uintptr_t kSaveItem = 0x756A40;        // sApp::saveItem

    CRITICAL_SECTION s_lock;
    bool s_exiting;                     // under s_lock: the game's exit write ran (or runs); the items are going away
    bool s_haveBaseline;                // under s_lock
    std::vector<ItemValue> s_baseline;  // under s_lock: what config.ini holds as far as we know
    SRWLOCK s_watchLock = SRWLOCK_INIT; // the managers' moves may run on several job threads
    OptionsWatch s_watch;               // under s_watchLock: the open manager
    volatile LONG s_closed;             // an Options menu closed (or RequestConfigWrite); the game thread takes it
    const char* volatile s_why = "Options closed"; // for the log

    // The items as saveItem writes them (the getter it uses for each type).
    std::vector<ItemValue> Snapshot(const sApp* app)
    {
        std::vector<ItemValue> values;
        uint32_t n = app->mItemNum < 256 ? app->mItemNum : 256;
        values.reserve(n);
        for (uint32_t i = 0; i < n; i++)
        {
            const sApp::Item* item = app->mpItem[i];
            ItemValue v;
            if (item != nullptr && (item->mSection & 0xFF) != 0)
            {
                v.type = item->mType;
                switch (item->mType)
                {
                case sApp::Item::kEnum:
                case sApp::Item::kFlags:
                case sApp::Item::kInt:
                    v.bits = static_cast<uint32_t>(item->mProperty.getS32());
                    break;
                case sApp::Item::kReal:
                {
                    double d = item->mProperty.getF64();
                    std::memcpy(&v.bits, &d, sizeof(v.bits));
                    break;
                }
                case sApp::Item::kBool:
                    v.bits = item->mProperty.getBool() ? 1 : 0;
                    break;
                default:
                    break;
                }
            }
            values.push_back(v);
        }
        return values;
    }

    double Milliseconds(const LARGE_INTEGER& from)
    {
        LARGE_INTEGER now, freq;
        QueryPerformanceCounter(&now);
        QueryPerformanceFrequency(&freq);
        return static_cast<double>(now.QuadPart - from.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart);
    }

    // Job thread (move line 22).
    void __fastcall Hook_ManagerMove(uOptionManager* manager)
    {
        manager->move();
        AcquireSRWLockExclusive(&s_watchLock);
        OptionsEvent event = StepOptionsWatch(s_watch, manager, manager->mState);
        ReleaseSRWLockExclusive(&s_watchLock);
        if (event == OptionsEvent::Closed)
        {
            s_why = "Options closed";
            InterlockedExchange(&s_closed, 1);
            if (manager->mState == kManagerQuitToTitle)
                NotePlayerQuit(); // the in-game Options' Quit Game (the title comes next)
        }
    }

    // Game thread, every frame (title and in game), after the units' moves.
    void __fastcall Hook_MainMove(sMain* main)
    {
        PadSettingsBeforeFrame();
        main->move();
        // Before the snapshot: a Controls page that just closed has its keyboard type in sGamePad either way.
        PadSettingsFrame();

        if (s_closed == 0 && s_haveBaseline)
            return; // every other frame (s_haveBaseline only goes from false to true)
        sApp* app = sApp::mpInstance;
        if (app == nullptr)
            return;
        // Never wait: the only other holder is the exit write, which writes every item itself and ends our writes.
        if (!TryEnterCriticalSection(&s_lock))
            return;
        bool closed = InterlockedExchange(&s_closed, 0) != 0;
        switch (NextAction(closed, s_haveBaseline, s_exiting))
        {
        case Action::None:
            break;
        case Action::TakeBaseline:
            s_baseline = Snapshot(app);
            s_haveBaseline = true;
            break;
        case Action::Compare:
        {
            std::vector<ItemValue> now = Snapshot(app);
            size_t changed = s_haveBaseline ? CountChanged(s_baseline, now) : now.size();
            if (changed == 0)
            {
                Log("config: %s, config.ini settings unchanged", s_why);
                break;
            }
            LARGE_INTEGER start;
            QueryPerformanceCounter(&start);
            app->saveItem();
            s_baseline = std::move(now);
            s_haveBaseline = true;
            Log("config: %s, %zu config.ini setting(s) changed: written (%.1f ms)", s_why, changed,
                Milliseconds(start));
            break;
        }
        }
        LeaveCriticalSection(&s_lock);
    }

    // sApp::run's exit write (main thread). Waits for a write of ours, then none starts again.
    void __fastcall Hook_ExitWrite(sApp* app)
    {
        EnterCriticalSection(&s_lock);
        s_exiting = true;
        app->saveItem();
        LeaveCriticalSection(&s_lock);
    }

    // Debug only: config_ini=<path>.
    std::string s_redirectA;
    std::wstring s_redirectW;

    using GetPrivateProfileStringAFn = DWORD(WINAPI*)(LPCSTR, LPCSTR, LPCSTR, LPSTR, DWORD, LPCSTR);
    using WritePrivateProfileStringAFn = BOOL(WINAPI*)(LPCSTR, LPCSTR, LPCSTR, LPCSTR);
    GetPrivateProfileStringAFn s_realGetProfile;
    WritePrivateProfileStringAFn s_realWriteProfile;

    LPCSTR Redirect(LPCSTR file)
    {
        if (file != nullptr && _stricmp(file, &MtRegistry::mConfigPath) == 0)
            return s_redirectA.c_str();
        return file;
    }

    DWORD WINAPI Hook_GetPrivateProfileStringA(LPCSTR section, LPCSTR key, LPCSTR def, LPSTR out, DWORD size,
                                               LPCSTR file)
    {
        return s_realGetProfile(section, key, def, out, size, Redirect(file));
    }

    BOOL WINAPI Hook_WritePrivateProfileStringA(LPCSTR section, LPCSTR key, LPCSTR value, LPCSTR file)
    {
        return s_realWriteProfile(section, key, value, Redirect(file));
    }

    void InstallRedirect()
    {
        std::string path;
        if (!DebugConfigIni(path) || path.empty())
            return;
        // A relative path would go to %WINDIR% (the profile APIs' rule): make it absolute from the working directory.
        char full[MAX_PATH];
        DWORD len = GetFullPathNameA(path.c_str(), MAX_PATH, full, nullptr);
        if (len == 0 || len >= MAX_PATH)
        {
            Log("debug: config_ini=%s: not a usable path; config.ini is not redirected", path.c_str());
            return;
        }
        path = full;
        HMODULE exe = GetModuleHandleW(nullptr);
        s_redirectA = path;
        s_realGetProfile = reinterpret_cast<GetPrivateProfileStringAFn>(HookImport(
            exe, "kernel32.dll", "GetPrivateProfileStringA", reinterpret_cast<void*>(&Hook_GetPrivateProfileStringA)));
        s_realWriteProfile = reinterpret_cast<WritePrivateProfileStringAFn>(
            HookImport(exe, "kernel32.dll", "WritePrivateProfileStringA",
                       reinterpret_cast<void*>(&Hook_WritePrivateProfileStringA)));
        if (s_realGetProfile == nullptr || s_realWriteProfile == nullptr)
        {
            Log("debug: config_ini: hooks FAILED; config.ini is not redirected");
            return;
        }
        int n = MultiByteToWideChar(CP_ACP, 0, path.c_str(), -1, nullptr, 0);
        if (n > 0)
        {
            s_redirectW.resize(static_cast<size_t>(n));
            MultiByteToWideChar(CP_ACP, 0, path.c_str(), -1, s_redirectW.data(), n);
            s_redirectW.resize(static_cast<size_t>(n - 1));
        }
        Log("debug: config_ini=%s (the game's config.ini and [ENHANCED] go there)", path.c_str());
    }
}

namespace enhanced
{
    void RequestConfigWrite(const char* why)
    {
        s_why = why;
        InterlockedExchange(&s_closed, 1);
    }

    bool GameConfigPath(wchar_t (&path)[MAX_PATH * 2])
    {
        if (!s_redirectW.empty())
            return wcscpy_s(path, s_redirectW.c_str()) == 0;
        wchar_t appData[MAX_PATH];
        if (FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, appData)))
            return false;
        return FormatPath(path, L"%s\\CAPCOM\\RESIDENT EVIL 0 HD REMASTER\\config.ini", appData);
    }

    void InstallConfigSave()
    {
        InitializeCriticalSection(&s_lock);
        InstallRedirect();

        if (!SlotHolds(kManagerMoveSlot, kManagerMove) || !BranchGoesTo(kMainMoveSite, kCallRel32, kMainMove) ||
            !BranchGoesTo(kExitWriteSite, kCallRel32, kSaveItem))
        {
            Log("config: not installed (the Options manager's move, the frame or the exit write isn't as expected); "
                "config.ini is written at a clean exit only");
            return;
        }
        // The exit write first: once the others are in, a write of ours may run.
        if (!RedirectBranch(kExitWriteSite, kCallRel32, kSaveItem, CodeAddress(&Hook_ExitWrite)))
        {
            Log("config: not installed (exit write)");
            return;
        }
        if (!RedirectBranch(kMainMoveSite, kCallRel32, kMainMove, CodeAddress(&Hook_MainMove)))
        {
            RedirectBranch(kExitWriteSite, kCallRel32, CodeAddress(&Hook_ExitWrite), kSaveItem);
            Log("config: not installed (frame)");
            return;
        }
        if (!RedirectSlot(kManagerMoveSlot, kManagerMove, CodeAddress(&Hook_ManagerMove)))
        {
            RedirectBranch(kMainMoveSite, kCallRel32, CodeAddress(&Hook_MainMove), kMainMove);
            RedirectBranch(kExitWriteSite, kCallRel32, CodeAddress(&Hook_ExitWrite), kSaveItem);
            Log("config: not installed (Options manager move)");
            return;
        }
        Log("config: config.ini is written when the Options close, if a setting changed");
        InstallPadSettings(); // needs the frame above
    }
}
