// RE1HD (bhd.exe, Steam) test helper for the item box comparisons (biorand/re0#160). Not part of the
// randomizer. The gbe_fork loader injects it (DllsToInjectFolder), so nothing is added to the game
// folder. It waits until SteamStub has decrypted the code, then hooks the sub screen's update to
// learn the sub screen object and log its state, and applies "pokes" from re1hd-helper.ini on hotkeys.
//
//   re1hd-helper.ini (next to the DLL):
//     type=5              the sub screen opens as type 5, the item box screen: start a new game and
//                         press the inventory key (N) to see RE1HD's item box anywhere
//     F7=60a8:3 60ac:5    on F7, set these fields (hex offsets, decimal values); any of F5-F9
//
// The ini is read again on each hotkey. The log is %TEMP%\re1hd-helper.log. See the wiki's Item Box
// Screen page for the sub screen's fields.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../../src/loader/src/enhanced/x86emit.h"

using namespace enhanced::x86;

namespace
{
    // bhd.exe, Steam build of 17 Oct 2026 (sections as in the file; .text decrypted by SteamStub).
    constexpr uintptr_t kSubScrUpdate = 0x548DF0; // void __thiscall(sub screen*): the per-frame update (switch on +0x60A4)
    constexpr uint8_t kSubScrUpdateCode[6] = {0x81, 0xEC, 0x08, 0x01, 0x00, 0x00};

    struct Poke
    {
        uint32_t offset;
        uint32_t value;
    };

    HMODULE s_self;
    FILE* s_log;
    CRITICAL_SECTION s_lock;
    void* volatile s_subScr;
    std::vector<Poke> s_pending;
    std::vector<Poke> s_hotkeys[5]; // F5..F9
    uint32_t s_last[8];
    bool s_dump;
    // type=N in the ini: a sub screen that is opening (+0x60A4 == 0) gets +0x60A0 = N.
    volatile int s_openType = -1;

    void Log(const char* format, ...)
    {
        if (s_log == nullptr)
            return;
        SYSTEMTIME t;
        GetLocalTime(&t);
        fprintf(s_log, "[%02d:%02d:%02d.%03d] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
        va_list args;
        va_start(args, format);
        vfprintf(s_log, format, args);
        va_end(args);
        fputc('\n', s_log);
        fflush(s_log);
    }

    constexpr uint32_t kFields[] = {0x60a0, 0x60a4, 0x60a8, 0x60ac, 0x60b4, 0x60bc, 0x629c, 0x62ac};

    void __cdecl OnSubScrUpdate(uint8_t* sub)
    {
        s_subScr = sub;
        if (s_openType >= 0 && *reinterpret_cast<uint32_t*>(sub + 0x60a4) == 0 &&
            *reinterpret_cast<uint32_t*>(sub + 0x60a0) != static_cast<uint32_t>(s_openType))
        {
            Log("open: type %u -> %d", *reinterpret_cast<uint32_t*>(sub + 0x60a0), s_openType);
            *reinterpret_cast<uint32_t*>(sub + 0x60a0) = static_cast<uint32_t>(s_openType);
        }
        EnterCriticalSection(&s_lock);
        for (const Poke& p : s_pending)
        {
            *reinterpret_cast<uint32_t*>(sub + p.offset) = p.value;
            Log("poke +0x%X = %u", p.offset, p.value);
        }
        s_pending.clear();
        bool dump = s_dump;
        s_dump = false;
        LeaveCriticalSection(&s_lock);

        bool changed = dump;
        uint32_t now[8];
        for (int i = 0; i < 8; i++)
        {
            now[i] = *reinterpret_cast<uint32_t*>(sub + kFields[i]);
            changed |= now[i] != s_last[i];
            s_last[i] = now[i];
        }
        if (changed)
        {
            char line[256];
            int n = std::snprintf(line, sizeof(line), "sub %p:", static_cast<void*>(sub));
            for (int i = 0; i < 8; i++)
                n += std::snprintf(line + n, sizeof(line) - n, " %X=%u", kFields[i], now[i]);
            Log("%s", line);
        }
    }

    bool InstallHook()
    {
        auto site = reinterpret_cast<uint8_t*>(kSubScrUpdate);
        auto code = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0x100, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        if (code == nullptr)
            return false;
        Emitter e(code, 0x100, reinterpret_cast<uintptr_t>(code));
        e.Pushad();
        e.Push(Ecx);
        e.Call(reinterpret_cast<uintptr_t>(&OnSubScrUpdate));
        e.AddEsp(4);
        e.Popad();
        e.Bytes(kSubScrUpdateCode, sizeof(kSubScrUpdateCode));
        e.Jmp(kSubScrUpdate + sizeof(kSubScrUpdateCode));
        if (e.Overflowed())
            return false;
        DWORD old;
        if (!VirtualProtect(site, 8, PAGE_EXECUTE_READWRITE, &old))
            return false;
        uint8_t jump[6];
        Emitter j(jump, sizeof(jump), kSubScrUpdate);
        j.Jmp(reinterpret_cast<uintptr_t>(code));
        j.Byte(0x90);
        std::memcpy(site, jump, sizeof(jump));
        VirtualProtect(site, 8, old, &old);
        FlushInstructionCache(GetCurrentProcess(), site, sizeof(jump));
        return true;
    }

    void LoadIni()
    {
        for (auto& k : s_hotkeys)
            k.clear();
        s_openType = -1;
        char path[MAX_PATH];
        GetModuleFileNameA(s_self, path, MAX_PATH);
        char* slash = std::strrchr(path, '\\');
        if (slash != nullptr)
            std::strcpy(slash + 1, "re1hd-helper.ini");
        FILE* f = std::fopen(path, "r");
        if (f == nullptr)
        {
            Log("no %s", path);
            return;
        }
        char line[512];
        while (std::fgets(line, sizeof(line), f) != nullptr)
        {
            int type;
            if (std::sscanf(line, "type=%d", &type) == 1)
            {
                s_openType = type;
                Log("type=%d", type);
                continue;
            }
            int key = 0;
            if (line[0] != 'F' || std::sscanf(line + 1, "%d=", &key) != 1 || key < 5 || key > 9)
                continue;
            const char* p = std::strchr(line, '=') + 1;
            unsigned offset, value;
            int used;
            while (std::sscanf(p, " %x:%u%n", &offset, &value, &used) == 2)
            {
                s_hotkeys[key - 5].push_back({offset, value});
                p += used;
            }
            Log("F%d: %zu pokes", key, s_hotkeys[key - 5].size());
        }
        std::fclose(f);
    }

    DWORD WINAPI Main(void*)
    {
        char path[MAX_PATH];
        GetTempPathA(MAX_PATH, path);
        std::strcat(path, "re1hd-helper.log");
        s_log = std::fopen(path, "w");
        Log("re1hd-helper loaded");
        LoadIni();

        // SteamStub decrypts .text after the process starts: wait for the expected bytes.
        for (int i = 0; i < 600; i++)
        {
            __try
            {
                if (std::memcmp(reinterpret_cast<const void*>(kSubScrUpdate), kSubScrUpdateCode, sizeof(kSubScrUpdateCode)) == 0)
                    break;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
            }
            Sleep(100);
        }
        if (std::memcmp(reinterpret_cast<const void*>(kSubScrUpdate), kSubScrUpdateCode, sizeof(kSubScrUpdateCode)) != 0)
        {
            Log("error: unexpected code at 0x%08X; not hooked", static_cast<unsigned>(kSubScrUpdate));
            return 0;
        }
        Log("hook sub screen update: %s", InstallHook() ? "ok" : "failed");

        bool down[5] = {};
        for (;;)
        {
            Sleep(30);
            for (int k = 0; k < 5; k++)
            {
                bool now = (GetAsyncKeyState(VK_F5 + k) & 0x8000) != 0;
                if (now && !down[k])
                {
                    LoadIni();
                    EnterCriticalSection(&s_lock);
                    s_dump = true;
                    for (const Poke& p : s_hotkeys[k])
                        s_pending.push_back(p);
                    LeaveCriticalSection(&s_lock);
                    Log("F%d (sub screen %p)", k + 5, s_subScr);
                }
                down[k] = now;
            }
        }
    }
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        s_self = instance;
        DisableThreadLibraryCalls(instance);
        InitializeCriticalSection(&s_lock);
        HANDLE thread = CreateThread(nullptr, 0, Main, nullptr, 0, nullptr);
        if (thread != nullptr)
            CloseHandle(thread);
    }
    return TRUE;
}
