#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace biorand
{
    inline constexpr uint8_t kPatchMagic[4] = {'B', 'R', 'P', 'T'};
    inline constexpr uint32_t kPatchFormatVersion = 1;
    inline constexpr uint32_t kPatchEntryFlagHasExpected = 1u << 0;
    inline constexpr uint32_t kPatchEntryKnownFlags = kPatchEntryFlagHasExpected;

    inline constexpr size_t kPatchHeaderSize = 16;
    inline constexpr size_t kPatchEntryHeaderSize = 12;
    inline constexpr size_t kMaxPatchFileSize = 16u * 1024u * 1024u;
    inline constexpr uint32_t kMaxPatchSize = 1u * 1024u * 1024u;
    inline constexpr uint32_t kMaxPatchCount = 65536u;

    struct PatchEntry
    {
        uint32_t address;
        uint32_t size;
        uint32_t flags;
        const uint8_t* bytes;
        const uint8_t* expected;
    };

    enum class PatchParseError
    {
        Ok = 0,
        FileTooSmall,
        FileTooLarge,
        BadMagic,
        UnsupportedVersion,
        UnsupportedHeaderFlags,
        TooManyPatches,
        TruncatedEntryHeader,
        EmptyPatch,
        PatchTooLarge,
        AddressOverflow,
        UnsupportedEntryFlags,
        TruncatedPatchData,
        TrailingBytes,
    };

    inline const char* PatchParseErrorString(PatchParseError err)
    {
        switch (err)
        {
        case PatchParseError::Ok:
            return "ok";
        case PatchParseError::FileTooSmall:
            return "file smaller than 16-byte header";
        case PatchParseError::FileTooLarge:
            return "file exceeds maximum size";
        case PatchParseError::BadMagic:
            return "invalid header magic (expected BRPT)";
        case PatchParseError::UnsupportedVersion:
            return "unsupported format version";
        case PatchParseError::UnsupportedHeaderFlags:
            return "unsupported non-zero header flags";
        case PatchParseError::TooManyPatches:
            return "patch count exceeds maximum";
        case PatchParseError::TruncatedEntryHeader:
            return "truncated patch entry header";
        case PatchParseError::EmptyPatch:
            return "patch size is zero";
        case PatchParseError::PatchTooLarge:
            return "patch size exceeds maximum";
        case PatchParseError::AddressOverflow:
            return "patch address + size overflows 32-bit address space";
        case PatchParseError::UnsupportedEntryFlags:
            return "unsupported patch entry flags";
        case PatchParseError::TruncatedPatchData:
            return "truncated patch byte payload";
        case PatchParseError::TrailingBytes:
            return "unexpected trailing bytes after last patch entry";
        default:
            return "unknown error";
        }
    }

    inline uint32_t ReadU32LE(const uint8_t* p)
    {
        return static_cast<uint32_t>(p[0]) |
               (static_cast<uint32_t>(p[1]) << 8) |
               (static_cast<uint32_t>(p[2]) << 16) |
               (static_cast<uint32_t>(p[3]) << 24);
    }

    inline PatchParseError ParsePatchFile(const uint8_t* data, size_t length, std::vector<PatchEntry>& outEntries)
    {
        outEntries.clear();
        if (length < kPatchHeaderSize || data == nullptr)
            return PatchParseError::FileTooSmall;
        if (length > kMaxPatchFileSize)
            return PatchParseError::FileTooLarge;
        if (std::memcmp(data, kPatchMagic, sizeof(kPatchMagic)) != 0)
            return PatchParseError::BadMagic;

        const uint32_t version = ReadU32LE(data + 4);
        if (version != kPatchFormatVersion)
            return PatchParseError::UnsupportedVersion;

        const uint32_t headerFlags = ReadU32LE(data + 8);
        if (headerFlags != 0)
            return PatchParseError::UnsupportedHeaderFlags;

        const uint32_t patchCount = ReadU32LE(data + 12);
        if (patchCount > kMaxPatchCount)
            return PatchParseError::TooManyPatches;

        outEntries.reserve(std::min<size_t>(patchCount, (length - kPatchHeaderSize) / kPatchEntryHeaderSize));

        size_t offset = kPatchHeaderSize;
        for (uint32_t i = 0; i < patchCount; ++i)
        {
            if (length - offset < kPatchEntryHeaderSize)
            {
                outEntries.clear();
                return PatchParseError::TruncatedEntryHeader;
            }

            const uint32_t address = ReadU32LE(data + offset);
            const uint32_t size = ReadU32LE(data + offset + 4);
            const uint32_t flags = ReadU32LE(data + offset + 8);
            offset += kPatchEntryHeaderSize;

            if (size == 0)
            {
                outEntries.clear();
                return PatchParseError::EmptyPatch;
            }
            if (size > kMaxPatchSize)
            {
                outEntries.clear();
                return PatchParseError::PatchTooLarge;
            }
            if (static_cast<uint64_t>(address) + static_cast<uint64_t>(size) > 0x100000000ULL)
            {
                outEntries.clear();
                return PatchParseError::AddressOverflow;
            }
            if ((flags & ~kPatchEntryKnownFlags) != 0)
            {
                outEntries.clear();
                return PatchParseError::UnsupportedEntryFlags;
            }

            const bool hasExpected = (flags & kPatchEntryFlagHasExpected) != 0;
            const size_t payloadSize = hasExpected ? static_cast<size_t>(size) * 2u : static_cast<size_t>(size);
            if (length - offset < payloadSize)
            {
                outEntries.clear();
                return PatchParseError::TruncatedPatchData;
            }

            const uint8_t* bytes = data + offset;
            const uint8_t* expected = hasExpected ? (data + offset + size) : nullptr;
            offset += payloadSize;

            outEntries.push_back(PatchEntry{address, size, flags, bytes, expected});
        }

        if (offset != length)
        {
            outEntries.clear();
            return PatchParseError::TrailingBytes;
        }

        return PatchParseError::Ok;
    }
}
