#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace enhanced
{
    inline constexpr uint8_t kPatchMagic[4] = {'B', 'R', 'P', 'T'};
    inline constexpr uint32_t kPatchFormatVersion = 1;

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
        OverlappingPatches,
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
            return "unsupported non-zero patch entry flags";
        case PatchParseError::TruncatedPatchData:
            return "truncated patch byte payload";
        case PatchParseError::TrailingBytes:
            return "unexpected trailing bytes after last patch entry";
        case PatchParseError::OverlappingPatches:
            return "overlapping patch address ranges";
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

    inline bool FindOverlappingPatches(
        const std::vector<PatchEntry>& entries,
        size_t& outFirstIndex,
        size_t& outSecondIndex)
    {
        if (entries.size() < 2)
            return false;

        struct EntryRange
        {
            uint64_t start;
            uint64_t end;
            size_t index;
        };

        std::vector<EntryRange> ranges;
        ranges.reserve(entries.size());
        for (size_t i = 0; i < entries.size(); ++i)
        {
            const uint64_t start = static_cast<uint64_t>(entries[i].address);
            const uint64_t end = start + static_cast<uint64_t>(entries[i].size);
            ranges.push_back(EntryRange{start, end, i});
        }

        std::sort(ranges.begin(), ranges.end(), [](const EntryRange& a, const EntryRange& b) {
            if (a.start != b.start)
                return a.start < b.start;
            if (a.end != b.end)
                return a.end < b.end;
            return a.index < b.index;
        });

        for (size_t i = 1; i < ranges.size(); ++i)
        {
            if (ranges[i].start < ranges[i - 1].end)
            {
                outFirstIndex = ranges[i - 1].index;
                outSecondIndex = ranges[i].index;
                return true;
            }
        }

        return false;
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
            if (flags != 0)
            {
                outEntries.clear();
                return PatchParseError::UnsupportedEntryFlags;
            }

            const size_t payloadSize = static_cast<size_t>(size) * 2u;
            if (length - offset < payloadSize)
            {
                outEntries.clear();
                return PatchParseError::TruncatedPatchData;
            }

            const uint8_t* bytes = data + offset;
            const uint8_t* expected = data + offset + size;
            offset += payloadSize;

            outEntries.push_back(PatchEntry{address, size, flags, bytes, expected});
        }

        if (offset != length)
        {
            outEntries.clear();
            return PatchParseError::TrailingBytes;
        }

        size_t firstOverlap = 0;
        size_t secondOverlap = 0;
        if (FindOverlappingPatches(outEntries, firstOverlap, secondOverlap))
        {
            outEntries.clear();
            return PatchParseError::OverlappingPatches;
        }

        return PatchParseError::Ok;
    }
}
