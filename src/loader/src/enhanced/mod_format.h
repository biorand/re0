#pragma once

// Portable parts of the loader's mods\ folder (mods.cpp): a zip directory reader, the zip entry
// path check, which names in mods\ count as mods, the load order index (a later mod wins on the
// same file) and mod.ini. No Windows headers, so test/mod_format_test.cpp can run on any platform.
//
// Zip support: one disk, no zip64, no encryption, stored (0) or deflate (8) entries; the
// central directory is the source of truth (data descriptors are fine). Zips are never loaded
// into memory as a whole: the reader asks a ZipSource for the bytes it needs (the end record,
// the central directory, a local header, an entry's data). Deflate and CRC-32 come from a
// ZipCodec the caller supplies: the loader uses the game's own zlib (biorand/re0#178), the
// tests a small stand-in.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace enhanced::mods
{
    // --- Zip ------------------------------------------------------------------------------------

    enum class ZipError
    {
        Ok,
        NoEndRecord,         // not a zip (no end of central directory record)
        Zip64,               // zip64 archives are not supported
        MultiDisk,           // split archives are not supported
        BadCentralDirectory, // central directory out of bounds or malformed
        BadLocalHeader,      // local file header out of bounds or malformed
        Encrypted,
        UnsupportedMethod, // not stored or deflate
        BadData,           // the deflate stream is invalid
        SizeMismatch,      // stored size differs from the uncompressed size
        CrcMismatch,
        TooLarge,  // an entry is bigger than the caller allows
        ReadError, // the zip could not be read
    };

    inline const char* ZipErrorString(ZipError e)
    {
        switch (e)
        {
        case ZipError::Ok: return "ok";
        case ZipError::NoEndRecord: return "not a zip file";
        case ZipError::Zip64: return "zip64 is not supported";
        case ZipError::MultiDisk: return "split zips are not supported";
        case ZipError::BadCentralDirectory: return "bad central directory";
        case ZipError::BadLocalHeader: return "bad local file header";
        case ZipError::Encrypted: return "encrypted entries are not supported";
        case ZipError::UnsupportedMethod: return "unsupported compression method (only stored and deflate)";
        case ZipError::BadData: return "bad compressed data";
        case ZipError::SizeMismatch: return "size mismatch";
        case ZipError::CrcMismatch: return "CRC mismatch";
        case ZipError::TooLarge: return "entry too large";
        case ZipError::ReadError: return "read error";
        }
        return "unknown";
    }

    struct ZipEntry
    {
        std::string name; // as stored: '/' separators, UTF-8 if Utf8Name()
        uint16_t flags = 0;
        uint16_t method = 0;
        uint32_t crc = 0;
        uint32_t compressedSize = 0;
        uint32_t uncompressedSize = 0;
        uint32_t localHeaderOffset = 0;
        uint64_t dataOffset = 0; // where the (compressed) data starts; set by LocateZipEntry

        bool IsDirectory() const { return !name.empty() && (name.back() == '/' || name.back() == '\\'); }
        // General purpose flag bit 11: the name is UTF-8 (otherwise code page 437).
        bool Utf8Name() const { return (flags & 0x0800) != 0; }
        bool Stored() const { return method == 0; }
    };

    // The bytes of a zip: the file in the loader (positional reads, safe from several threads), a
    // buffer in the tests.
    class ZipSource
    {
    public:
        virtual ~ZipSource() = default;
        virtual uint64_t Size() const = 0;
        // Reads exactly size bytes at offset; false if it can't (past the end, an I/O error).
        virtual bool ReadAt(uint64_t offset, void* buffer, size_t size) const = 0;
    };

    // Raw deflate (zip method 8) and CRC-32, which a zip entry needs.
    class ZipCodec
    {
    public:
        virtual ~ZipCodec() = default;
        // Decodes the deflate stream of compressedSize bytes at offset in zip into out[0, outSize).
        // True only if the stream is valid and ends after exactly outSize bytes.
        virtual bool Inflate(const ZipSource& zip, uint64_t offset, uint32_t compressedSize, uint8_t* out,
                             size_t outSize) const = 0;
        // CRC-32 (IEEE, as zip uses), continued from crc: zlib's crc32(crc, data, size). Start with 0.
        virtual uint32_t Crc32(uint32_t crc, const uint8_t* data, size_t size) const = 0;
    };

    namespace detail
    {
        inline uint16_t Read16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
        inline uint32_t Read32(const uint8_t* p)
        {
            return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
                   (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
        }

        constexpr uint32_t kEndSignature = 0x06054B50;
        constexpr uint32_t kZip64LocatorSignature = 0x07064B50;
        constexpr uint32_t kCentralSignature = 0x02014B50;
        constexpr uint32_t kLocalSignature = 0x04034B50;
        constexpr size_t kEndSize = 22;
        constexpr size_t kCentralSize = 46;
        constexpr size_t kLocalSize = 30;
        // A central directory of 65,534 entries with 100-byte names is 9 MiB.
        constexpr uint32_t kMaxCentralDirectorySize = 16u * 1024 * 1024;

        // Offset of the end of central directory record in data, or SIZE_MAX. It is the last 22
        // bytes plus a comment of up to 65535 bytes.
        inline size_t FindEndRecord(const uint8_t* data, size_t size)
        {
            if (data == nullptr || size < kEndSize)
                return SIZE_MAX;
            size_t lowest = size - kEndSize > 0xFFFF ? size - kEndSize - 0xFFFF : 0;
            for (size_t pos = size - kEndSize + 1; pos-- > lowest;)
                if (Read32(data + pos) == kEndSignature && pos + kEndSize + Read16(data + pos + 20) <= size)
                    return pos;
            return SIZE_MAX;
        }
    }

    // Reads the central directory: every entry's name, method, sizes, CRC and local header offset.
    // Reads the zip's tail (the end record and its comment) and the directory, nothing else.
    inline ZipError ReadZipDirectory(const ZipSource& zip, std::vector<ZipEntry>& entries)
    {
        using namespace detail;
        entries.clear();
        uint64_t zipSize = zip.Size();
        if (zipSize < kEndSize)
            return ZipError::NoEndRecord;
        if (zipSize > 0xFFFFFFFFu)
            return ZipError::Zip64;
        size_t tailSize = static_cast<size_t>(std::min<uint64_t>(zipSize, kEndSize + 0xFFFF + 20));
        uint64_t tailStart = zipSize - tailSize;
        std::vector<uint8_t> tail(tailSize);
        if (!zip.ReadAt(tailStart, tail.data(), tailSize))
            return ZipError::ReadError;
        size_t endPos = FindEndRecord(tail.data(), tailSize);
        if (endPos == SIZE_MAX)
            return ZipError::NoEndRecord;

        const uint8_t* end = tail.data() + endPos;
        uint16_t disk = Read16(end + 4);
        uint16_t cdDisk = Read16(end + 6);
        uint16_t diskEntries = Read16(end + 8);
        uint16_t totalEntries = Read16(end + 10);
        uint32_t cdSize = Read32(end + 12);
        uint32_t cdOffset = Read32(end + 16);
        if (totalEntries == 0xFFFF || cdSize == 0xFFFFFFFF || cdOffset == 0xFFFFFFFF ||
            (endPos >= 20 && Read32(end - 20) == kZip64LocatorSignature))
            return ZipError::Zip64;
        if (disk != 0 || cdDisk != 0 || diskEntries != totalEntries)
            return ZipError::MultiDisk;
        uint64_t endOffset = tailStart + endPos;
        if (cdOffset > endOffset || cdSize > endOffset - cdOffset || cdSize > kMaxCentralDirectorySize)
            return ZipError::BadCentralDirectory;

        std::vector<uint8_t> cd(cdSize);
        if (cdSize != 0 && !zip.ReadAt(cdOffset, cd.data(), cdSize))
            return ZipError::ReadError;
        size_t pos = 0;
        entries.reserve(totalEntries);
        for (uint32_t i = 0; i < totalEntries; i++)
        {
            if (cdSize - pos < kCentralSize || Read32(cd.data() + pos) != kCentralSignature)
            {
                entries.clear();
                return ZipError::BadCentralDirectory;
            }
            const uint8_t* c = cd.data() + pos;
            size_t nameLen = Read16(c + 28);
            size_t extraLen = Read16(c + 30);
            size_t commentLen = Read16(c + 32);
            size_t recordSize = kCentralSize + nameLen + extraLen + commentLen;
            if (cdSize - pos < recordSize || Read16(c + 34) != 0)
            {
                entries.clear();
                return ZipError::BadCentralDirectory;
            }
            ZipEntry e;
            e.flags = Read16(c + 8);
            e.method = Read16(c + 10);
            e.crc = Read32(c + 16);
            e.compressedSize = Read32(c + 20);
            e.uncompressedSize = Read32(c + 24);
            e.localHeaderOffset = Read32(c + 42);
            if (e.compressedSize == 0xFFFFFFFF || e.uncompressedSize == 0xFFFFFFFF || e.localHeaderOffset == 0xFFFFFFFF)
            {
                entries.clear();
                return ZipError::Zip64;
            }
            e.name.assign(reinterpret_cast<const char*>(c + kCentralSize), nameLen);
            entries.push_back(std::move(e));
            pos += recordSize;
        }
        return ZipError::Ok;
    }

    // Checks that an entry can be read (not encrypted, stored or deflate, a stored size that
    // matches, a local header and data inside the zip) and sets e.dataOffset.
    inline ZipError LocateZipEntry(const ZipSource& zip, ZipEntry& e)
    {
        using namespace detail;
        if (e.flags & 0x0001)
            return ZipError::Encrypted;
        if (e.method != 0 && e.method != 8)
            return ZipError::UnsupportedMethod;
        if (e.method == 0 && e.compressedSize != e.uncompressedSize)
            return ZipError::SizeMismatch;
        uint64_t size = zip.Size();
        uint64_t pos = e.localHeaderOffset;
        uint8_t header[kLocalSize];
        if (pos > size || size - pos < kLocalSize)
            return ZipError::BadLocalHeader;
        if (!zip.ReadAt(pos, header, kLocalSize))
            return ZipError::ReadError;
        if (Read32(header) != kLocalSignature)
            return ZipError::BadLocalHeader;
        uint64_t headerSize = kLocalSize + Read16(header + 26) + Read16(header + 28);
        if (size - pos < headerSize || size - pos - headerSize < e.compressedSize)
            return ZipError::BadLocalHeader;
        e.dataOffset = pos + headerSize;
        return ZipError::Ok;
    }

    // Reads a whole entry (located with LocateZipEntry) into out, inflating it if it is deflated,
    // and checks its CRC.
    inline ZipError ReadZipEntry(const ZipSource& zip, const ZipEntry& e, const ZipCodec& codec, std::vector<uint8_t>& out,
                                 size_t maxSize = 512u * 1024 * 1024)
    {
        out.clear();
        if (e.uncompressedSize > maxSize)
            return ZipError::TooLarge;
        out.resize(e.uncompressedSize);
        bool ok = e.Stored() ? e.uncompressedSize == 0 || zip.ReadAt(e.dataOffset, out.data(), out.size())
                             : codec.Inflate(zip, e.dataOffset, e.compressedSize, out.data(), out.size());
        if (!ok)
        {
            out.clear();
            return e.Stored() ? ZipError::ReadError : ZipError::BadData;
        }
        if (codec.Crc32(0, out.data(), out.size()) != e.crc)
        {
            out.clear();
            return ZipError::CrcMismatch;
        }
        return ZipError::Ok;
    }

    // Checks the CRC of a stored entry (located with LocateZipEntry) without holding it in memory:
    // reads it in pieces of up to 1 MiB.
    inline ZipError CheckStoredZipEntry(const ZipSource& zip, const ZipEntry& e, const ZipCodec& codec)
    {
        if (!e.Stored())
            return ZipError::UnsupportedMethod;
        std::vector<uint8_t> buffer(std::min<uint32_t>(e.uncompressedSize, 1024 * 1024));
        uint32_t crc = 0;
        for (uint32_t done = 0; done < e.uncompressedSize;)
        {
            uint32_t n = std::min<uint32_t>(e.uncompressedSize - done, static_cast<uint32_t>(buffer.size()));
            if (!zip.ReadAt(e.dataOffset + done, buffer.data(), n))
                return ZipError::ReadError;
            crc = codec.Crc32(crc, buffer.data(), n);
            done += n;
        }
        return crc == e.crc ? ZipError::Ok : ZipError::CrcMismatch;
    }

    // Checks a zip entry name and turns it into a relative Windows path ('\' separators, no
    // trailing separator). Rejects anything that could point outside the mod's root or
    // alias another name on Windows: absolute paths, drive letters and streams (':'), empty, "."
    // and ".." segments, characters Windows does not allow, segments ending in '.' or ' ', and
    // device names (CON, NUL, COM1...). A directory entry's trailing '/' is dropped.
    inline bool NormalizeEntryPath(std::string_view name, std::string& out)
    {
        out.clear();
        if (!name.empty() && (name.back() == '/' || name.back() == '\\'))
            name.remove_suffix(1);
        if (name.empty() || name.size() > 240)
            return false;

        static constexpr const char* kDevices[] = {"CON",  "PRN",  "AUX",  "NUL",  "COM1", "COM2", "COM3", "COM4",
                                                   "COM5", "COM6", "COM7", "COM8", "COM9", "LPT1", "LPT2", "LPT3",
                                                   "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9", "CONIN$", "CONOUT$"};
        size_t start = 0;
        while (start <= name.size())
        {
            size_t slash = name.find_first_of("/\\", start);
            if (slash == std::string_view::npos)
                slash = name.size();
            std::string_view seg = name.substr(start, slash - start);
            if (seg.empty() || seg == "." || seg == ".." || seg.back() == '.' || seg.back() == ' ')
                return false;
            for (char ch : seg)
            {
                auto c = static_cast<unsigned char>(ch);
                if (c < 0x20 || std::strchr("<>:\"|?*", ch) != nullptr)
                    return false;
            }
            std::string_view stem = seg.substr(0, seg.find('.'));
            for (const char* device : kDevices)
            {
                size_t n = std::strlen(device);
                if (stem.size() != n)
                    continue;
                bool same = true;
                for (size_t i = 0; i < n && same; i++)
                {
                    char c = stem[i];
                    if (c >= 'a' && c <= 'z')
                        c = static_cast<char>(c - 32);
                    same = c == device[i];
                }
                if (same)
                    return false;
            }
            if (!out.empty())
                out += '\\';
            out.append(seg);
            start = slash + 1;
        }
        return true;
    }

    // --- Mods and load order --------------------------------------------------------------------

    inline wchar_t FoldAscii(wchar_t c) { return c >= L'A' && c <= L'Z' ? static_cast<wchar_t>(c + 32) : c; }

    // Case-insensitive (ASCII) ordinal comparison; names that differ only in case are ordered
    // ordinally so the order never depends on the file system's listing order.
    inline int CompareNames(std::wstring_view a, std::wstring_view b)
    {
        size_t n = std::min(a.size(), b.size());
        for (size_t i = 0; i < n; i++)
        {
            wchar_t x = FoldAscii(a[i]), y = FoldAscii(b[i]);
            if (x != y)
                return x < y ? -1 : 1;
        }
        if (a.size() != b.size())
            return a.size() < b.size() ? -1 : 1;
        int c = a.compare(b);
        return c < 0 ? -1 : (c > 0 ? 1 : 0);
    }

    inline bool EqualsNoCase(std::wstring_view a, std::wstring_view b)
    {
        if (a.size() != b.size())
            return false;
        for (size_t i = 0; i < a.size(); i++)
            if (FoldAscii(a[i]) != FoldAscii(b[i]))
                return false;
        return true;
    }

    inline bool HasZipExtension(std::wstring_view name)
    {
        return name.size() > 4 && EqualsNoCase(name.substr(name.size() - 4), L".zip");
    }

    // Whether an entry of <game>\mods\ is a mod: a folder or a .zip file. Names starting with '.'
    // (the .cache folder of older loaders, hidden files) are skipped, and so are other loose files.
    inline bool IsModName(std::wstring_view name, bool isDirectory)
    {
        if (name.empty() || name[0] == L'.')
            return false;
        return isDirectory || HasZipExtension(name);
    }

    // Sorts mod names into load order (see CompareNames). Later mods win.
    inline void SortModNames(std::vector<std::wstring>& names)
    {
        std::sort(names.begin(), names.end(),
                  [](const std::wstring& a, const std::wstring& b) { return CompareNames(a, b) < 0; });
    }

    // Lower-case (ASCII), '\' separated form of a path relative to a mod's root, used as the index key.
    inline std::wstring FoldPath(std::wstring_view path)
    {
        std::wstring key(path);
        for (auto& c : key)
            c = c == L'/' ? L'\\' : FoldAscii(c);
        return key;
    }

    struct ModFiles
    {
        std::wstring name;
        std::vector<std::wstring> files; // relative to the mod root, e.g. nativePC\arc\x.arc, patches.dat
    };

    struct ModConflict
    {
        std::wstring path; // as listed by the winning mod
        size_t loser;      // index of the mod whose file is no longer used
        size_t winner;     // index of the later mod that provides it now
    };

    // Which mod provides each file. Mods are given in load order; a later mod wins on the same path.
    class ModIndex
    {
    public:
        // A file in the index: the mod that provides it and its index in that mod's ModFiles::files.
        struct Hit
        {
            size_t mod;
            size_t file;
        };

        void Build(const std::vector<ModFiles>& mods, std::vector<ModConflict>* conflicts)
        {
            _map.clear();
            for (size_t m = 0; m < mods.size(); m++)
            {
                for (size_t f = 0; f < mods[m].files.size(); f++)
                {
                    const auto& file = mods[m].files[f];
                    auto [it, inserted] = _map.try_emplace(FoldPath(file), Hit{m, f});
                    if (!inserted && it->second.mod != m && conflicts != nullptr)
                        conflicts->push_back({file, it->second.mod, m});
                    it->second = {m, f};
                }
            }
        }

        // The mod that provides path (relative to the mod root, any case, either slash) and the file's
        // index in it, or null.
        const Hit* Lookup(std::wstring_view path) const
        {
            auto it = _map.find(FoldPath(path));
            return it == _map.end() ? nullptr : &it->second;
        }

        size_t Size() const { return _map.size(); }
        bool Empty() const { return _map.empty(); }

    private:
        std::unordered_map<std::wstring, Hit> _map;
    };

    // --- mod.ini (biorand/re0#147) --------------------------------------------------------------------

    struct IniEntry
    {
        std::string key; // lower case (ASCII)
        std::string value;
    };

    // Parses a mod.ini: `key=value` lines; blank lines, lines without '=' and lines starting with #, ; or [
    // are skipped. Keys are lower-cased; spaces and tabs around keys and values are trimmed. A key given
    // twice keeps its last value.
    inline std::vector<IniEntry> ParseIni(std::string_view text)
    {
        auto trim = [](std::string_view s) {
            while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
                s.remove_prefix(1);
            while (!s.empty() && (s.back() == ' ' || s.back() == '\t'))
                s.remove_suffix(1);
            return s;
        };
        if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
            static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF)
            text.remove_prefix(3); // UTF-8 BOM
        std::vector<IniEntry> result;
        while (!text.empty())
        {
            size_t end = text.find_first_of("\r\n");
            std::string_view line = trim(text.substr(0, end));
            text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
            if (line.empty() || line.front() == '#' || line.front() == ';' || line.front() == '[')
                continue;
            size_t eq = line.find('=');
            if (eq == std::string_view::npos)
                continue;
            std::string key(trim(line.substr(0, eq)));
            if (key.empty())
                continue;
            for (auto& c : key)
                c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
            std::string value(trim(line.substr(eq + 1)));
            bool replaced = false;
            for (auto& e : result)
            {
                if (e.key == key)
                {
                    e.value = value;
                    replaced = true;
                }
            }
            if (!replaced)
                result.push_back({std::move(key), std::move(value)});
        }
        return result;
    }

    // The value of key in a parsed mod.ini, or null.
    inline const std::string* FindIni(const std::vector<IniEntry>& entries, std::string_view key)
    {
        for (const auto& e : entries)
            if (e.key == key)
                return &e.value;
        return nullptr;
    }

    // The loader settings of every mod's mod.ini, merged in load order: a later mod wins on the same key.
    // `name` and `description` describe one mod and are not merged.
    //
    // Some settings only make sense together (the start: start, partner, partner_join; the item box:
    // item_box, allow_leave). FindInGroup takes all of a group from the one mod that gives its leading
    // key, so two seeds in mods\ can't mix (a later Coop seed's start with an earlier Solo seed's
    // partner=0).
    class ModSettings
    {
    public:
        struct Setting
        {
            std::string value;
            size_t mod; // index of the mod whose mod.ini gives it
        };

        void Add(size_t mod, const std::vector<IniEntry>& entries)
        {
            for (const auto& e : entries)
            {
                if (e.key == "name" || e.key == "description")
                    continue;
                _map[e.key] = {e.value, mod};
                _entries.push_back({e.key, e.value, mod});
            }
        }

        // The setting for key (lower case), or null.
        const Setting* Find(std::string_view key) const
        {
            auto it = _map.find(std::string(key));
            return it == _map.end() ? nullptr : &it->second;
        }

        // key from the mod that gives leader (the last mod whose mod.ini has leader), or null: null too when
        // no mod gives leader, or when that mod does not give key.
        const std::string* FindInGroup(std::string_view leader, std::string_view key) const
        {
            const Setting* lead = Find(leader);
            if (lead == nullptr)
                return nullptr;
            for (const auto& e : _entries)
                if (e.mod == lead->mod && e.key == key)
                    return &e.value;
            return nullptr;
        }

        bool Empty() const { return _map.empty(); }

    private:
        struct Entry
        {
            std::string key;
            std::string value;
            size_t mod;
        };
        std::unordered_map<std::string, Setting> _map;
        std::vector<Entry> _entries;
    };

    // How a mod.ini's bytes look, for the log: UTF-16 (a BOM or NULs) is not read.
    inline bool LooksLikeUtf16(std::string_view text)
    {
        if (text.size() >= 2 && ((static_cast<unsigned char>(text[0]) == 0xFF && static_cast<unsigned char>(text[1]) == 0xFE) ||
                                 (static_cast<unsigned char>(text[0]) == 0xFE && static_cast<unsigned char>(text[1]) == 0xFF)))
            return true;
        return text.find('\0') != std::string_view::npos;
    }
}
