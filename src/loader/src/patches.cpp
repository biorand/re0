// Applies static memory patches from <game>\biorand\patches.dat once SteamStub has
// finished decrypting .text. Validates image base, decrypted OEP bytes, PE section
// bounds (excluding .bind and discardable sections), and optional expected bytes.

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

    bool CollectSections(HMODULE exe, std::vector<SectionRange>& outSections)
    {
        outSections.clear();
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

        for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i)
        {
            if ((sec[i].Characteristics & IMAGE_SCN_MEM_DISCARDABLE) != 0)
                continue;
            if ((sec[i].Characteristics & IMAGE_SCN_MEM_READ) == 0)
                continue;

            SectionRange range{};
            std::memcpy(range.name, sec[i].Name, 8);
            range.name[8] = '\0';
            if (std::strcmp(range.name, ".bind") == 0)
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

    OepCheckResult CheckDecryptedOep(HMODULE exe, std::vector<SectionRange>& outSections)
    {
        outSections.clear();
        const uintptr_t actualBase = reinterpret_cast<uintptr_t>(exe);
        if (exe == nullptr || actualBase != kExpectedImageBase)
            return OepCheckResult::UnexpectedImageBase;

        if (!CollectSections(exe, outSections))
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
                biorand::Log("patches: no biorand\\patches.dat found");
            else
                biorand::Log("patches: could not open biorand\\patches.dat (error %lu); skipping", err);
            return false;
        }

        LARGE_INTEGER fileSize{};
        if (!GetFileSizeEx(file.handle, &fileSize))
        {
            biorand::Log("patches: GetFileSizeEx failed for biorand\\patches.dat (error %lu); skipping", GetLastError());
            return false;
        }
        if (fileSize.QuadPart < 0 || static_cast<uint64_t>(fileSize.QuadPart) > biorand::kMaxPatchFileSize)
        {
            biorand::Log("patches: biorand\\patches.dat exceeds max size (%zu bytes); skipping", biorand::kMaxPatchFileSize);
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
                biorand::Log("patches: ReadFile failed for biorand\\patches.dat (error %lu); skipping", GetLastError());
                outBytes.clear();
                return false;
            }
            if (bytesRead == 0)
            {
                biorand::Log("patches: unexpected EOF reading biorand\\patches.dat; skipping");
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
        return CheckDecryptedOep(exe, sections) == OepCheckResult::Ok;
    }

    bool IsExeTextEncrypted(HMODULE exe)
    {
        std::vector<SectionRange> sections;
        return CheckDecryptedOep(exe, sections) == OepCheckResult::OepEncrypted;
    }

    void ApplyMemoryPatches(HMODULE exe)
    {
        wchar_t path[MAX_PATH * 2];
        if (!FormatPath(path, L"%s\\biorand\\patches.dat", GameDir()))
        {
            Log("patches: path too long; skipping");
            return;
        }

        std::vector<uint8_t> raw;
        if (!ReadPatchFileBytes(path, raw))
            return;

        std::vector<PatchEntry> entries;
        const PatchParseError parseErr = ParsePatchFile(raw.data(), raw.size(), entries);
        if (parseErr != PatchParseError::Ok)
        {
            Log("patches: invalid biorand\\patches.dat (%s, %zu bytes); skipping all patches",
                PatchParseErrorString(parseErr), raw.size());
            return;
        }

        if (entries.empty())
        {
            Log("patches: biorand\\patches.dat has 0 patches");
            return;
        }

        std::vector<SectionRange> sections;
        switch (CheckDecryptedOep(exe, sections))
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

        size_t applied = 0;
        size_t skipped = 0;

        for (size_t i = 0; i < entries.size(); ++i)
        {
            const PatchEntry& entry = entries[i];
            const uint64_t patchStart = static_cast<uint64_t>(entry.address);
            const uint64_t patchEnd = patchStart + static_cast<uint64_t>(entry.size);

            const SectionRange* sec = FindContainingSection(sections, patchStart, patchEnd);
            if (sec == nullptr)
            {
                Log("patch[%zu] 0x%08X (%u bytes): skipped (outside allowed exe sections)",
                    i, static_cast<unsigned>(entry.address), static_cast<unsigned>(entry.size));
                ++skipped;
                continue;
            }

            const auto target = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(entry.address));
            if (entry.expected != nullptr && std::memcmp(target, entry.expected, entry.size) != 0)
            {
                char expectedHex[64]{};
                char actualHex[64]{};
                FormatHexPreview(entry.expected, entry.size, expectedHex);
                FormatHexPreview(target, entry.size, actualHex);
                Log("patch[%zu] 0x%08X (%u bytes, %s): skipped (expected bytes mismatch: expected [%s], actual [%s])",
                    i, static_cast<unsigned>(entry.address), static_cast<unsigned>(entry.size), sec->name,
                    expectedHex, actualHex);
                ++skipped;
                continue;
            }

            char beforeHex[64]{};
            char afterHex[64]{};
            FormatHexPreview(target, entry.size, beforeHex);
            FormatHexPreview(entry.bytes, entry.size, afterHex);

            if (!WriteMemory(reinterpret_cast<void*>(static_cast<uintptr_t>(entry.address)), entry.bytes, entry.size))
            {
                const DWORD err = GetLastError();
                Log("patch[%zu] 0x%08X (%u bytes, %s): skipped (WriteMemory failed, error %lu)",
                    i, static_cast<unsigned>(entry.address), static_cast<unsigned>(entry.size), sec->name, err);
                ++skipped;
                continue;
            }

            Log("patch[%zu] 0x%08X (%u bytes, %s): applied ([%s] -> [%s])",
                i, static_cast<unsigned>(entry.address), static_cast<unsigned>(entry.size), sec->name,
                beforeHex, afterHex);
            ++applied;
        }

        Log("patches: %zu applied, %zu skipped (total %zu)", applied, skipped, entries.size());
    }
}
