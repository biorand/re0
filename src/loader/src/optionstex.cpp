// The "Enhanced" label in the Options menu (biorand/re0#138): the menu's labels are pictures, so the loader
// serves patched copies of the option arcs (arc\ui\option.arc, arc\ui\option_sub_<lang>.arc) with the label drawn
// into two textures of every language (enhanced_label.h):
//  * op_wd00_<lang>_ID, band 6 (the top list draws id 6 from rows 264-307; on PC that band is never shown);
//  * op_wd06_<lang>_ID, rows 420-475 (empty in every language), which optionsmenu.cpp shows as the page title.
//
// Loose files don't override arc entries (Game Data Layout wiki page), so the whole arc is replaced. The copy is
// built the first time the game asks for the arc, from the mods' copy if one has it, else from nativePC\, and kept
// in <game>\biorand-cache\nativePC\ with a stamp of its source; the patched textures are stored as zlib streams with
// stored (uncompressed) deflate blocks, every other entry is copied as it is. overlay.cpp asks FindGeneratedFile
// before the mods.

#include "enhanced_label.h"
#include "loader.h"
#include "log.h"
#include "mod_format.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>

namespace
{
    constexpr uint32_t kTextureType = 0x241F5DEB; // rTexture
    constexpr int kStampVersion = 1;              // bump when the label or the patching changes

    SRWLOCK s_lock = SRWLOCK_INIT;
    struct Result
    {
        std::wstring rel; // lower case
        std::wstring path; // empty: not generated (served as usual)
    };
    std::vector<Result> s_results;

    bool IsOptionArc(const wchar_t* rel)
    {
        if (_wcsicmp(rel, L"arc\\ui\\option.arc") == 0)
            return true;
        size_t n = wcslen(rel);
        constexpr wchar_t kPrefix[] = L"arc\\ui\\option_sub_";
        constexpr size_t kPrefixLen = sizeof(kPrefix) / sizeof(kPrefix[0]) - 1;
        return n > kPrefixLen + 4 && _wcsnicmp(rel, kPrefix, kPrefixLen) == 0 && _wcsicmp(rel + n - 4, L".arc") == 0 &&
               wcschr(rel + kPrefixLen, L'\\') == nullptr;
    }

    uint32_t Read32(const uint8_t* p)
    {
        uint32_t v;
        std::memcpy(&v, p, 4);
        return v;
    }

    void Write32(uint8_t* p, uint32_t v)
    {
        std::memcpy(p, &v, 4);
    }

    // A zlib stream of stored deflate blocks.
    std::vector<uint8_t> ZlibStored(const std::vector<uint8_t>& data)
    {
        std::vector<uint8_t> out;
        out.reserve(data.size() + data.size() / 65535 * 5 + 16);
        out.push_back(0x78);
        out.push_back(0x01);
        size_t pos = 0;
        do
        {
            size_t n = data.size() - pos;
            if (n > 65535)
                n = 65535;
            bool last = pos + n == data.size();
            out.push_back(last ? 1 : 0);
            out.push_back(static_cast<uint8_t>(n));
            out.push_back(static_cast<uint8_t>(n >> 8));
            out.push_back(static_cast<uint8_t>(~n));
            out.push_back(static_cast<uint8_t>(~n >> 8));
            out.insert(out.end(), data.begin() + pos, data.begin() + pos + n);
            pos += n;
        } while (pos < data.size());
        uint32_t a = 1, b = 0;
        for (uint8_t c : data)
        {
            a = (a + c) % 65521;
            b = (b + a) % 65521;
        }
        uint32_t adler = (b << 16) | a;
        for (int i = 3; i >= 0; i--)
            out.push_back(static_cast<uint8_t>(adler >> (8 * i)));
        return out;
    }

    // Copies a patch of DXT5 blocks into a 512-wide format 0x18 texture. False if the texture isn't one.
    bool PatchTexture(std::vector<uint8_t>& tex, int bx, int by, int bw, int bh, const unsigned char* blocks)
    {
        if (tex.size() < 0x14 || std::memcmp(tex.data(), "TEX\0", 4) != 0 || tex[0x0D] != 0x18)
            return false;
        uint32_t dims = Read32(tex.data() + 8);
        int width = static_cast<int>((dims >> 6) & 0x1FFF);
        int height = static_cast<int>((dims >> 19) & 0x1FFF);
        uint32_t offset = Read32(tex.data() + 0x10);
        if (width != 512 || (by + bh) * 4 > height || bx + bw > width / 4)
            return false;
        size_t rowBytes = static_cast<size_t>(width / 4) * 16;
        if (offset + rowBytes * (by + bh) > tex.size())
            return false;
        for (int r = 0; r < bh; r++)
            std::memcpy(tex.data() + offset + rowBytes * (by + r) + static_cast<size_t>(bx) * 16,
                        blocks + static_cast<size_t>(r) * bw * 16, static_cast<size_t>(bw) * 16);
        return true;
    }

    // Which patch an entry gets: 1 the list band (op_wd00), 2 the title (op_wd06), 0 none.
    int PatchKind(const char* path)
    {
        constexpr char kDir[] = "ui\\11_option\\tex\\";
        if (_strnicmp(path, kDir, sizeof(kDir) - 1) != 0)
            return 0;
        const char* name = path + sizeof(kDir) - 1;
        size_t n = strlen(name);
        if (n < 10 || _stricmp(name + n - 3, "_ID") != 0)
            return 0;
        if (_strnicmp(name, "op_wd00_", 8) == 0)
            return 1;
        if (_strnicmp(name, "op_wd06_", 8) == 0)
            return 2;
        return 0;
    }

    bool PatchArc(const std::vector<uint8_t>& src, std::vector<uint8_t>& out, int& patched)
    {
        patched = 0;
        if (src.size() < 8 || std::memcmp(src.data(), "ARC\0", 4) != 0 || src[4] != 7 || src[5] != 0)
            return false;
        int count = src[6] | (src[7] << 8);
        size_t tableEnd = 8 + static_cast<size_t>(count) * 80;
        if (tableEnd > src.size())
            return false;
        std::vector<std::vector<uint8_t>> streams(count);
        std::vector<uint8_t> table(src.begin(), src.begin() + tableEnd);
        for (int i = 0; i < count; i++)
        {
            uint8_t* e = table.data() + 8 + i * 80;
            char path[65] = {};
            std::memcpy(path, e, 64);
            uint32_t type = Read32(e + 64), csize = Read32(e + 68), sizeFlags = Read32(e + 72), offset = Read32(e + 76);
            if (static_cast<uint64_t>(offset) + csize > src.size())
                return false;
            const uint8_t* stream = src.data() + offset;
            int kind = type == kTextureType ? PatchKind(path) : 0;
            if (kind != 0 && csize > 6)
            {
                std::vector<uint8_t> tex(sizeFlags & 0x1FFFFFFF);
                size_t written = 0;
                auto err = biorand::mods::Inflate(stream + 2, csize - 2, tex.data(), tex.size(), &written);
                using namespace biorand::enhanced;
                bool ok = err == biorand::mods::InflateError::Ok && written == tex.size() &&
                          (kind == 1 ? PatchTexture(tex, kListBlockX, kListBlockY, kListBlocksW, kListBlocksH, kList)
                                     : PatchTexture(tex, kTitleBlockX, kTitleBlockY, kTitleBlocksW, kTitleBlocksH, kTitle));
                if (ok)
                {
                    streams[i] = ZlibStored(tex);
                    patched++;
                    continue;
                }
                biorand::Log("options: %s not patched (%s)", path,
                             err == biorand::mods::InflateError::Ok ? "unexpected texture" : biorand::mods::InflateErrorString(err));
            }
            streams[i].assign(stream, stream + csize);
        }
        size_t dataStart = (tableEnd + 0x7FFF) & ~static_cast<size_t>(0x7FFF);
        size_t total = dataStart;
        for (auto& s : streams)
            total += s.size();
        out.assign(total, 0);
        std::memcpy(out.data(), table.data(), table.size());
        size_t pos = dataStart;
        for (int i = 0; i < count; i++)
        {
            uint8_t* e = out.data() + 8 + i * 80;
            Write32(e + 68, static_cast<uint32_t>(streams[i].size()));
            Write32(e + 76, static_cast<uint32_t>(pos));
            std::memcpy(out.data() + pos, streams[i].data(), streams[i].size());
            pos += streams[i].size();
        }
        return true;
    }

    bool ReadWholeFile(const wchar_t* path, std::vector<uint8_t>& data, FILETIME* time)
    {
        HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (f == INVALID_HANDLE_VALUE)
            return false;
        LARGE_INTEGER size;
        bool ok = GetFileSizeEx(f, &size) && size.QuadPart < 512ll * 1024 * 1024;
        if (ok && time != nullptr)
            ok = GetFileTime(f, nullptr, nullptr, time) != 0;
        if (ok)
        {
            data.resize(static_cast<size_t>(size.QuadPart));
            DWORD read = 0;
            ok = ReadFile(f, data.data(), static_cast<DWORD>(data.size()), &read, nullptr) && read == data.size();
        }
        CloseHandle(f);
        return ok;
    }

    bool WriteWholeFile(const std::wstring& path, const void* data, size_t size)
    {
        std::wstring tmp = path + L".tmp";
        HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        if (f == INVALID_HANDLE_VALUE)
            return false;
        DWORD written = 0;
        bool ok = WriteFile(f, data, static_cast<DWORD>(size), &written, nullptr) && written == size;
        CloseHandle(f);
        if (ok)
            ok = MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
        if (!ok)
            DeleteFileW(tmp.c_str());
        return ok;
    }

    void CreateDirectories(const std::wstring& dir)
    {
        for (size_t i = 3; i < dir.size(); i++)
            if (dir[i] == L'\\')
                CreateDirectoryW(dir.substr(0, i).c_str(), nullptr);
        CreateDirectoryW(dir.c_str(), nullptr);
    }

    std::wstring Generate(const wchar_t* rel)
    {
        wchar_t source[MAX_PATH * 2];
        if (!biorand::ResolveGameFile(rel, source))
            return {};
        std::vector<uint8_t> src;
        FILETIME time{};
        if (!ReadWholeFile(source, src, &time))
            return {};
        std::wstring out = std::wstring(biorand::GameDir()) + L"\\biorand-cache\\nativePC\\" + rel;
        wchar_t stamp[512];
        swprintf(stamp, 512, L"v%d %s %zu %08lX%08lX", kStampVersion, source, src.size(), time.dwHighDateTime,
                 time.dwLowDateTime);
        std::vector<uint8_t> old;
        if (ReadWholeFile((out + L".stamp").c_str(), old, nullptr) && old.size() == wcslen(stamp) * sizeof(wchar_t) &&
            std::memcmp(old.data(), stamp, old.size()) == 0 && GetFileAttributesW(out.c_str()) != INVALID_FILE_ATTRIBUTES)
            return out;

        std::vector<uint8_t> patchedArc;
        int patched = 0;
        if (!PatchArc(src, patchedArc, patched) || patched == 0)
        {
            biorand::LogW(L"options: %s has no option label textures to patch", rel);
            return {};
        }
        CreateDirectories(out.substr(0, out.rfind(L'\\')));
        if (!WriteWholeFile(out, patchedArc.data(), patchedArc.size()) ||
            !WriteWholeFile(out + L".stamp", stamp, wcslen(stamp) * sizeof(wchar_t)))
        {
            biorand::LogW(L"options: could not write %s", out.c_str());
            return {};
        }
        biorand::LogW(L"options: wrote %s (%d label textures)", out.c_str(), patched);
        return out;
    }
}

namespace biorand
{
    bool FindGeneratedFile(const wchar_t* rel, wchar_t (&out)[MAX_PATH * 2])
    {
        if (rel == nullptr || !IsOptionArc(rel))
            return false;
        std::wstring key(rel);
        for (auto& c : key)
            c = static_cast<wchar_t>(towlower(c));
        AcquireSRWLockExclusive(&s_lock);
        const Result* found = nullptr;
        for (const auto& r : s_results)
            if (r.rel == key)
                found = &r;
        if (found == nullptr)
        {
            s_results.push_back({key, Generate(rel)});
            found = &s_results.back();
        }
        std::wstring path = found->path;
        ReleaseSRWLockExclusive(&s_lock);
        return !path.empty() && FormatPath(out, L"%s", path.c_str());
    }
}
