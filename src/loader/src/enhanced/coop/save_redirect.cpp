// Co-op tests (open items day, 16 Dec 2026): save_file=<path> in enhanced-debug.ini's [coop] section makes this game's
// data0.bin a local file instead of the Steam Cloud's. Both instances of the one-PC rig share the Steam account's
// data0.bin; with this switch one of them has a save file of its own, or none yet (a guest PC that never saved), and
// the real data0.bin is never read, written or deleted by it.
//
// The game reaches its save file through ISteamRemoteStorage (STEAMREMOTESTORAGE_INTERFACE_VERSION012, the exe's
// SteamRemoteStorage import; sSavedata::beginSave 0x8B3280 and the read at 0x8B3660): FileExists (vtable +0x28),
// GetFileSize (+0x30), FileRead (+0x04), FileWrite (+0x00) and FileDelete (+0x0C), each with the file's name
// (sSavedata +0xDB8, "data0.bin"). The import is hooked: the interface the game gets has its own copy of the vtable,
// whose five file calls send data0.bin to the local file and every other name on to Steam. Only that object's
// vtable pointer changes, in this process; the item box's write hook (itembox.cpp) calls the same FileWrite slot.

#include "../coop/coop.h"
#include "../hook.h"
#include "../log.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace
{
    using SteamRemoteStorageFn = void*(__cdecl*)();
    SteamRemoteStorageFn s_realSteamRemoteStorage;
    std::wstring s_path;
    constexpr char kSaveName[] = "data0.bin";

    // ISteamRemoteStorage012's slots that the save file uses.
    constexpr size_t kFileWrite = 0, kFileRead = 1, kFileDelete = 3, kFileExists = 10, kGetFileSize = 12;
    constexpr size_t kSlots = 64; // more than the interface has; only the five above are replaced
    void* s_vtable[kSlots];
    void* const* s_realVtable;
    void* s_object;

    using FileWriteFn = bool(__thiscall*)(void*, const char*, const void*, int32_t);
    using FileReadFn = int32_t(__thiscall*)(void*, const char*, void*, int32_t);
    using NameFn = bool(__thiscall*)(void*, const char*);
    using SizeFn = int32_t(__thiscall*)(void*, const char*);

    bool IsSave(const char* name) { return name != nullptr && _stricmp(name, kSaveName) == 0; }

    bool ReadLocal(std::vector<uint8_t>& out)
    {
        FILE* f = nullptr;
        if (_wfopen_s(&f, s_path.c_str(), L"rb") != 0 || f == nullptr)
            return false;
        std::fseek(f, 0, SEEK_END);
        long n = std::ftell(f);
        std::fseek(f, 0, SEEK_SET);
        out.resize(n > 0 ? static_cast<size_t>(n) : 0);
        size_t got = out.empty() ? 0 : std::fread(out.data(), 1, out.size(), f);
        std::fclose(f);
        return got == out.size();
    }

    bool __fastcall Hook_FileWrite(void* self, void*, const char* name, const void* data, int32_t size)
    {
        if (!IsSave(name))
            return reinterpret_cast<FileWriteFn>(s_realVtable[kFileWrite])(self, name, data, size);
        FILE* f = nullptr;
        bool ok = _wfopen_s(&f, s_path.c_str(), L"wb") == 0 && f != nullptr;
        if (ok)
        {
            ok = size <= 0 || std::fwrite(data, 1, static_cast<size_t>(size), f) == static_cast<size_t>(size);
            std::fclose(f);
        }
        enhanced::Log("coop: save_file: wrote %s: %d bytes to the local file (%s)", name, size, ok ? "ok" : "FAILED");
        return ok;
    }
    int32_t __fastcall Hook_FileRead(void* self, void*, const char* name, void* data, int32_t size)
    {
        if (!IsSave(name))
            return reinterpret_cast<FileReadFn>(s_realVtable[kFileRead])(self, name, data, size);
        std::vector<uint8_t> bytes;
        if (!ReadLocal(bytes) || size <= 0)
        {
            enhanced::Log("coop: save_file: read %s: no local file", name);
            return 0;
        }
        int32_t n = static_cast<int32_t>(bytes.size() < static_cast<size_t>(size) ? bytes.size() : static_cast<size_t>(size));
        std::memcpy(data, bytes.data(), static_cast<size_t>(n));
        enhanced::Log("coop: save_file: read %s: %d bytes from the local file", name, n);
        return n;
    }
    bool __fastcall Hook_FileDelete(void* self, void*, const char* name)
    {
        if (!IsSave(name))
            return reinterpret_cast<NameFn>(s_realVtable[kFileDelete])(self, name);
        bool ok = DeleteFileW(s_path.c_str()) != FALSE;
        enhanced::Log("coop: save_file: deleted %s: the local file (%s)", name, ok ? "ok" : "none");
        return ok;
    }
    bool __fastcall Hook_FileExists(void* self, void*, const char* name)
    {
        if (!IsSave(name))
            return reinterpret_cast<NameFn>(s_realVtable[kFileExists])(self, name);
        bool exists = GetFileAttributesW(s_path.c_str()) != INVALID_FILE_ATTRIBUTES;
        enhanced::Log("coop: save_file: %s exists: %s (the local file)", name, exists ? "yes" : "no");
        return exists;
    }
    int32_t __fastcall Hook_GetFileSize(void* self, void*, const char* name)
    {
        if (!IsSave(name))
            return reinterpret_cast<SizeFn>(s_realVtable[kGetFileSize])(self, name);
        WIN32_FILE_ATTRIBUTE_DATA a{};
        if (!GetFileAttributesExW(s_path.c_str(), GetFileExInfoStandard, &a))
            return 0;
        return static_cast<int32_t>(a.nFileSizeLow);
    }

    void* __cdecl Hook_SteamRemoteStorage()
    {
        void* storage = s_realSteamRemoteStorage != nullptr ? s_realSteamRemoteStorage() : nullptr;
        if (storage == nullptr || storage == s_object)
            return storage;
        auto vtable = *reinterpret_cast<void* const* const*>(storage);
        if (vtable == s_vtable)
            return storage;
        // A new interface object (the first call): its vtable copied, the save file's five calls replaced.
        s_realVtable = vtable;
        std::memcpy(s_vtable, vtable, sizeof(s_vtable));
        s_vtable[kFileWrite] = reinterpret_cast<void*>(&Hook_FileWrite);
        s_vtable[kFileRead] = reinterpret_cast<void*>(&Hook_FileRead);
        s_vtable[kFileDelete] = reinterpret_cast<void*>(&Hook_FileDelete);
        s_vtable[kFileExists] = reinterpret_cast<void*>(&Hook_FileExists);
        s_vtable[kGetFileSize] = reinterpret_cast<void*>(&Hook_GetFileSize);
        *reinterpret_cast<void**>(storage) = s_vtable;
        s_object = storage;
        enhanced::LogW(L"coop: save_file: data0.bin is the local file %s (%s)", s_path.c_str(),
            GetFileAttributesW(s_path.c_str()) != INVALID_FILE_ATTRIBUTES ? L"it exists" : L"none yet");
        return storage;
    }
}

namespace enhanced::coop
{
    void InstallSaveRedirect(HMODULE exe)
    {
        const auto& file = GetConfig().saveFile;
        if (file.empty())
            return;
        int n = MultiByteToWideChar(CP_UTF8, 0, file.c_str(), -1, nullptr, 0);
        if (n <= 1)
            return;
        s_path.assign(static_cast<size_t>(n - 1), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, file.c_str(), -1, s_path.data(), n);
        s_realSteamRemoteStorage = reinterpret_cast<SteamRemoteStorageFn>(
            HookImport(exe, "steam_api.dll", "SteamRemoteStorage", reinterpret_cast<void*>(&Hook_SteamRemoteStorage)));
        LogW(L"coop: save_file=%s (a test): SteamRemoteStorage import %s", s_path.c_str(), s_realSteamRemoteStorage ? L"hooked" : L"NOT HOOKED");
    }

    bool SaveRedirected() { return !GetConfig().saveFile.empty() && s_realSteamRemoteStorage != nullptr; }

    int SaveFileExists()
    {
        // The interface the game uses (steam_api's SteamRemoteStorage); with save_file= our hook's, which answers for the
        // local file.
        void* (__cdecl * get)() = nullptr;
        if (SaveRedirected())
            get = &Hook_SteamRemoteStorage;
        else if (HMODULE steam = GetModuleHandleW(L"steam_api.dll"))
            get = reinterpret_cast<void* (__cdecl*)()>(GetProcAddress(steam, "SteamRemoteStorage"));
        void* storage = get != nullptr ? get() : nullptr;
        if (storage == nullptr)
            return -1;
        auto vtable = *reinterpret_cast<void* const* const*>(storage);
        return reinterpret_cast<NameFn>(vtable[kFileExists])(storage, kSaveName) ? 1 : 0;
    }
}
