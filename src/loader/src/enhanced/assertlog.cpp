// The game's fatal asserts in the log.
//
// The game's release asserts (debug::assert::cAssert::releaseAssert, 0x401F50: (file, line, expression)) format a
// message and then write to address 0, which crashes the game with an access violation inside 0x401F50 and nothing
// in the log. Its entry (sub esp,0x380, 6 bytes) jumps to a stub that logs the three arguments and the code
// addresses found on the stack (a crude call stack: return addresses into the exe's code), then runs those 6 bytes
// and goes on to the crash.

#include "assertlog.h"

#include "hook.h"
#include "log.h"
#include "x86emit.h"

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace
{
    constexpr uintptr_t kAssert = 0x401F50;
    constexpr uint8_t kAssertEntry[6] = {0x81, 0xEC, 0x80, 0x03, 0x00, 0x00}; // sub esp,0x380
    constexpr uintptr_t kAssertNext = kAssert + sizeof(kAssertEntry);
    constexpr uintptr_t kCodeStart = 0x401000; // the exe's .text
    constexpr uintptr_t kCodeEnd = 0xC5A000;

    // A pointer argument as a short string, if it points at readable text.
    const char* Text(uintptr_t p)
    {
        if (p < 0x400000 || p >= 0x2000000 || IsBadReadPtr(reinterpret_cast<const void*>(p), 1))
            return "?";
        return reinterpret_cast<const char*>(p);
    }

    // stack: the assert's return address, then its arguments.
    void __cdecl LogAssert(const uint32_t* stack)
    {
        enhanced::Log("assert: the game's fatal assert from 0x%08X: %.120s line %u: %.120s", stack[0],
                      Text(stack[1]), stack[2], Text(stack[3]));
        char line[256];
        int n = std::snprintf(line, sizeof(line), "assert: code on the stack:");
        for (int i = 4; i < 96 && n > 0 && n < static_cast<int>(sizeof(line)) - 12; i++)
            if (stack[i] >= kCodeStart && stack[i] < kCodeEnd)
                n += std::snprintf(line + n, sizeof(line) - n, " %08X", stack[i]);
        enhanced::Log("%s", line);
    }
}

namespace enhanced
{
    void InstallAssertLog()
    {
        if (std::memcmp(reinterpret_cast<const void*>(kAssert), kAssertEntry, sizeof(kAssertEntry)) != 0)
        {
            Log("assert: 0x%08X isn't the Jan 28 2025 build's assert; not logged", static_cast<unsigned>(kAssert));
            return;
        }
        // The stub: esp points at the return address. pushad; LogAssert(esp + 32); popad; the original entry; on.
        auto code = static_cast<uint8_t*>(VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        if (code == nullptr)
            return;
        x86::Emitter e(code, 64, reinterpret_cast<uintptr_t>(code));
        e.Pushad();
        static const uint8_t kLeaEaxEsp32[] = {0x8D, 0x44, 0x24, 0x20}; // lea eax,[esp+32]
        e.Bytes(kLeaEaxEsp32, sizeof(kLeaEaxEsp32));
        e.Push(x86::Eax);
        e.Call(reinterpret_cast<uintptr_t>(&LogAssert));
        e.AddEsp(4);
        e.Popad();
        e.Bytes(kAssertEntry, sizeof(kAssertEntry));
        e.Jmp(kAssertNext);
        if (e.Overflowed())
            return;
        FlushInstructionCache(GetCurrentProcess(), code, e.Size());
        uint8_t jmp[6] = {kJmpRel32, 0, 0, 0, 0, 0x90};
        const auto rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(code) - (kAssert + 5));
        std::memcpy(jmp + 1, &rel, 4);
        if (WriteMemory(reinterpret_cast<void*>(kAssert), jmp, sizeof(jmp)))
            Log("assert: the game's fatal asserts are logged");
    }
}
