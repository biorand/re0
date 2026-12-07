// Applies static memory patches from patches.dat (at the root of a mod; the last mod in load
// order that has one wins, see mods.cpp) once SteamStub has
// finished decrypting .text. Validates image base, decrypted OEP bytes, allowed PE
// sections (.text, .rdata, .data excluding IAT), non-overlap, and mandatory expected
// bytes across all entries before writing any patch (all-or-none).

#include "hook.h"
#include "loader.h"
#include "log.h"
#include "patch_format.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

namespace
{
    constexpr uintptr_t kExpectedImageBase = 0x00400000u;
    constexpr uint32_t kOriginalEntryPoint = 0x00C48248u;
    // Decrypted OEP at 0x00C48248 (call __security_init_cookie; jmp __scrt_common_main).
    constexpr uint8_t kExpectedOepBytes[6] = {0xE8, 0x54, 0xB8, 0x00, 0x00, 0xE9};

    struct ScopedHandle
    {
        HANDLE handle = INVALID_HANDLE_VALUE;
        explicit ScopedHandle(HANDLE h) : handle(h) {}
        ~ScopedHandle()
        {
            if (handle != INVALID_HANDLE_VALUE)
                CloseHandle(handle);
        }
        ScopedHandle(const ScopedHandle&) = delete;
        ScopedHandle& operator=(const ScopedHandle&) = delete;
    };

    struct AddressRange
    {
        uint64_t start = 0;
        uint64_t end = 0;
    };

    struct SectionRange
    {
        uint64_t start;
        uint64_t end;
        DWORD characteristics;
        char name[9];
    };

    void FormatHexPreview(const uint8_t* data, uint32_t size, char (&out)[64])
    {
        size_t pos = 0;
        const size_t shown = std::min<size_t>(size, 16);
        for (size_t i = 0; i < shown && pos < sizeof(out); ++i)
        {
            const int written = std::snprintf(out + pos, sizeof(out) - pos, i + 1 < shown ? "%02X " : "%02X", data[i]);
            if (written < 0)
                break;
            pos += static_cast<size_t>(written);
        }
        if (size > shown && pos < sizeof(out))
            std::snprintf(out + pos, sizeof(out) - pos, "...");
    }

    bool IsAllowedPatchSectionName(const char* name)
    {
        return std::strcmp(name, ".text") == 0 ||
               std::strcmp(name, ".rdata") == 0 ||
               std::strcmp(name, ".data") == 0;
    }

    bool RangesOverlap(uint64_t aStart, uint64_t aEnd, uint64_t bStart, uint64_t bEnd)
    {
        return aStart < bEnd && bStart < aEnd;
    }

    bool CollectPeLayout(HMODULE exe, std::vector<SectionRange>& outSections, AddressRange& outIat)
    {
        outSections.clear();
        outIat = {};
        if (exe == nullptr)
            return false;

        const auto base = reinterpret_cast<const uint8_t*>(exe);
        const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 || dos->e_lfanew > 0x10000)
            return false;

        const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC)
            return false;

        const uint64_t imageBase = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(exe));
        const uint64_t imageEnd = imageBase + static_cast<uint64_t>(nt->OptionalHeader.SizeOfImage);
        const auto sec = IMAGE_FIRST_SECTION(nt);

        if (nt->OptionalHeader.NumberOfRvaAndSizes > IMAGE_DIRECTORY_ENTRY_IAT)
        {
            const auto& iatDir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IAT];
            if (iatDir.VirtualAddress != 0 && iatDir.Size != 0)
            {
                const uint64_t iatStart = imageBase + static_cast<uint64_t>(iatDir.VirtualAddress);
                if (iatStart < imageEnd)
                {
                    const uint64_t iatEnd = std::min<uint64_t>(iatStart + static_cast<uint64_t>(iatDir.Size), imageEnd);
                    if (iatEnd > iatStart)
                        outIat = AddressRange{iatStart, iatEnd};
                }
            }
        }

        for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i)
        {
            if ((sec[i].Characteristics & IMAGE_SCN_MEM_DISCARDABLE) != 0)
                continue;
            if ((sec[i].Characteristics & IMAGE_SCN_MEM_READ) == 0)
                continue;

            SectionRange range{};
            std::memcpy(range.name, sec[i].Name, 8);
            range.name[8] = '\0';
            if (!IsAllowedPatchSectionName(range.name))
                continue;

            const uint32_t vsize = sec[i].Misc.VirtualSize != 0 ? sec[i].Misc.VirtualSize : sec[i].SizeOfRawData;
            if (vsize == 0)
                continue;

            range.start = imageBase + static_cast<uint64_t>(sec[i].VirtualAddress);
            if (range.start >= imageEnd)
                continue;
            range.end = std::min<uint64_t>(range.start + static_cast<uint64_t>(vsize), imageEnd);
            if (range.end <= range.start)
                continue;

            range.characteristics = sec[i].Characteristics;
            outSections.push_back(range);
        }

        return !outSections.empty();
    }

    const SectionRange* FindContainingSection(const std::vector<SectionRange>& sections, uint64_t start, uint64_t end)
    {
        for (const auto& sec : sections)
        {
            if (start >= sec.start && end <= sec.end)
                return &sec;
        }
        return nullptr;
    }

    enum class OepCheckResult
    {
        Ok,
        UnexpectedImageBase,
        InvalidPeHeaders,
        OepNotExecutable,
        OepEncrypted,
    };

    OepCheckResult CheckDecryptedOep(HMODULE exe, std::vector<SectionRange>& outSections, AddressRange& outIat)
    {
        outSections.clear();
        outIat = {};
        const uintptr_t actualBase = reinterpret_cast<uintptr_t>(exe);
        if (exe == nullptr || actualBase != kExpectedImageBase)
            return OepCheckResult::UnexpectedImageBase;

        if (!CollectPeLayout(exe, outSections, outIat))
            return OepCheckResult::InvalidPeHeaders;

        const SectionRange* oepSec = FindContainingSection(
            outSections, kOriginalEntryPoint, static_cast<uint64_t>(kOriginalEntryPoint) + sizeof(kExpectedOepBytes));
        if (oepSec == nullptr || (oepSec->characteristics & IMAGE_SCN_MEM_EXECUTE) == 0)
            return OepCheckResult::OepNotExecutable;

        const auto oepPtr = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(kOriginalEntryPoint));
        if (std::memcmp(oepPtr, kExpectedOepBytes, sizeof(kExpectedOepBytes)) != 0)
            return OepCheckResult::OepEncrypted;

        return OepCheckResult::Ok;
    }

    bool ReadPatchFileBytes(const wchar_t* path, std::vector<uint8_t>& outBytes)
    {
        outBytes.clear();
        ScopedHandle file(CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (file.handle == INVALID_HANDLE_VALUE)
        {
            const DWORD err = GetLastError();
            if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND)
                biorand::Log("patches: no patches.dat found");
            else
                biorand::Log("patches: could not open patches.dat (error %lu); skipping", err);
            return false;
        }

        LARGE_INTEGER fileSize{};
        if (!GetFileSizeEx(file.handle, &fileSize))
        {
            biorand::Log("patches: GetFileSizeEx failed for patches.dat (error %lu); skipping", GetLastError());
            return false;
        }
        if (fileSize.QuadPart < 0 || static_cast<uint64_t>(fileSize.QuadPart) > biorand::kMaxPatchFileSize)
        {
            biorand::Log("patches: patches.dat exceeds max size (%zu bytes); skipping", biorand::kMaxPatchFileSize);
            return false;
        }

        const size_t totalBytes = static_cast<size_t>(fileSize.QuadPart);
        outBytes.resize(totalBytes);

        size_t totalRead = 0;
        while (totalRead < totalBytes)
        {
            const DWORD chunk = static_cast<DWORD>(std::min<size_t>(totalBytes - totalRead, 0x100000u));
            DWORD bytesRead = 0;
            if (!ReadFile(file.handle, outBytes.data() + totalRead, chunk, &bytesRead, nullptr))
            {
                biorand::Log("patches: ReadFile failed for patches.dat (error %lu); skipping", GetLastError());
                outBytes.clear();
                return false;
            }
            if (bytesRead == 0)
            {
                biorand::Log("patches: unexpected EOF reading patches.dat; skipping");
                outBytes.clear();
                return false;
            }
            totalRead += bytesRead;
        }

        return true;
    }
}

namespace biorand
{
    bool IsExeTextDecrypted(HMODULE exe)
    {
        std::vector<SectionRange> sections;
        AddressRange iat;
        return CheckDecryptedOep(exe, sections, iat) == OepCheckResult::Ok;
    }

    bool IsExeTextEncrypted(HMODULE exe)
    {
        std::vector<SectionRange> sections;
        AddressRange iat;
        return CheckDecryptedOep(exe, sections, iat) == OepCheckResult::OepEncrypted;
    }

    void ApplyMemoryPatches(HMODULE exe)
    {
        wchar_t path[MAX_PATH * 2];
        const wchar_t* modName = nullptr;
        if (!FindModFile(L"patches.dat", path, &modName))
        {
            Log("patches: no mod has a patches.dat");
            return;
        }
        LogW(L"patches: patches.dat from %s", modName);

        std::vector<uint8_t> raw;
        if (!ReadPatchFileBytes(path, raw))
            return;

        std::vector<PatchEntry> entries;
        const PatchParseError parseErr = ParsePatchFile(raw.data(), raw.size(), entries);
        if (parseErr != PatchParseError::Ok)
        {
            Log("patches: invalid patches.dat (%s, %zu bytes); skipping all patches",
                PatchParseErrorString(parseErr), raw.size());
            return;
        }

        if (entries.empty())
        {
            Log("patches: patches.dat has 0 patches");
            return;
        }

        std::vector<SectionRange> sections;
        AddressRange iatRange;
        switch (CheckDecryptedOep(exe, sections, iatRange))
        {
        case OepCheckResult::Ok:
            break;
        case OepCheckResult::UnexpectedImageBase:
            Log("patches: unexpected image base 0x%08X (expected 0x%08X); skipping all %zu patches",
                static_cast<unsigned>(reinterpret_cast<uintptr_t>(exe)),
                static_cast<unsigned>(kExpectedImageBase), entries.size());
            return;
        case OepCheckResult::InvalidPeHeaders:
            Log("patches: invalid exe PE headers; skipping all %zu patches", entries.size());
            return;
        case OepCheckResult::OepNotExecutable:
            Log("patches: original entry point 0x%08X is not in an executable section; skipping all %zu patches",
                static_cast<unsigned>(kOriginalEntryPoint), entries.size());
            return;
        case OepCheckResult::OepEncrypted:
        {
            const auto oepPtr = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(kOriginalEntryPoint));
            char actualOepHex[64]{};
            FormatHexPreview(oepPtr, static_cast<uint32_t>(sizeof(kExpectedOepBytes)), actualOepHex);
            Log("patches: .text does not appear decrypted at 0x%08X (found [%s]); skipping all %zu patches",
                static_cast<unsigned>(kOriginalEntryPoint), actualOepHex, entries.size());
            return;
        }
        }

        // Pass 1: validate every entry (non-overlap, allowed section, outside IAT, expected bytes)
        // before modifying any memory.
        size_t overlapA = 0;
        size_t overlapB = 0;
        if (FindOverlappingPatches(entries, overlapA, overlapB))
        {
            Log("patches: entries %zu and %zu overlap; skipping all %zu patches",
                overlapA, overlapB, entries.size());
            return;
        }

        std::vector<const SectionRange*> entrySections(entries.size(), nullptr);
        for (size_t i = 0; i < entries.size(); ++i)
        {
            const PatchEntry& entry = entries[i];
            const uint64_t patchStart = static_cast<uint64_t>(entry.address);
            const uint64_t patchEnd = patchStart + static_cast<uint64_t>(entry.size);

            const SectionRange* sec = FindContainingSection(sections, patchStart, patchEnd);
            if (sec == nullptr)
            {
                Log("patches: entry %zu at 0x%08X (%u bytes) outside allowed exe sections (.text/.rdata/.data); skipping all %zu patches",
                    i, static_cast<unsigned>(entry.address), static_cast<unsigned>(entry.size), entries.size());
                return;
            }

            if (iatRange.end > iatRange.start && RangesOverlap(patchStart, patchEnd, iatRange.start, iatRange.end))
            {
                Log("patches: entry %zu at 0x%08X (%u bytes, %s) overlaps IAT (0x%08X..0x%08X); skipping all %zu patches",
                    i, static_cast<unsigned>(entry.address), static_cast<unsigned>(entry.size), sec->name,
                    static_cast<unsigned>(iatRange.start), static_cast<unsigned>(iatRange.end), entries.size());
                return;
            }

            if (entry.expected == nullptr)
            {
                Log("patches: entry %zu has no expected bytes; skipping all %zu patches", i, entries.size());
                return;
            }

            const auto target = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(entry.address));
            if (std::memcmp(target, entry.expected, entry.size) != 0)
            {
                char expectedHex[64]{};
                char actualHex[64]{};
                FormatHexPreview(entry.expected, entry.size, expectedHex);
                FormatHexPreview(target, entry.size, actualHex);
                Log("patches: entry %zu at 0x%08X (%u bytes, %s) expected bytes mismatch (expected [%s], actual [%s]); skipping all %zu patches",
                    i, static_cast<unsigned>(entry.address), static_cast<unsigned>(entry.size), sec->name,
                    expectedHex, actualHex, entries.size());
                return;
            }

            entrySections[i] = sec;
        }

        // Pass 2: apply all validated patches; roll back on an unexpected WriteMemory failure.
        for (size_t i = 0; i < entries.size(); ++i)
        {
            const PatchEntry& entry = entries[i];
            char beforeHex[64]{};
            char afterHex[64]{};
            FormatHexPreview(entry.expected, entry.size, beforeHex);
            FormatHexPreview(entry.bytes, entry.size, afterHex);

            if (!WriteMemory(reinterpret_cast<void*>(static_cast<uintptr_t>(entry.address)), entry.bytes, entry.size))
            {
                const DWORD err = GetLastError();
                Log("patches: ERROR: entry %zu at 0x%08X (%u bytes, %s) WriteMemory failed (error %lu); rolling back %zu applied patches",
                    i, static_cast<unsigned>(entry.address), static_cast<unsigned>(entry.size), entrySections[i]->name, err, i);

                for (size_t k = i; k-- > 0;)
                {
                    const PatchEntry& prev = entries[k];
                    if (!WriteMemory(reinterpret_cast<void*>(static_cast<uintptr_t>(prev.address)), prev.expected, prev.size))
                    {
                        Log("patches: ERROR: rollback failed for entry %zu at 0x%08X (%u bytes, error %lu)",
                            k, static_cast<unsigned>(prev.address), static_cast<unsigned>(prev.size), GetLastError());
                    }
                    else
                    {
                        Log("patches: rolled back entry %zu at 0x%08X (%u bytes)",
                            k, static_cast<unsigned>(prev.address), static_cast<unsigned>(prev.size));
                    }
                }
                return;
            }

            Log("patch[%zu] 0x%08X (%u bytes, %s): applied ([%s] -> [%s])",
                i, static_cast<unsigned>(entry.address), static_cast<unsigned>(entry.size), entrySections[i]->name,
                beforeHex, afterHex);
        }

        Log("patches: applied all %zu patches", entries.size());
    }
}
