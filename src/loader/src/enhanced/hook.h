#pragma once

#include <windows.h>

#include <cstdint>

namespace enhanced
{
    // Replaces the import address table entry for dll!function in module with hook.
    // Returns the previous entry (the function the module called before), or nullptr if
    // the module does not import that function. A nonzero ordinal also matches an import by ordinal.
    void* HookImport(HMODULE module, const char* dll, const char* function, void* hook, WORD ordinal = 0);

    // Writes bytes to code or read-only memory.
    bool WriteMemory(void* address, const void* data, size_t size);

    // The opcodes of a rel32 call and jmp.
    constexpr uint8_t kCallRel32 = 0xE8;
    constexpr uint8_t kJmpRel32 = 0xE9;

    // Whether site holds a rel32 call or jmp (opcode) that goes to target.
    bool BranchGoesTo(uintptr_t site, uint8_t opcode, uintptr_t target);
    // Points the rel32 call or jmp at site to target instead of expected. Writes nothing and returns false if site
    // isn't opcode to expected (another build, or another hook got there first).
    bool RedirectBranch(uintptr_t site, uint8_t opcode, uintptr_t expected, uintptr_t target);

    // Whether the vtable slot (its address) holds target.
    bool SlotHolds(uintptr_t slot, uintptr_t target);
    // Puts target in the vtable slot instead of expected. Writes nothing and returns false if the slot doesn't hold
    // expected.
    bool RedirectSlot(uintptr_t slot, uintptr_t expected, uintptr_t target);

    // A function's address, for the redirects above.
    template <class F>
    uintptr_t CodeAddress(F* function)
    {
        return reinterpret_cast<uintptr_t>(function);
    }
}
