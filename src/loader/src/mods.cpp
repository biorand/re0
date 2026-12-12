// The mods\ folder: every .zip file or folder in <game>\mods\ is a mod (see mod_format.h for
// the rules). A mod mirrors the game folder: game files under nativePC\..., loader files
// (patches.dat, mod.ini) at its root. Mods load in name order and a later mod wins on the same
// file; every such conflict is logged.
//
// mod.ini (biorand/re0#147) names and describes its mod, and holds the loader settings of a seed
// (start, partner, partner_join, item_box, allow_leave). A mod without one still loads, named after
// its file or folder. Each setting comes from the last mod whose mod.ini has it (FindModSetting); settings
// that belong together come from one mod (FindModSettingInGroup).
//
// Zip mods are extracted to <game>\mods\.cache\<name>\ and used from there. The cache keeps a
// stamp with the zip's size, modified time and a CRC of its central directory, and is rebuilt when
// any of them changes, so installing a new seed (which replaces mods\biorand.zip) never leaves
// files of an old seed behind. Cache folders of zips that are gone are deleted.
//
// The file list is taken once, at startup: overlay.cpp asks FindModFile for every nativePC file
// the game opens.

#include "loader.h"
#include "log.h"
#include "mod_format.h"

#include <cstdio>
#include <cwchar>
#include <cwctype>
#include <string>
#include <vector>

namespace
{
    using biorand::mods::ModFiles;

    constexpr wchar_t kStampName[] = L".biorand-cache";
    constexpr char kStampVersion[] = "biorand mod cache 2";
    constexpr size_t kMaxModFiles = 100000;
    constexpr uint64_t kMaxZipSize = 1024ull * 1024 * 1024;
    constexpr uint64_t kMaxExtractTotal = 4ull * 1024 * 1024 * 1024;
    constexpr int kMaxLoggedFiles = 200;
    constexpr int kMaxLoggedConflicts = 200;

    struct Mod
    {
        std::wstring name; // file or folder name, e.g. biorand.zip
        std::wstring root; // folder the files are read from, with a trailing backslash
        bool zip;
        uint64_t zipSize = 0;
        uint32_t zipFingerprint = 0; // CRC of the central directory, which has every entry's CRC
        std::vector<std::wstring> files;
    };

    std::wstring s_modsDir; // <game>\mods\ (trailing backslash)
    std::vector<Mod> s_mods;
    biorand::mods::ModIndex s_index;
    biorand::mods::ModSettings s_settings;
    bool s_anyModIni = false; // some mod has a mod.ini (then old start.ini/seed.ini files are not read)
    constexpr DWORD kMaxModIniSize = 64 * 1024;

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

    // A mod's mod.ini, parsed; empty without one.
    std::vector<biorand::mods::IniEntry> ReadModIni(const Mod& mod, const ModFiles& list)
    {
        bool has = false;
        for (const auto& file : list.files)
            has = has || biorand::mods::FoldPath(file) == L"mod.ini";
        if (!has)
            return {};
        HANDLE f = CreateFileW((mod.root + L"mod.ini").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (f == INVALID_HANDLE_VALUE)
            return {};
        s_anyModIni = true;
        LARGE_INTEGER size{};
        GetFileSizeEx(f, &size);
        std::string text(kMaxModIniSize, '\0');
        DWORD read = 0;
        if (!::ReadFile(f, text.data(), kMaxModIniSize, &read, nullptr))
            read = 0;
        CloseHandle(f);
        text.resize(read);
        if (size.QuadPart > kMaxModIniSize)
        {
            // Cut at the last full line, so no half line is read.
            size_t end = text.find_last_of("\r\n");
            text.resize(end == std::string::npos ? 0 : end);
            biorand::LogW(L"mods: %s: warning: mod.ini is %lld bytes; only the first %lu are read", mod.name.c_str(),
                          static_cast<long long>(size.QuadPart), static_cast<unsigned long>(kMaxModIniSize));
        }
        if (biorand::mods::LooksLikeUtf16(text))
        {
            biorand::LogW(L"mods: %s: warning: mod.ini is not UTF-8 or ASCII (UTF-16?); it is ignored", mod.name.c_str());
            return {};
        }
        return biorand::mods::ParseIni(text);
    }

    bool IsDirectory(const std::wstring& path)
    {
        DWORD attr = GetFileAttributesW(path.c_str());
        return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
    }

    // Deletes a folder and everything in it. Junctions and symlinks are removed, not followed.
    void DeleteTree(const std::wstring& dir)
    {
        WIN32_FIND_DATAW fd;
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

    // Creates every missing folder of a path that ends with a backslash, below base (which exists).
    bool CreateFolders(const std::wstring& base, const std::wstring& rel)
    {
        for (size_t slash = rel.find(L'\\'); slash != std::wstring::npos; slash = rel.find(L'\\', slash + 1))
        {
            std::wstring dir = base + rel.substr(0, slash);
            if (!CreateDirectoryW(dir.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
                return false;
        }
        return true;
    }

    bool WriteWholeFile(const std::wstring& path, const void* data, size_t size)
    {
        HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE)
            return false;
        auto p = static_cast<const uint8_t*>(data);
        bool ok = true;
        while (ok && size > 0)
        {
            DWORD chunk = static_cast<DWORD>(size < 0x100000 ? size : 0x100000);
            DWORD written = 0;
            ok = WriteFile(f, p, chunk, &written, nullptr) && written == chunk;
            p += chunk;
            size -= chunk;
        }
        return CloseHandle(f) && ok;
    }

    std::string ReadSmallFile(const std::wstring& path)
    {
        HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (f == INVALID_HANDLE_VALUE)
            return {};
        char text[512];
        DWORD read = 0;
        if (!ReadFile(f, text, sizeof(text) - 1, &read, nullptr))
            read = 0;
        CloseHandle(f);
        return std::string(text, read);
    }

    // The zip's size and modified time, plus a CRC of its central directory: extracting a seed zip
    // gives every mods\biorand.zip the same time, so two seeds of the same size would otherwise match.
    std::string StampText(const WIN32_FILE_ATTRIBUTE_DATA& zip, uint32_t fingerprint)
    {
        char text[160];
        std::snprintf(text, sizeof(text), "%s\nsize=%lu:%lu\nmtime=%lu:%lu\ndirectory=%08X\n", kStampVersion,
                      zip.nFileSizeHigh, zip.nFileSizeLow, zip.ftLastWriteTime.dwHighDateTime,
                      zip.ftLastWriteTime.dwLowDateTime, static_cast<unsigned>(fingerprint));
        return text;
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

    // Read-only view of a whole file.
    struct MappedFile
    {
        HANDLE file = INVALID_HANDLE_VALUE;
        HANDLE mapping = nullptr;
        const uint8_t* data = nullptr;
        size_t size = 0;

        ~MappedFile()
        {
            if (data != nullptr)
                UnmapViewOfFile(data);
            if (mapping != nullptr)
                CloseHandle(mapping);
            if (file != INVALID_HANDLE_VALUE)
                CloseHandle(file);
        }

        // Returns an error message, or nullptr.
        const char* Open(const std::wstring& path)
        {
            file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE)
                return "could not open";
            LARGE_INTEGER len{};
            if (!GetFileSizeEx(file, &len))
                return "could not get the size";
            if (len.QuadPart <= 0)
                return "empty file";
            if (static_cast<uint64_t>(len.QuadPart) > kMaxZipSize)
                return "larger than 1 GiB";
            size = static_cast<size_t>(len.QuadPart);
            mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
            if (mapping == nullptr)
                return "could not map";
            data = static_cast<const uint8_t*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0));
            return data == nullptr ? "could not map" : nullptr;
        }
    };

    // Extracts the zip into cacheDir (which must not exist). Logs and returns false on any error.
    bool ExtractZip(const std::wstring& name, const MappedFile& zip, const std::wstring& cacheDir)
    {
        std::vector<biorand::mods::ZipEntry> entries;
        auto err = biorand::mods::ReadZipDirectory(zip.data, zip.size, entries);
        if (err != biorand::mods::ZipError::Ok)
        {
            biorand::LogW(L"mods: error: %s: %hs", name.c_str(), biorand::mods::ZipErrorString(err));
            return false;
        }

        if (!CreateDirectoryW(cacheDir.c_str(), nullptr))
        {
            biorand::LogW(L"mods: error: could not create %s (error %lu)", cacheDir.c_str(), GetLastError());
            return false;
        }
        std::wstring base = cacheDir + L"\\";
        uint64_t total = 0;
        int files = 0;
        std::vector<uint8_t> data;
        for (const auto& entry : entries)
        {
            std::string normalized;
            std::wstring rel;
            if (!biorand::mods::NormalizeEntryPath(entry.name, normalized) ||
                !EntryNameToWide(normalized, entry.Utf8Name(), rel) || _wcsicmp(rel.c_str(), kStampName) == 0)
            {
                biorand::LogW(L"mods: warning: %s: skipped unsafe entry name '%hs'", name.c_str(), entry.name.c_str());
                continue;
            }
            if (entry.IsDirectory())
            {
                if (!CreateFolders(base, rel + L"\\"))
                {
                    biorand::LogW(L"mods: error: %s: could not create folder %s", name.c_str(), rel.c_str());
                    return false;
                }
                continue;
            }
            total += entry.uncompressedSize;
            if (total > kMaxExtractTotal)
            {
                biorand::LogW(L"mods: error: %s: more than 4 GiB of files", name.c_str());
                return false;
            }
            err = biorand::mods::ExtractZipEntry(zip.data, zip.size, entry, data);
            if (err != biorand::mods::ZipError::Ok)
            {
                biorand::LogW(L"mods: error: %s: %s: %hs", name.c_str(), rel.c_str(), biorand::mods::ZipErrorString(err));
                return false;
            }
            if (!CreateFolders(base, rel) || !WriteWholeFile(base + rel, data.data(), data.size()))
            {
                biorand::LogW(L"mods: error: %s: could not write %s%s (error %lu)", name.c_str(), base.c_str(), rel.c_str(),
                              GetLastError());
                return false;
            }
            files++;
        }
        biorand::LogW(L"mods: %s: extracted %d files (%llu bytes)", name.c_str(), files,
                      static_cast<unsigned long long>(total));
        return true;
    }

    // Makes sure <mods>\.cache\<stem>\ holds the contents of the zip. Returns false if it can't.
    bool PrepareZipCache(const std::wstring& name, std::wstring& root, uint64_t& zipSize, uint32_t& fingerprint)
    {
        std::wstring zipPath = s_modsDir + name;
        std::wstring cacheDir = s_modsDir + L".cache\\" + biorand::mods::ZipCacheName(name);
        root = cacheDir + L"\\";

        WIN32_FILE_ATTRIBUTE_DATA info;
        if (!GetFileAttributesExW(zipPath.c_str(), GetFileExInfoStandard, &info))
        {
            biorand::LogW(L"mods: error: %s: could not read its size and time (error %lu)", name.c_str(), GetLastError());
            return false;
        }
        MappedFile zip;
        if (const char* error = zip.Open(zipPath))
        {
            biorand::LogW(L"mods: error: %s: %hs", name.c_str(), error);
            return false;
        }
        zipSize = zip.size;
        fingerprint = 0;
        if (!biorand::mods::ZipFingerprint(zip.data, zip.size, fingerprint))
        {
            biorand::LogW(L"mods: error: %s: %hs", name.c_str(), biorand::mods::ZipErrorString(biorand::mods::ZipError::NoEndRecord));
            return false;
        }
        std::string stamp = StampText(info, fingerprint);
        std::wstring stampPath = root + kStampName;
        if (IsDirectory(cacheDir) && ReadSmallFile(stampPath) == stamp)
        {
            biorand::LogW(L"mods: %s: cache is up to date", name.c_str());
            return true;
        }

        biorand::LogW(L"mods: %s: extracting to %s", name.c_str(), cacheDir.c_str());
        std::wstring cacheParent = s_modsDir + L".cache";
        if (!CreateDirectoryW(cacheParent.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
        {
            biorand::LogW(L"mods: error: could not create %s (error %lu)", cacheParent.c_str(), GetLastError());
            return false;
        }
        SetFileAttributesW(cacheParent.c_str(), FILE_ATTRIBUTE_HIDDEN);
        if (GetFileAttributesW(cacheDir.c_str()) != INVALID_FILE_ATTRIBUTES)
            DeleteTree(cacheDir);
        // The stamp is written last: an extraction cut short is redone on the next start.
        if (!ExtractZip(name, zip, cacheDir) || !WriteWholeFile(stampPath, stamp.data(), stamp.size()))
        {
            biorand::LogW(L"mods: error: %s is not loaded", name.c_str());
            DeleteTree(cacheDir);
            return false;
        }
        return true;
    }

    // Deletes cache folders whose zip is gone.
    void PruneCache(const std::vector<std::wstring>& zipNames)
    {
        std::wstring cacheParent = s_modsDir + L".cache";
        WIN32_FIND_DATAW fd;
        HANDLE find = FindFirstFileW((cacheParent + L"\\*").c_str(), &fd);
        if (find == INVALID_HANDLE_VALUE)
            return;
        std::vector<std::wstring> stale;
        do
        {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || wcscmp(fd.cFileName, L".") == 0 ||
                wcscmp(fd.cFileName, L"..") == 0)
                continue;
            bool used = false;
            for (const auto& zip : zipNames)
                used = used || _wcsicmp(biorand::mods::ZipCacheName(zip).c_str(), fd.cFileName) == 0;
            if (!used)
                stale.emplace_back(fd.cFileName);
        } while (FindNextFileW(find, &fd));
        FindClose(find);
        for (const auto& dir : stale)
        {
            biorand::LogW(L"mods: deleting the cache of a removed zip: .cache\\%s", dir.c_str());
            DeleteTree(cacheParent + L"\\" + dir);
        }
    }

    // Lists the files under root (relative paths). Junctions and symlinks are not followed.
    void ListFiles(const std::wstring& root, const std::wstring& rel, bool skipStamp, std::vector<std::wstring>& out)
    {
        WIN32_FIND_DATAW fd;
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
                    ListFiles(root, child + L"\\", false, out);
            }
            else if (!(skipStamp && _wcsicmp(fd.cFileName, kStampName) == 0))
            {
                out.push_back(child);
            }
        } while (FindNextFileW(find, &fd));
        FindClose(find);
    }

    void WarnAboutLegacyFolder()
    {
        std::wstring legacy = std::wstring(biorand::GameDir()) + L"\\biorand";
        if (IsDirectory(legacy))
            biorand::LogW(L"warning: %s is from an older BioRand version and is no longer used (seeds now go in "
                          L"mods\\). Delete the biorand folder.",
                          legacy.c_str());
    }
}

namespace biorand
{
    void InitMods()
    {
        WarnAboutLegacyFolder();
        s_modsDir = std::wstring(GameDir()) + L"\\mods\\";
        if (!IsDirectory(s_modsDir))
        {
            LogW(L"mods: no mods folder (%s)", s_modsDir.c_str());
            return;
        }

        std::vector<std::wstring> names;
        std::vector<std::wstring> zipNames;
        WIN32_FIND_DATAW fd;
        HANDLE find = FindFirstFileW((s_modsDir + L"*").c_str(), &fd);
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
        PruneCache(zipNames);

        std::vector<ModFiles> lists;
        for (const auto& name : names)
        {
            bool isZip = false;
            for (const auto& zip : zipNames)
                isZip = isZip || zip == name;
            Mod mod{name, s_modsDir + name + L"\\", isZip};
            if (isZip && !PrepareZipCache(name, mod.root, mod.zipSize, mod.zipFingerprint))
                continue;
            ModFiles list{name, {}};
            ListFiles(mod.root, L"", isZip, list.files);
            if (list.files.size() >= kMaxModFiles)
                LogW(L"mods: warning: %s has too many files; only the first %zu are used", name.c_str(), kMaxModFiles);
            LogW(L"mods: %zu. %s (%s, %zu files)", s_mods.size() + 1, name.c_str(), isZip ? L"zip" : L"folder",
                 list.files.size());
            mod.files = list.files;
            s_mods.push_back(std::move(mod));
            lists.push_back(std::move(list));
        }

        // mod.ini: the name and description of each mod, and the merged settings.
        for (size_t m = 0; m < s_mods.size(); m++)
        {
            auto ini = ReadModIni(s_mods[m], lists[m]);
            const std::string* name = mods::FindIni(ini, "name");
            const std::string* description = mods::FindIni(ini, "description");
            std::wstring fallback = s_mods[m].zip ? mods::ZipCacheName(s_mods[m].name) : s_mods[m].name;
            if (name != nullptr && !name->empty())
                LogW(L"mods: %s: name \"%s\"", s_mods[m].name.c_str(), Widen(*name).c_str());
            else
                LogW(L"mods: %s: name \"%s\" (%s)", s_mods[m].name.c_str(), fallback.c_str(), ini.empty() ? L"no mod.ini" : L"mod.ini has no name");
            if (description != nullptr && !description->empty())
                LogW(L"mods: %s: %s", s_mods[m].name.c_str(), Widen(*description).c_str());
            s_settings.Add(m, ini);
        }

        std::vector<mods::ModConflict> conflicts;
        s_index.Build(lists, &conflicts);
        for (size_t i = 0; i < conflicts.size() && i < kMaxLoggedConflicts; i++)
        {
            const auto& c = conflicts[i];
            LogW(L"mods: conflict: %s is in %s and %s; using %s", c.path.c_str(), s_mods[c.loser].name.c_str(),
                 s_mods[c.winner].name.c_str(), s_mods[c.winner].name.c_str());
        }
        if (conflicts.size() > kMaxLoggedConflicts)
            Log("mods: ... %zu conflicts in total", conflicts.size());

        int logged = 0;
        for (size_t m = 0; m < lists.size(); m++)
        {
            for (const auto& file : lists[m].files)
            {
                if (s_index.Find(file) != static_cast<int>(m))
                    continue;
                if (logged++ < kMaxLoggedFiles)
                    LogW(L"mod file: %s (%s)", file.c_str(), s_mods[m].name.c_str());
            }
        }
        Log("mods: %zu mods, %zu files", s_mods.size(), s_index.Size());
    }

    uint64_t ModsHash()
    {
        // Two players must load the same mods for co-op. A zip is identified by its size and the CRC
        // of its central directory (which holds the CRC of every file); a folder by its file names
        // and sizes. Computed on first use: only co-op needs it.
        static uint64_t s_hash;
        static bool s_done;
        if (s_done)
            return s_hash;
        s_done = true;
        uint64_t h = 0xCBF29CE484222325ull;
        auto mix = [&h](const void* data, size_t size) {
            auto p = static_cast<const uint8_t*>(data);
            for (size_t i = 0; i < size; i++)
                h = (h ^ p[i]) * 0x100000001B3ull;
        };
        auto mixName = [&mix](const std::wstring& name) {
            std::wstring lower = name;
            for (auto& c : lower)
                c = static_cast<wchar_t>(towlower(c));
            mix(lower.c_str(), (lower.size() + 1) * sizeof(wchar_t));
        };
        for (const auto& mod : s_mods)
        {
            mixName(mod.name);
            uint8_t zip = mod.zip ? 1 : 0;
            mix(&zip, 1);
            if (mod.zip)
            {
                mix(&mod.zipSize, sizeof(mod.zipSize));
                mix(&mod.zipFingerprint, sizeof(mod.zipFingerprint));
                continue;
            }
            for (const auto& file : mod.files)
            {
                mixName(file);
                WIN32_FILE_ATTRIBUTE_DATA info{};
                GetFileAttributesExW((mod.root + file).c_str(), GetFileExInfoStandard, &info);
                mix(&info.nFileSizeLow, sizeof(info.nFileSizeLow));
                mix(&info.nFileSizeHigh, sizeof(info.nFileSizeHigh));
            }
        }
        s_hash = h;
        return h;
    }

    bool HaveModFiles()
    {
        return !s_index.Empty();
    }

    bool FindModFile(const wchar_t* rel, wchar_t (&out)[MAX_PATH * 2], const wchar_t** modName)
    {
        if (rel == nullptr || s_index.Empty())
            return false;
        int m = s_index.Find(rel);
        if (m < 0)
            return false;
        if (modName != nullptr)
            *modName = s_mods[static_cast<size_t>(m)].name.c_str();
        return FormatPath(out, L"%s%s", s_mods[static_cast<size_t>(m)].root.c_str(), rel);
    }

    bool AnyModIni()
    {
        return s_anyModIni;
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

    bool FindModSetting(const char* key, std::string& value, const wchar_t** modName)
    {
        const auto* setting = s_settings.Find(key);
        if (setting == nullptr)
            return false;
        value = setting->value;
        if (modName != nullptr)
            *modName = s_mods[setting->mod].name.c_str();
        return true;
    }

    bool ResolveGameFile(const wchar_t* nativeRel, wchar_t (&out)[MAX_PATH * 2])
    {
        wchar_t rel[MAX_PATH * 2];
        if (!FormatPath(rel, L"nativePC\\%s", nativeRel))
            return false;
        if (FindModFile(rel, out, nullptr))
            return true;
        return FormatPath(out, L"%s\\%s", GameDir(), rel);
    }
}
