#pragma once

#include <windows.h>

namespace biorand
{
    // Replaces the import address table entry for dll!function in module with hook.
    // Returns the previous entry (the function the module called before), or nullptr if
    // the module does not import that function.
    void* HookImport(HMODULE module, const char* dll, const char* function, void* hook);

    // Writes bytes to code or read-only memory.
    bool WriteMemory(void* address, const void* data, size_t size);
}
