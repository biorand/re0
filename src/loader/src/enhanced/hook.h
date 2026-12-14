#pragma once

#include <windows.h>

namespace enhanced
{
    // Replaces the import address table entry for dll!function in module with hook.
    // Returns the previous entry (the function the module called before), or nullptr if
    // the module does not import that function. A nonzero ordinal also matches an import by ordinal.
    void* HookImport(HMODULE module, const char* dll, const char* function, void* hook, WORD ordinal = 0);

    // Writes bytes to code or read-only memory.
    bool WriteMemory(void* address, const void* data, size_t size);
}
