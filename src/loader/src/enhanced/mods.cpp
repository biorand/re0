// The mods\ folder: every .zip file or folder in <game>\mods\ is a mod (see mod_format.h for
// the rules). A mod mirrors the game folder: game files under nativePC\..., loader files
// (patches.dat, mod.ini) at its root. Mods load in name order and a later mod wins on the same
// file; every such conflict is logged.
//
// mod.ini (biorand/re0#147) names and describes its mod, and holds the mod's loader settings
// (start, partner, partner_join). A mod without one still loads, named after
// its file or folder. Settings that belong together come from one mod: the last one whose mod.ini has
// the group's leading key (FindModSettingInGroup).
//
// Zip mods are read in place (biorand/re0#178): at startup (DllMain) only each zip's central
// directory and local headers are read. The game gets a zip's files through the engine's own file
// system hook (overlay.cpp): a stored entry is read straight from the zip, a deflated one is
// inflated into memory when it is opened. The loader's own files (mod.ini, patches.dat) are read
// the same way (ReadModFile). Inflating and CRC checks use the game's zlib, so no entry data is
// read before the game's code is decrypted: in the deferred init, VerifyZipMods checks the CRCs of
// the stored entries, then LoadModSettings reads mod.ini. A zip mod that can't be used (a CRC
// mismatch, or the engine hook could not go in) is dropped from the index, so folder mods win its
// files. Older loaders extracted zips to mods\.cache\; that folder is deleted at startup.
//
// The file list is taken once, at startup: overlay.cpp asks it for every nativePC file the game
// opens or looks for.
//
// Built-in files (embedded.h): the files the loader's own features need (the item box's model and list
// screen) are resources of dinput8.dll. They are served as a zip mod of stored entries read from memory,
// listed first, so a mod in mods\ that has the same file wins.

#include "embedded.h"
#include "loader.h"
#include "log.h"
#include "mod_format.h"

#include <atomic>
#include <climits>
#include <cstring>
#include <cstdlib>
#include <cwchar>
#include <memory>
#include <new>
#include <string>
#include <vector>

namespace
{
    using enhanced::mods::ModFiles;
    using enhanced::mods::ZipEntry;
    using enhanced::mods::ZipError;

    constexpr size_t kMaxModFiles = 100000;
    constexpr size_t kMaxInflatedSize = 512u * 1024 * 1024;
    constexpr int kMaxLoggedFiles = 200;
    constexpr int kMaxLoggedConflicts = 200;
    constexpr size_t kMaxModIniSize = 64 * 1024;
    constexpr int kMaxLoggedUnsafeNames = 200;
    // Zips with up to this much stored data have every stored entry's CRC checked at startup (a mod
    // is a few MiB).
    constexpr uint64_t kMaxCheckedStoredSize = 64u * 1024 * 1024;

    // --- The game's zlib 1.2.1 (Jan 28 2025 build) ----------------------------------------------
    // All __cdecl. Zip entries are raw deflate: inflateInit2_ with windowBits -15. Raw inflate
    // computes no checksum, so the zip's CRC-32 is checked with the game's crc32.

    struct ZStream // z_stream, 56 bytes
    {
        const uint8_t* nextIn;
        unsigned availIn;
        unsigned long totalIn;
        uint8_t* nextOut;
        unsigned availOut;
        unsigned long totalOut;
        const char* msg;
        void* state;
        void*(__cdecl* zalloc)(void* opaque, unsigned items, unsigned size);
        void(__cdecl* zfree)(void* opaque, void* address);
        void* opaque;
        int dataType;
        unsigned long adler;
        unsigned long reserved;
    };
    static_assert(sizeof(void*) != 4 || sizeof(ZStream) == 56, "z_stream is 56 bytes in the game");

    struct GameFunction
    {
        const char* name;
        uintptr_t address;
        uint8_t expect[8]; // the first bytes of its code
    };
    constexpr GameFunction kInflate = {"inflate", 0xC34FB0, {0x8B, 0x4C, 0x24, 0x04, 0x83, 0xEC, 0x34, 0x57}};
    constexpr GameFunction kInflateEnd = {"inflateEnd", 0xC36390, {0x56, 0x8B, 0x74, 0x24, 0x08, 0x85, 0xF6, 0x74}};
    constexpr GameFunction kInflateInit2 = {"inflateInit2_", 0xC36760, {0x8B, 0x44, 0x24, 0x0C, 0x85, 0xC0, 0x0F, 0x84}};
    constexpr GameFunction kCrc32 = {"crc32", 0xC36B60, {0x8B, 0x44, 0x24, 0x04, 0x53, 0x8B, 0x5C, 0x24}};
    using InflateFn = int(__cdecl*)(ZStream* stream, int flush);
    using InflateEndFn = int(__cdecl*)(ZStream* stream);
    using InflateInit2Fn = int(__cdecl*)(ZStream* stream, int windowBits, const char* version, int streamSize);
    using Crc32Fn = unsigned long(__cdecl*)(unsigned long crc, const uint8_t* data, unsigned size);
    constexpr int kZOk = 0;
    constexpr int kZStreamEnd = 1;
    constexpr int kZNoFlush = 0;

    template <typename T>
    T Fn(const GameFunction& f)
    {
        return reinterpret_cast<T>(f.address);
    }

    // zlib's allocator, from our heap. With none, zlib would use the game's malloc, whose heap is
    // not set up yet when mod.ini is read (the deferred init runs before the game's C runtime starts).
    void* __cdecl ZAlloc(void*, unsigned items, unsigned size)
    {
        if (items != 0 && size > UINT_MAX / items)
            return nullptr;
        return std::malloc(static_cast<size_t>(items) * size);
    }

    void __cdecl ZFree(void*, void* address)
    {
        std::free(address);
    }

    class GameZlib final : public enhanced::mods::ZipCodec
    {
    public:
        bool Inflate(const enhanced::mods::ZipSource& zip, uint64_t offset, uint32_t compressedSize, uint8_t* out,
                     size_t outSize) const override
        {
            ZStream s{};
            s.zalloc = &ZAlloc;
            s.zfree = &ZFree;
            if (Fn<InflateInit2Fn>(kInflateInit2)(&s, -15, "1.2.1", static_cast<int>(sizeof(s))) != kZOk)
                return false;
            uint8_t none = 0; // zlib wants an output pointer even for an empty file
            s.nextOut = outSize != 0 ? out : &none;
            s.availOut = static_cast<unsigned>(outSize);
            std::vector<uint8_t> in(compressedSize < 256 * 1024 ? compressedSize : 256 * 1024);
            uint32_t left = compressedSize;
            int result = kZOk;
            // Z_OK while it makes progress; Z_BUF_ERROR when the input runs out or the output is full first.
            while (result == kZOk)
            {
                if (s.availIn == 0 && left != 0)
                {
                    uint32_t n = left < in.size() ? left : static_cast<uint32_t>(in.size());
                    if (!zip.ReadAt(offset, in.data(), n))
                        break;
                    offset += n;
                    left -= n;
                    s.nextIn = in.data();
                    s.availIn = n;
                }
                result = Fn<InflateFn>(kInflate)(&s, kZNoFlush);
            }
            Fn<InflateEndFn>(kInflateEnd)(&s);
            return result == kZStreamEnd && s.totalOut == outSize;
        }

        uint32_t Crc32(uint32_t crc, const uint8_t* data, size_t size) const override
        {
            return static_cast<uint32_t>(Fn<Crc32Fn>(kCrc32)(crc, data, static_cast<unsigned>(size)));
        }
    };

    const GameZlib s_zlib{};
    bool s_zlibOk;   // the game's zlib is where we expect it (InitGameZlib)
    bool s_zipReady; // zip mods are served (EnableZipMods)

    // --- Mods -----------------------------------------------------------------------------------

    // A zip mod's file, read with positional reads: one handle, used by several threads at once. The built-in
    // mod has no file: its entries are resources in memory (parts), and entry i's data is at offset i << 32.
    class ZipFile final : public enhanced::mods::ZipSource
    {
    public:
        HANDLE handle = INVALID_HANDLE_VALUE;
        uint64_t size = 0;
        FILETIME time{};
        struct Part
        {
            const uint8_t* data;
            uint32_t size;
        };
        std::vector<Part> parts;

        ~ZipFile()
        {
            if (handle != INVALID_HANDLE_VALUE)
                CloseHandle(handle);
        }

        uint64_t Size() const override { return size; }

        bool ReadAt(uint64_t offset, void* buffer, size_t count) const override
        {
            if (!parts.empty())
            {
                const size_t part = static_cast<size_t>(offset >> 32);
                const uint64_t at = offset & 0xFFFFFFFFu;
                if (part >= parts.size() || at > parts[part].size || count > parts[part].size - at)
                    return false;
                std::memcpy(buffer, parts[part].data + at, count);
                return true;
            }
            auto p = static_cast<uint8_t*>(buffer);
            while (count > 0)
            {
                // A synchronous handle with an OVERLAPPED reads at its offset and waits for the result.
                OVERLAPPED ov{};
                ov.Offset = static_cast<DWORD>(offset);
                ov.OffsetHigh = static_cast<DWORD>(offset >> 32);
                DWORD chunk = static_cast<DWORD>(count < 0x1000000 ? count : 0x1000000);
                DWORD read = 0;
                if (!::ReadFile(handle, p, chunk, &read, &ov) || read == 0)
                    return false;
                p += read;
                offset += read;
                count -= read;
            }
            return true;
        }
    };

    struct Mod
    {
        std::wstring name;             // file or folder name, e.g. example.zip
        std::wstring root;             // folder mods: the folder, with a trailing backslash
        std::unique_ptr<ZipFile> zip;  // zip mods
        std::vector<ZipEntry> entries; // zip mods: entries[i] is files[i]
        std::vector<std::wstring> files;
        bool dropped = false; // a zip mod that can't be used: not in the index
    };

    std::wstring s_modsDir; // <game>\mods\ (trailing backslash)
    std::vector<Mod> s_mods;
    // The file index, read by the game's threads without a lock. A rebuild (a zip mod dropped in the
    // deferred init, which a fallback trigger can run while other threads look files up) builds a new
    // index and publishes it with one atomic store; the old one is left alone (leaked: it happens
    // once at most), so a reader never sees a half-built index.
    const enhanced::mods::ModIndex s_emptyIndex;
    std::atomic<const enhanced::mods::ModIndex*> s_index{&s_emptyIndex};

    const enhanced::mods::ModIndex& Index()
    {
        return *s_index.load(std::memory_order_acquire);
    }
    enhanced::mods::ModSettings s_settings;

    // UTF-8 to UTF-16, for the log (MinGW and MSVC read %S differently in wide formats).
    std::wstring Widen(const std::string& s)
    {
        if (s.empty())
            return {};
        int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
        std::wstring result(static_cast<size_t>(n > 0 ? n : 0), L'\0');
        if (n > 0)
            MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), result.data(), n);
        return result;
    }

    bool IsDirectory(const std::wstring& path)
    {
        DWORD attr = GetFileAttributesW(path.c_str());
        return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
    }

    // Deletes a folder and everything in it. Junctions and symlinks are removed, not followed.
    void DeleteTree(const std::wstring& dir)
    {
        WIN32_FIND_DATAW fd{};
        HANDLE find = FindFirstFileW((dir + L"\\*").c_str(), &fd);
        if (find != INVALID_HANDLE_VALUE)
        {
            do
            {
                if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0)
                    continue;
                std::wstring path = dir + L"\\" + fd.cFileName;
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_READONLY)
                    SetFileAttributesW(path.c_str(), fd.dwFileAttributes & ~FILE_ATTRIBUTE_READONLY);
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                {
                    if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                        DeleteTree(path);
                    else
                        RemoveDirectoryW(path.c_str());
                }
                else
                {
                    DeleteFileW(path.c_str());
                }
            } while (FindNextFileW(find, &fd));
            FindClose(find);
        }
        RemoveDirectoryW(dir.c_str());
    }

    // Older loaders extracted zip mods to mods\.cache\; nothing reads it now.
    void DeleteOldCache()
    {
        std::wstring cache = s_modsDir + L".cache";
        DWORD attr = GetFileAttributesW(cache.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY))
            return;
        // A junction or symlink is removed, never followed.
        if (attr & FILE_ATTRIBUTE_REPARSE_POINT)
            RemoveDirectoryW(cache.c_str());
        else
            DeleteTree(cache);
        if (IsDirectory(cache))
            enhanced::LogW(L"mods: warning: could not delete %s (zip mods are read in place now; it is not used)", cache.c_str());
        else
            enhanced::LogW(L"mods: deleted %s (zip mods are read in place now; older loaders extracted them there)",
                          cache.c_str());
    }

    // A zip entry name (UTF-8 or code page 437) as UTF-16.
    bool EntryNameToWide(const std::string& name, bool utf8, std::wstring& out)
    {
        UINT cp = utf8 ? CP_UTF8 : 437;
        DWORD flags = utf8 ? MB_ERR_INVALID_CHARS : 0;
        int n = MultiByteToWideChar(cp, flags, name.data(), static_cast<int>(name.size()), nullptr, 0);
        if (n <= 0)
            return false;
        out.resize(static_cast<size_t>(n));
        return MultiByteToWideChar(cp, flags, name.data(), static_cast<int>(name.size()), out.data(), n) == n;
    }

    int s_unsafeNamesLogged = 0;

    // Opens a zip mod and lists its files from the central directory. Logs and returns false on any
    // error: the mod is then not loaded.
    bool OpenZipMod(Mod& mod)
    {
        auto zip = std::make_unique<ZipFile>();
        std::wstring path = s_modsDir + mod.name;
        // Others may read the zip, nobody may change it while the game runs.
        zip->handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                                  nullptr);
        if (zip->handle == INVALID_HANDLE_VALUE)
        {
            enhanced::LogW(L"mods: error: %s: could not open (error %lu)", mod.name.c_str(), GetLastError());
            return false;
        }
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(zip->handle, &info))
        {
            enhanced::LogW(L"mods: error: %s: could not read its size (error %lu)", mod.name.c_str(), GetLastError());
            return false;
        }
        zip->size = (static_cast<uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
        zip->time = info.ftLastWriteTime;

        std::vector<ZipEntry> entries;
        auto err = enhanced::mods::ReadZipDirectory(*zip, entries);
        if (err != ZipError::Ok)
        {
            enhanced::LogW(L"mods: error: %s: %hs", mod.name.c_str(), enhanced::mods::ZipErrorString(err));
            return false;
        }
        for (auto& entry : entries)
        {
            if (entry.IsDirectory())
                continue;
            std::string normalized;
            std::wstring rel;
            if (!enhanced::mods::NormalizeEntryPath(entry.name, normalized) || !EntryNameToWide(normalized, entry.Utf8Name(), rel))
            {
                if (s_unsafeNamesLogged++ < kMaxLoggedUnsafeNames)
                    enhanced::LogW(L"mods: warning: %s: skipped unsafe entry name '%hs'", mod.name.c_str(), entry.name.c_str());
                continue;
            }
            err = enhanced::mods::LocateZipEntry(*zip, entry);
            if (err != ZipError::Ok)
            {
                enhanced::LogW(L"mods: error: %s: %s: %hs", mod.name.c_str(), rel.c_str(), enhanced::mods::ZipErrorString(err));
                return false;
            }
            // At most 65,534 entries (more needs zip64): under kMaxModFiles.
            mod.files.push_back(std::move(rel));
            mod.entries.push_back(std::move(entry));
        }
        mod.zip = std::move(zip);
        return true;
    }

    // CRC-32 (IEEE), for the built-in files: the game's zlib can't run yet when the mods are listed (DllMain).
    uint32_t Crc32(const uint8_t* data, size_t size)
    {
        static uint32_t table[256];
        if (table[1] == 0)
        {
            for (uint32_t i = 0; i < 256; i++)
            {
                uint32_t c = i;
                for (int k = 0; k < 8; k++)
                    c = (c & 1) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
                table[i] = c;
            }
        }
        uint32_t crc = 0xFFFFFFFFu;
        for (size_t i = 0; i < size; i++)
            crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
        return crc ^ 0xFFFFFFFFu;
    }

    // The built-in mod (embedded.h): the RCDATA resources of dinput8.dll as stored zip entries. A missing
    // resource is logged and left out.
    bool OpenBuiltinMod(Mod& mod)
    {
        HMODULE self = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                reinterpret_cast<LPCWSTR>(&OpenBuiltinMod), &self))
            return false;
        auto zip = std::make_unique<ZipFile>();
        GetSystemTimeAsFileTime(&zip->time);
        for (const auto& file : enhanced::embedded::kFiles)
        {
            HRSRC res = FindResourceW(self, MAKEINTRESOURCEW(file.id), MAKEINTRESOURCEW(10)); // RT_RCDATA
            HGLOBAL loaded = res != nullptr ? LoadResource(self, res) : nullptr;
            const void* data = loaded != nullptr ? LockResource(loaded) : nullptr;
            const DWORD size = res != nullptr ? SizeofResource(self, res) : 0;
            std::string normalized;
            std::wstring rel;
            if (data == nullptr || !enhanced::mods::NormalizeEntryPath(file.path, normalized) ||
                !EntryNameToWide(normalized, true, rel))
            {
                enhanced::Log("mods: error: built-in file %s (resource %d) is missing", file.path, file.id);
                continue;
            }
            ZipEntry entry;
            entry.name = file.path;
            entry.flags = 0x0800;
            entry.method = 0;
            entry.uncompressedSize = entry.compressedSize = size;
            entry.crc = Crc32(static_cast<const uint8_t*>(data), size);
            entry.dataOffset = static_cast<uint64_t>(zip->parts.size()) << 32;
            zip->parts.push_back({static_cast<const uint8_t*>(data), size});
            mod.files.push_back(std::move(rel));
            mod.entries.push_back(std::move(entry));
        }
        zip->size = static_cast<uint64_t>(zip->parts.size()) << 32;
        mod.zip = std::move(zip);
        return !mod.files.empty();
    }

    // Lists the files under root (relative paths). Junctions and symlinks are not followed.
    void ListFiles(const std::wstring& root, const std::wstring& rel, std::vector<std::wstring>& out)
    {
        WIN32_FIND_DATAW fd{};
        HANDLE find = FindFirstFileW((root + rel + L"*").c_str(), &fd);
        if (find == INVALID_HANDLE_VALUE)
            return;
        do
        {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0)
                continue;
            if (out.size() >= kMaxModFiles)
                break;
            std::wstring child = rel + fd.cFileName;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            {
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                    ListFiles(root, child + L"\\", out);
            }
            else
            {
                out.push_back(child);
            }
        } while (FindNextFileW(find, &fd));
        FindClose(find);
    }

    // A file on disk, whole. Returns an error message, or nullptr.
    const char* ReadDiskFile(const std::wstring& path, std::vector<uint8_t>& out, size_t maxSize)
    {
        out.clear();
        HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (f == INVALID_HANDLE_VALUE)
            return "could not open";
        const char* error = nullptr;
        LARGE_INTEGER size{};
        if (!GetFileSizeEx(f, &size))
            error = "could not read its size";
        else if (static_cast<uint64_t>(size.QuadPart) > maxSize)
            error = "too large";
        else
        {
            out.resize(static_cast<size_t>(size.QuadPart));
            size_t done = 0;
            while (error == nullptr && done < out.size())
            {
                DWORD chunk = static_cast<DWORD>(out.size() - done < 0x1000000 ? out.size() - done : 0x1000000);
                DWORD read = 0;
                if (!::ReadFile(f, out.data() + done, chunk, &read, nullptr) || read == 0)
                    error = "read error";
                done += read;
            }
        }
        CloseHandle(f);
        if (error != nullptr)
            out.clear();
        return error;
    }

    // Whether the loader can read a mod's files: zip mods need the game's zlib and file system hook.
    bool Usable(const Mod& mod)
    {
        return !mod.dropped && (mod.zip == nullptr || s_zipReady);
    }

    // File `file` of a mod, whole. Returns an error message, or nullptr.
    const char* ReadFileOfMod(const Mod& mod, size_t file, std::vector<uint8_t>& out, size_t maxSize)
    {
        if (mod.zip == nullptr)
            return ReadDiskFile(mod.root + mod.files[file], out, maxSize);
        if (!s_zipReady)
            return "zip mods are not loaded (see the errors above)";
        try
        {
            auto err = enhanced::mods::ReadZipEntry(*mod.zip, mod.entries[file], s_zlib, out, maxSize);
            return err == ZipError::Ok ? nullptr : enhanced::mods::ZipErrorString(err);
        }
        catch (const std::bad_alloc&)
        {
            out.clear();
            return "out of memory";
        }
    }

    // A mod's mod.ini, parsed; empty without one.
    std::vector<enhanced::mods::IniEntry> ReadModIni(const Mod& mod)
    {
        size_t file = SIZE_MAX;
        for (size_t f = 0; f < mod.files.size(); f++)
            if (enhanced::mods::FoldPath(mod.files[f]) == L"mod.ini")
                file = f;
        if (file == SIZE_MAX)
            return {};
        std::vector<uint8_t> data;
        if (const char* error = ReadFileOfMod(mod, file, data, 1024 * 1024))
        {
            enhanced::LogW(L"mods: error: %s: mod.ini: %hs", mod.name.c_str(), error);
            return {};
        }
        std::string text(data.begin(), data.end());
        if (text.size() > kMaxModIniSize)
        {
            // Cut at the last full line, so no half line is read.
            text.resize(kMaxModIniSize);
            size_t end = text.find_last_of("\r\n");
            text.resize(end == std::string::npos ? 0 : end);
            enhanced::LogW(L"mods: %s: warning: mod.ini is %zu bytes; only the first %zu are read", mod.name.c_str(), data.size(),
                          kMaxModIniSize);
        }
        if (enhanced::mods::LooksLikeUtf16(text))
        {
            enhanced::LogW(L"mods: %s: warning: mod.ini is not UTF-8 or ASCII (UTF-16?); it is ignored", mod.name.c_str());
            return {};
        }
        return enhanced::mods::ParseIni(text);
    }

    // The mod that provides rel and the file's index in it, if the loader can read that mod.
    const Mod* FindMod(const wchar_t* rel, size_t& file)
    {
        const auto& index = Index();
        if (rel == nullptr || index.Empty())
            return nullptr;
        try
        {
            const auto* hit = index.Lookup(rel); // allocates; called from the game's threads
            if (hit == nullptr || !Usable(s_mods[hit->mod]))
                return nullptr;
            file = hit->file;
            return &s_mods[hit->mod];
        }
        catch (const std::bad_alloc&)
        {
            return nullptr;
        }
    }

    // The file index over every mod that is not dropped (a dropped mod keeps its place, with no files).
    void BuildIndex(std::vector<enhanced::mods::ModConflict>* conflicts)
    {
        std::vector<ModFiles> lists;
        for (const auto& mod : s_mods)
            lists.push_back({mod.name, mod.dropped ? std::vector<std::wstring>{} : mod.files});
        auto index = std::make_unique<enhanced::mods::ModIndex>();
        index->Build(lists, conflicts);
        s_index.store(index.release(), std::memory_order_release);
    }

    // Takes zip mods that can't be used out of the index, so the mods before them win their files.
    void RebuildIndexWithoutDropped()
    {
        BuildIndex(nullptr);
        enhanced::Log("mods: file index rebuilt without the dropped zip mods: %zu files", Index().Size());
    }
}

namespace enhanced
{
    void InitMods()
    {
        s_modsDir = std::wstring(GameDir()) + L"\\mods\\";
        {
            Mod builtin{embedded::kModName, {}, nullptr, {}, {}};
            if (OpenBuiltinMod(builtin))
            {
                LogW(L"mods: %zu. %s (%zu files)", s_mods.size() + 1, builtin.name.c_str(), builtin.files.size());
                s_mods.push_back(std::move(builtin));
            }
        }
        const bool haveFolder = IsDirectory(s_modsDir);
        if (!haveFolder)
            LogW(L"mods: no mods folder (%s)", s_modsDir.c_str());
        else
            DeleteOldCache();

        std::vector<std::wstring> names;
        std::vector<std::wstring> zipNames;
        WIN32_FIND_DATAW fd{};
        HANDLE find = haveFolder ? FindFirstFileW((s_modsDir + L"*").c_str(), &fd) : INVALID_HANDLE_VALUE;
        if (find != INVALID_HANDLE_VALUE)
        {
            do
            {
                bool isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                if (!mods::IsModName(fd.cFileName, isDir))
                {
                    if (fd.cFileName[0] != L'.')
                        LogW(L"mods: ignoring %s (not a folder or .zip)", fd.cFileName);
                    continue;
                }
                names.emplace_back(fd.cFileName);
                if (!isDir)
                    zipNames.emplace_back(fd.cFileName);
            } while (FindNextFileW(find, &fd));
            FindClose(find);
        }
        mods::SortModNames(names);

        for (const auto& name : names)
        {
            bool zip = false;
            for (const auto& z : zipNames)
                zip = zip || z == name;
            Mod mod{name, s_modsDir + name + L"\\", nullptr, {}, {}};
            if (zip)
            {
                mod.root.clear();
                bool opened = false;
                try
                {
                    opened = OpenZipMod(mod);
                }
                catch (const std::bad_alloc&)
                {
                    LogW(L"mods: error: %s: out of memory", name.c_str());
                }
                if (!opened)
                {
                    LogW(L"mods: error: %s is not loaded", name.c_str());
                    continue;
                }
            }
            else
            {
                ListFiles(mod.root, L"", mod.files);
            }
            if (mod.files.size() >= kMaxModFiles)
                LogW(L"mods: warning: %s has too many files; only the first %zu are used", name.c_str(), kMaxModFiles);
            LogW(L"mods: %zu. %s (%s, %zu files)", s_mods.size() + 1, name.c_str(), zip ? L"zip, read in place" : L"folder",
                 mod.files.size());
            s_mods.push_back(std::move(mod));
        }

        std::vector<mods::ModConflict> conflicts;
        BuildIndex(&conflicts);
        for (size_t i = 0; i < conflicts.size() && i < kMaxLoggedConflicts; i++)
        {
            const auto& c = conflicts[i];
            LogW(L"mods: conflict: %s is in %s and %s; using %s", c.path.c_str(), s_mods[c.loser].name.c_str(),
                 s_mods[c.winner].name.c_str(), s_mods[c.winner].name.c_str());
        }
        if (conflicts.size() > kMaxLoggedConflicts)
            Log("mods: ... %zu conflicts in total", conflicts.size());

        int logged = 0;
        for (size_t m = 0; m < s_mods.size(); m++)
        {
            for (size_t f = 0; f < s_mods[m].files.size(); f++)
            {
                const auto* hit = Index().Lookup(s_mods[m].files[f]);
                if (hit == nullptr || hit->mod != m || hit->file != f || logged++ >= kMaxLoggedFiles)
                    continue;
                if (s_mods[m].zip != nullptr)
                {
                    const ZipEntry& e = s_mods[m].entries[f];
                    LogW(L"mod file: %s (%s, %s, %lu bytes)", s_mods[m].files[f].c_str(), s_mods[m].name.c_str(),
                         e.Stored() ? L"stored" : L"deflated", static_cast<unsigned long>(e.uncompressedSize));
                }
                else
                {
                    LogW(L"mod file: %s (%s)", s_mods[m].files[f].c_str(), s_mods[m].name.c_str());
                }
            }
        }
        Log("mods: %zu mods, %zu files", s_mods.size(), Index().Size());
    }

    bool HaveZipMods()
    {
        for (const auto& mod : s_mods)
            if (mod.zip != nullptr && !mod.dropped && !mod.files.empty())
                return true;
        return false;
    }

    void DropZipMods(const char* reason)
    {
        bool any = false;
        for (auto& mod : s_mods)
        {
            if (mod.zip == nullptr || mod.dropped)
                continue;
            mod.dropped = true;
            any = true;
            LogW(L"mods: error: %s is not used (%hs)", mod.name.c_str(), reason);
        }
        if (any)
            RebuildIndexWithoutDropped();
    }

    void VerifyZipMods()
    {
        bool any = false;
        for (auto& mod : s_mods)
        {
            if (mod.zip == nullptr || mod.dropped)
                continue;
            uint64_t stored = 0;
            size_t count = 0;
            for (const auto& e : mod.entries)
            {
                if (e.Stored())
                {
                    stored += e.uncompressedSize;
                    count++;
                }
            }
            if (count == 0)
                continue;
            if (stored > kMaxCheckedStoredSize)
            {
                LogW(L"mods: %s: %llu MiB of stored files; their CRCs are not checked (only up to %llu MiB are)",
                     mod.name.c_str(), static_cast<unsigned long long>(stored >> 20),
                     static_cast<unsigned long long>(kMaxCheckedStoredSize >> 20));
                continue;
            }
            const char* error = nullptr;
            size_t bad = 0;
            try
            {
                for (size_t f = 0; f < mod.entries.size() && error == nullptr; f++)
                {
                    if (!mod.entries[f].Stored())
                        continue;
                    auto err = mods::CheckStoredZipEntry(*mod.zip, mod.entries[f], s_zlib);
                    if (err != ZipError::Ok)
                    {
                        error = mods::ZipErrorString(err);
                        bad = f;
                    }
                }
            }
            catch (const std::bad_alloc&)
            {
                error = "out of memory";
                bad = SIZE_MAX;
            }
            if (error == nullptr)
            {
                LogW(L"mods: %s: CRC of %zu stored files (%llu bytes) ok", mod.name.c_str(), count,
                     static_cast<unsigned long long>(stored));
                continue;
            }
            LogW(L"mods: error: %s: %s: %hs; the mod is not used", mod.name.c_str(),
                 bad == SIZE_MAX ? L"CRC check" : mod.files[bad].c_str(), error);
            mod.dropped = true;
            any = true;
        }
        if (any)
            RebuildIndexWithoutDropped();
    }

    bool InitGameZlib()
    {
        bool ok = true;
        for (const GameFunction* f : {&kInflate, &kInflateEnd, &kInflateInit2, &kCrc32})
        {
            if (std::memcmp(reinterpret_cast<const void*>(f->address), f->expect, sizeof(f->expect)) == 0)
                continue;
            auto p = reinterpret_cast<const uint8_t*>(f->address);
            Log("mods: error: the game's zlib %s at 0x%08X is not as expected (%02X %02X %02X %02X ...)", f->name,
                static_cast<unsigned>(f->address), p[0], p[1], p[2], p[3]);
            ok = false;
        }
        s_zlibOk = ok;
        return ok;
    }

    void EnableZipMods()
    {
        s_zipReady = s_zlibOk;
    }

    void LoadModSettings()
    {
        // mod.ini: the name and description of each mod, and the merged settings.
        for (size_t m = 0; m < s_mods.size(); m++)
        {
            const Mod& mod = s_mods[m];
            if (!Usable(mod))
                continue; // a dropped zip mod (logged)
            auto ini = ReadModIni(mod);
            const std::string* name = mods::FindIni(ini, "name");
            const std::string* description = mods::FindIni(ini, "description");
            std::wstring fallback = mod.name;
            if (mod.zip != nullptr && fallback.size() > 4 && _wcsicmp(fallback.c_str() + fallback.size() - 4, L".zip") == 0)
                fallback.resize(fallback.size() - 4); // without .zip
            if (name != nullptr && !name->empty())
                LogW(L"mods: %s: name \"%s\"", mod.name.c_str(), Widen(*name).c_str());
            else
                LogW(L"mods: %s: name \"%s\" (%s)", mod.name.c_str(), fallback.c_str(), ini.empty() ? L"no mod.ini" : L"mod.ini has no name");
            if (description != nullptr && !description->empty())
                LogW(L"mods: %s: %s", mod.name.c_str(), Widen(*description).c_str());
            s_settings.Add(m, ini);
        }
    }

    bool HaveModFiles()
    {
        return !Index().Empty();
    }

    bool HasModFile(const wchar_t* rel, const wchar_t** modName)
    {
        size_t file;
        const Mod* mod = FindMod(rel, file);
        if (mod != nullptr && modName != nullptr)
            *modName = mod->name.c_str();
        return mod != nullptr;
    }

    bool ReadModFile(const wchar_t* rel, std::vector<uint8_t>& out, size_t maxSize, const wchar_t** modName)
    {
        out.clear();
        size_t file;
        const Mod* mod = FindMod(rel, file);
        if (mod == nullptr)
            return false;
        if (modName != nullptr)
            *modName = mod->name.c_str();
        if (const char* error = ReadFileOfMod(*mod, file, out, maxSize))
        {
            LogW(L"mods: error: %s: %s: %hs", mod->name.c_str(), rel, error);
            return false;
        }
        return true;
    }

    bool FindFolderModFile(const wchar_t* rel, wchar_t (&out)[MAX_PATH * 2])
    {
        size_t file;
        const Mod* mod = FindMod(rel, file);
        return mod != nullptr && mod->zip == nullptr && FormatPath(out, L"%s%s", mod->root.c_str(), rel);
    }

    bool FindZipModFile(const wchar_t* rel, uint32_t* size, FILETIME* time, const wchar_t** modName)
    {
        size_t file;
        const Mod* mod = FindMod(rel, file);
        if (mod == nullptr || mod->zip == nullptr)
            return false;
        if (size != nullptr)
            *size = mod->entries[file].uncompressedSize;
        if (time != nullptr)
            *time = mod->zip->time;
        if (modName != nullptr)
            *modName = mod->name.c_str();
        return true;
    }

    bool OpenZipModFile(const wchar_t* rel, ZipModFile& out)
    {
        size_t file;
        const Mod* mod = FindMod(rel, file);
        if (mod == nullptr || mod->zip == nullptr)
            return false;
        const ZipEntry& entry = mod->entries[file];
        out.mod = mod->name.c_str();
        out.size = entry.uncompressedSize;
        out.pos = 0;
        out.zip = mod->zip.get();
        out.offset = entry.dataOffset;
        out.inflated = !entry.Stored();
        out.data.clear();
        if (entry.Stored())
            return true;
        if (const char* error = ReadFileOfMod(*mod, file, out.data, kMaxInflatedSize))
        {
            LogW(L"mods: error: %s: %s: %hs", mod->name.c_str(), rel, error);
            return false;
        }
        return true;
    }

    uint32_t ReadZipModFile(ZipModFile& file, void* buffer, uint32_t size)
    {
        if (file.pos >= file.size)
            return 0;
        if (size > file.size - file.pos)
            size = file.size - file.pos;
        if (size == 0)
            return 0;
        if (file.inflated)
            std::memcpy(buffer, file.data.data() + file.pos, size);
        else if (!file.zip->ReadAt(file.offset + file.pos, buffer, size))
            return 0;
        file.pos += size;
        return size;
    }

    bool FindModSettingInGroup(const char* leader, const char* key, std::string& value, const wchar_t** modName)
    {
        const std::string* found = s_settings.FindInGroup(leader, key);
        if (found == nullptr)
            return false;
        value = *found;
        if (modName != nullptr)
            *modName = s_mods[s_settings.Find(leader)->mod].name.c_str();
        return true;
    }

    bool ReadGameFile(const wchar_t* nativeRel, std::vector<uint8_t>& out, size_t maxSize)
    {
        wchar_t rel[MAX_PATH * 2];
        if (!FormatPath(rel, L"nativePC\\%s", nativeRel))
            return false;
        if (HasModFile(rel))
            return ReadModFile(rel, out, maxSize);
        return ReadDiskFile(std::wstring(GameDir()) + L"\\" + rel, out, maxSize) == nullptr;
    }

    bool GameFileExists(const wchar_t* nativeRel)
    {
        wchar_t rel[MAX_PATH * 2];
        if (!FormatPath(rel, L"nativePC\\%s", nativeRel))
            return false;
        if (HasModFile(rel))
            return true;
        DWORD attr = GetFileAttributesW((std::wstring(GameDir()) + L"\\" + rel).c_str());
        return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
    }
}
