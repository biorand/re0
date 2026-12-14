#include "hook.h"
#include "log.h"

#include <cstring>

namespace enhanced
{
    bool WriteMemory(void* address, const void* data, size_t size)
    {
        DWORD old;
        if (!VirtualProtect(address, size, PAGE_EXECUTE_READWRITE, &old))
            return false;
        std::memcpy(address, data, size);
        DWORD ignored;
        if (!VirtualProtect(address, size, old, &ignored))
        {
            const DWORD err = GetLastError();
            Log("warning: WriteMemory failed to restore protection at 0x%08X (%zu bytes, error %lu)",
                static_cast<unsigned>(reinterpret_cast<uintptr_t>(address)), size, err);
        }
        FlushInstructionCache(GetCurrentProcess(), address, size);
        return true;
    }

    void* HookImport(HMODULE module, const char* dll, const char* function, void* hook, WORD ordinal)
    {
        auto base = reinterpret_cast<BYTE*>(module);
        auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE)
            return nullptr;
        auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
        auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
        if (dir.VirtualAddress == 0)
            return nullptr;

        for (auto desc = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); desc->Name != 0; desc++)
        {
            if (_stricmp(reinterpret_cast<const char*>(base + desc->Name), dll) != 0)
                continue;

            auto iat = reinterpret_cast<IMAGE_THUNK_DATA*>(base + desc->FirstThunk);
            auto names = desc->OriginalFirstThunk != 0
                             ? reinterpret_cast<IMAGE_THUNK_DATA*>(base + desc->OriginalFirstThunk)
                             : nullptr;
            // Without a name table, match on the resolved address instead.
            void* target = nullptr;
            if (names == nullptr)
            {
                if (auto lib = GetModuleHandleA(dll))
                    target = reinterpret_cast<void*>(GetProcAddress(lib, function));
                if (target == nullptr)
                    continue;
            }

            for (size_t i = 0; iat[i].u1.Function != 0; i++)
            {
                bool match;
                if (names != nullptr)
                {
                    if (IMAGE_SNAP_BY_ORDINAL(names[i].u1.Ordinal))
                    {
                        match = ordinal != 0 && IMAGE_ORDINAL(names[i].u1.Ordinal) == ordinal;
                    }
                    else
                    {
                        auto byName = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names[i].u1.AddressOfData);
                        match = std::strcmp(reinterpret_cast<const char*>(byName->Name), function) == 0;
                    }
                }
                else
                {
                    match = reinterpret_cast<void*>(iat[i].u1.Function) == target;
                }
                if (!match)
                    continue;

                auto slot = reinterpret_cast<void**>(&iat[i].u1.Function);
                void* previous = *slot;
                if (!WriteMemory(slot, &hook, sizeof(hook)))
                    return nullptr;
                return previous;
            }
        }
        return nullptr;
    }

    bool BranchGoesTo(uintptr_t site, uint8_t opcode, uintptr_t target)
    {
        auto p = reinterpret_cast<const uint8_t*>(site);
        int32_t rel;
        std::memcpy(&rel, p + 1, sizeof(rel));
        return p[0] == opcode && site + 5 + static_cast<uint32_t>(rel) == target;
    }

    bool RedirectBranch(uintptr_t site, uint8_t opcode, uintptr_t expected, uintptr_t target)
    {
        if (!BranchGoesTo(site, opcode, expected))
            return false;
        uint8_t code[5] = {opcode};
        auto rel = static_cast<int32_t>(static_cast<uint32_t>(target - (site + 5)));
        std::memcpy(code + 1, &rel, sizeof(rel));
        return WriteMemory(reinterpret_cast<void*>(site), code, sizeof(code));
    }

    bool SlotHolds(uintptr_t slot, uintptr_t target)
    {
        return *reinterpret_cast<const uintptr_t*>(slot) == target;
    }

    bool RedirectSlot(uintptr_t slot, uintptr_t expected, uintptr_t target)
    {
        if (!SlotHolds(slot, expected))
            return false;
        return WriteMemory(reinterpret_cast<void*>(slot), &target, sizeof(target));
    }
}
