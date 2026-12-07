#include "patch_format.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace
{
    int g_failures = 0;

    void Fail(const char* expr, int line)
    {
        std::fprintf(stderr, "FAIL (%s:%d): %s\n", __FILE__, line, expr);
        ++g_failures;
    }

#define CHECK(expr)                                                                                                    \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(expr))                                                                                                   \
            Fail(#expr, __LINE__);                                                                                     \
    } while (false)

    void AppendU32LE(std::vector<uint8_t>& out, uint32_t v)
    {
        out.push_back(static_cast<uint8_t>(v & 0xFFu));
        out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
        out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
        out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
    }

    std::vector<uint8_t> BuildHeader(uint32_t patchCount, uint32_t version = biorand::kPatchFormatVersion,
                                     uint32_t headerFlags = 0)
    {
        std::vector<uint8_t> buf;
        buf.insert(buf.end(), std::begin(biorand::kPatchMagic), std::end(biorand::kPatchMagic));
        AppendU32LE(buf, version);
        AppendU32LE(buf, headerFlags);
        AppendU32LE(buf, patchCount);
        return buf;
    }

    void AppendEntry(std::vector<uint8_t>& buf, uint32_t address, const std::vector<uint8_t>& bytes,
                     const std::vector<uint8_t>& expected, uint32_t flags = 0)
    {
        AppendU32LE(buf, address);
        AppendU32LE(buf, static_cast<uint32_t>(bytes.size()));
        AppendU32LE(buf, flags);
        buf.insert(buf.end(), bytes.begin(), bytes.end());
        buf.insert(buf.end(), expected.begin(), expected.end());
    }

    void TestGoldenWireFormat()
    {
        static constexpr uint8_t kGolden[50] = {
            // Header: "BRPT", version=1, flags=0, patchCount=2
            'B', 'R', 'P', 'T',
            0x01, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00,
            0x02, 0x00, 0x00, 0x00,

            // Entry 0: address=0x00410BB0, size=3, flags=0, bytes=[90 90 90], expected=[55 8B EC]
            0xB0, 0x0B, 0x41, 0x00,
            0x03, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00,
            0x90, 0x90, 0x90,
            0x55, 0x8B, 0xEC,

            // Entry 1: address=0x00610C60, size=2, flags=0, bytes=[B8 01], expected=[55 8B]
            0x60, 0x0C, 0x61, 0x00,
            0x02, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00,
            0xB8, 0x01,
            0x55, 0x8B,
        };

        std::vector<biorand::PatchEntry> entries;
        CHECK(biorand::ParsePatchFile(kGolden, sizeof(kGolden), entries) == biorand::PatchParseError::Ok);
        CHECK(entries.size() == 2);

        CHECK(entries[0].address == 0x00410BB0u);
        CHECK(entries[0].size == 3u);
        CHECK(entries[0].flags == 0u);
        CHECK(std::memcmp(entries[0].bytes, "\x90\x90\x90", 3) == 0);
        CHECK(std::memcmp(entries[0].expected, "\x55\x8B\xEC", 3) == 0);

        CHECK(entries[1].address == 0x00610C60u);
        CHECK(entries[1].size == 2u);
        CHECK(entries[1].flags == 0u);
        CHECK(std::memcmp(entries[1].bytes, "\xB8\x01", 2) == 0);
        CHECK(std::memcmp(entries[1].expected, "\x55\x8B", 2) == 0);
    }

    void TestValidBoundaryCases()
    {
        std::vector<biorand::PatchEntry> entries;

        // 0 patches
        const auto empty = BuildHeader(0);
        CHECK(biorand::ParsePatchFile(empty.data(), empty.size(), entries) == biorand::PatchParseError::Ok);
        CHECK(entries.empty());

        // Adjacent non-overlapping + 0xFFFFFFFE + 2 exact 32-bit boundary
        auto adjacent = BuildHeader(3);
        AppendEntry(adjacent, 0x00401000u, {0xEB, 0x10}, {0x74, 0x10});
        AppendEntry(adjacent, 0x00401002u, {0x01, 0x02}, {0xAA, 0xBB});
        AppendEntry(adjacent, 0xFFFFFFFEu, {0xCC, 0xCC}, {0x90, 0x90});
        CHECK(biorand::ParsePatchFile(adjacent.data(), adjacent.size(), entries) == biorand::PatchParseError::Ok);
        CHECK(entries.size() == 3);

        // Exact kMaxPatchSize (1 MiB)
        auto maxEntry = BuildHeader(1);
        std::vector<uint8_t> maxBytes(biorand::kMaxPatchSize, 0xAA);
        std::vector<uint8_t> maxExpected(biorand::kMaxPatchSize, 0x55);
        AppendEntry(maxEntry, 0x00401000u, maxBytes, maxExpected);
        CHECK(biorand::ParsePatchFile(maxEntry.data(), maxEntry.size(), entries) == biorand::PatchParseError::Ok);
        CHECK(entries.size() == 1);

        // Exact kMaxPatchCount (65536)
        auto maxCount = BuildHeader(biorand::kMaxPatchCount);
        for (uint32_t i = 0; i < biorand::kMaxPatchCount; ++i)
            AppendEntry(maxCount, 0x00401000u + i, {static_cast<uint8_t>(i & 0xFFu)}, {0x00});
        CHECK(biorand::ParsePatchFile(maxCount.data(), maxCount.size(), entries) == biorand::PatchParseError::Ok);
        CHECK(entries.size() == biorand::kMaxPatchCount);
    }

    void TestMalformedAndOverlapRejections()
    {
        std::vector<biorand::PatchEntry> entries;
        auto base = BuildHeader(1);
        AppendEntry(base, 0x00401000u, {0x90, 0x90}, {0x55, 0x8B});

        // FileTooSmall & nullptr
        CHECK(biorand::ParsePatchFile(nullptr, 16, entries) == biorand::PatchParseError::FileTooSmall);
        CHECK(biorand::ParsePatchFile(base.data(), 0, entries) == biorand::PatchParseError::FileTooSmall);
        CHECK(biorand::ParsePatchFile(base.data(), 15, entries) == biorand::PatchParseError::FileTooSmall);

        // FileTooLarge
        std::vector<uint8_t> tooLarge(biorand::kMaxPatchFileSize + 1u, 0);
        CHECK(biorand::ParsePatchFile(tooLarge.data(), tooLarge.size(), entries) ==
              biorand::PatchParseError::FileTooLarge);

        // BadMagic
        auto badMagic = base;
        badMagic[0] = 'X';
        CHECK(biorand::ParsePatchFile(badMagic.data(), badMagic.size(), entries) == biorand::PatchParseError::BadMagic);

        // UnsupportedVersion
        for (uint32_t badVer : {0u, 2u})
        {
            auto v = BuildHeader(0, badVer, 0);
            CHECK(biorand::ParsePatchFile(v.data(), v.size(), entries) ==
                  biorand::PatchParseError::UnsupportedVersion);
        }

        // UnsupportedHeaderFlags
        auto badHdrFlags = BuildHeader(0, biorand::kPatchFormatVersion, 1u);
        CHECK(biorand::ParsePatchFile(badHdrFlags.data(), badHdrFlags.size(), entries) ==
              biorand::PatchParseError::UnsupportedHeaderFlags);

        // TooManyPatches
        auto tooMany = BuildHeader(biorand::kMaxPatchCount + 1u);
        CHECK(biorand::ParsePatchFile(tooMany.data(), tooMany.size(), entries) ==
              biorand::PatchParseError::TooManyPatches);

        // TruncatedEntryHeader
        CHECK(biorand::ParsePatchFile(base.data(), biorand::kPatchHeaderSize + 4u, entries) ==
              biorand::PatchParseError::TruncatedEntryHeader);

        // EmptyPatch (size == 0)
        auto zeroSize = BuildHeader(1);
        AppendU32LE(zeroSize, 0x00401000u);
        AppendU32LE(zeroSize, 0u);
        AppendU32LE(zeroSize, 0u);
        CHECK(biorand::ParsePatchFile(zeroSize.data(), zeroSize.size(), entries) ==
              biorand::PatchParseError::EmptyPatch);

        // PatchTooLarge (kMaxPatchSize + 1)
        auto hugePatch = BuildHeader(1);
        AppendU32LE(hugePatch, 0x00401000u);
        AppendU32LE(hugePatch, biorand::kMaxPatchSize + 1u);
        AppendU32LE(hugePatch, 0u);
        CHECK(biorand::ParsePatchFile(hugePatch.data(), hugePatch.size(), entries) ==
              biorand::PatchParseError::PatchTooLarge);

        // AddressOverflow (0xFFFFFFFF + 2)
        auto overflow = base;
        overflow[biorand::kPatchHeaderSize + 0] = 0xFF;
        overflow[biorand::kPatchHeaderSize + 1] = 0xFF;
        overflow[biorand::kPatchHeaderSize + 2] = 0xFF;
        overflow[biorand::kPatchHeaderSize + 3] = 0xFF;
        CHECK(biorand::ParsePatchFile(overflow.data(), overflow.size(), entries) ==
              biorand::PatchParseError::AddressOverflow);

        // UnsupportedEntryFlags (including former HAS_EXPECTED bit 0x1, plus 0x2 and 0x80000000)
        for (uint32_t badFlag : {0x1u, 0x2u, 0x80000000u})
        {
            auto f = BuildHeader(1);
            AppendEntry(f, 0x00401000u, {0x90, 0x90}, {0x55, 0x8B}, badFlag);
            CHECK(biorand::ParsePatchFile(f.data(), f.size(), entries) ==
                  biorand::PatchParseError::UnsupportedEntryFlags);
        }

        // TruncatedPatchData (size * 2 past end: missing expected bytes and missing replacement bytes)
        CHECK(biorand::ParsePatchFile(base.data(), base.size() - 1u, entries) ==
              biorand::PatchParseError::TruncatedPatchData);
        CHECK(biorand::ParsePatchFile(base.data(), base.size() - 3u, entries) ==
              biorand::PatchParseError::TruncatedPatchData);

        // TrailingBytes
        auto trailing = base;
        trailing.push_back(0x00);
        CHECK(biorand::ParsePatchFile(trailing.data(), trailing.size(), entries) ==
              biorand::PatchParseError::TrailingBytes);

        // OverlappingPatches: identical start, out-of-order partial overlap, contained range
        {
            auto overlapSame = BuildHeader(2);
            AppendEntry(overlapSame, 0x00401000u, {0x90, 0x90}, {0x55, 0x8B});
            AppendEntry(overlapSame, 0x00401000u, {0xCC}, {0x90});
            CHECK(biorand::ParsePatchFile(overlapSame.data(), overlapSame.size(), entries) ==
                  biorand::PatchParseError::OverlappingPatches);
            CHECK(entries.empty());
        }
        {
            auto overlapPartial = BuildHeader(2);
            AppendEntry(overlapPartial, 0x00401003u, {0x90, 0x90}, {0x55, 0x8B});
            AppendEntry(overlapPartial, 0x00401000u, {0x90, 0x90, 0x90, 0x90}, {0x55, 0x8B, 0xEC, 0x90});
            CHECK(biorand::ParsePatchFile(overlapPartial.data(), overlapPartial.size(), entries) ==
                  biorand::PatchParseError::OverlappingPatches);
            CHECK(entries.empty());
        }
        {
            auto overlapContained = BuildHeader(2);
            AppendEntry(overlapContained, 0x00401000u, {1, 2, 3, 4, 5, 6}, {6, 5, 4, 3, 2, 1});
            AppendEntry(overlapContained, 0x00401002u, {0x90}, {0xCC});
            CHECK(biorand::ParsePatchFile(overlapContained.data(), overlapContained.size(), entries) ==
                  biorand::PatchParseError::OverlappingPatches);
            CHECK(entries.empty());
        }
    }

    int ParseFileFromDisk(const char* filePath)
    {
        std::ifstream in(filePath, std::ios::binary | std::ios::ate);
        if (!in)
        {
            std::fprintf(stderr, "Failed to open patch file: %s\n", filePath);
            return 2;
        }
        const std::streamoff size = in.tellg();
        if (size < 0)
        {
            std::fprintf(stderr, "Failed to get file size: %s\n", filePath);
            return 2;
        }
        std::vector<uint8_t> data(static_cast<size_t>(size));
        in.seekg(0, std::ios::beg);
        if (size > 0 && !in.read(reinterpret_cast<char*>(data.data()), size))
        {
            std::fprintf(stderr, "Failed to read patch file: %s\n", filePath);
            return 2;
        }

        std::vector<biorand::PatchEntry> entries;
        const auto err = biorand::ParsePatchFile(data.data(), data.size(), entries);
        if (err != biorand::PatchParseError::Ok)
        {
            std::fprintf(stderr, "ParsePatchFile failed: %s\n", biorand::PatchParseErrorString(err));
            return 1;
        }
        std::printf("Parsed %zu patches from %s (%zu bytes)\n", entries.size(), filePath, data.size());
        return 0;
    }
}

int main(int argc, char** argv)
{
    if (argc == 3 && std::strcmp(argv[1], "--parse") == 0)
        return ParseFileFromDisk(argv[2]);

    TestGoldenWireFormat();
    TestValidBoundaryCases();
    TestMalformedAndOverlapRejections();

    if (g_failures != 0)
    {
        std::fprintf(stderr, "patch_format_test: %d failure(s)\n", g_failures);
        return 1;
    }

    std::printf("patch_format_test: all checks passed\n");
    return 0;
}
