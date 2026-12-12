#pragma once

// Portable parts of the loader's mods\ folder (mods.cpp): a zip reader with a raw deflate
// decoder, the zip entry path check, which names in mods\ count as mods, and the load order
// index (a later mod wins on the same file). No Windows headers, so test/mod_format_test.cpp
// can run on any platform.
//
// Zip support: one disk, no zip64, no encryption, stored (0) or deflate (8) entries; the
// central directory is the source of truth (data descriptors are fine). The decoder follows
// RFC 1951 and checks every length and distance against its buffers, so a bad or truncated
// file gives an error, never a read or write out of bounds.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace biorand::mods
{
    // --- CRC-32 (zip, polynomial 0xEDB88320) ----------------------------------------------------

    inline constexpr std::array<uint32_t, 256> kCrcTable = [] {
        std::array<uint32_t, 256> table{};
        for (uint32_t i = 0; i < 256; i++)
        {
            uint32_t c = i;
            for (int k = 0; k < 8; k++)
                c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        return table;
    }();

    inline uint32_t Crc32(const uint8_t* data, size_t size, uint32_t crc = 0)
    {
        crc = ~crc;
        for (size_t i = 0; i < size; i++)
            crc = kCrcTable[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
        return ~crc;
    }

    // --- Inflate (raw deflate, RFC 1951) --------------------------------------------------------

    enum class InflateError
    {
        Ok,
        Truncated,       // ran out of input before the last block ended
        BadBlockType,    // block type 3
        BadStoredLength, // LEN != ~NLEN
        BadCodeLengths,  // invalid or incomplete Huffman code lengths
        BadSymbol,       // a code that is not in the table, or length/distance symbol out of range
        BadDistance,     // a distance back past the start of the output
        OutputOverflow,  // more output than the buffer holds
    };

    inline const char* InflateErrorString(InflateError e)
    {
        switch (e)
        {
        case InflateError::Ok: return "ok";
        case InflateError::Truncated: return "truncated deflate data";
        case InflateError::BadBlockType: return "bad deflate block type";
        case InflateError::BadStoredLength: return "bad stored block length";
        case InflateError::BadCodeLengths: return "bad Huffman code lengths";
        case InflateError::BadSymbol: return "bad deflate symbol";
        case InflateError::BadDistance: return "deflate distance too far back";
        case InflateError::OutputOverflow: return "deflate output larger than expected";
        }
        return "unknown";
    }

    namespace detail
    {
        constexpr int kMaxBits = 15;
        constexpr int kMaxLitLen = 288;
        constexpr int kMaxDist = 30;

        struct Huffman
        {
            uint16_t count[kMaxBits + 1];
            uint16_t symbol[kMaxLitLen];
        };

        struct InflateState
        {
            const uint8_t* in;
            size_t inSize;
            size_t inPos;
            uint32_t bitBuf;
            int bitCount;
            uint8_t* out;
            size_t outSize;
            size_t outPos;
            InflateError error;
        };

        // Next `need` bits (0..16), least significant first. Sets error and returns 0 on truncation.
        inline uint32_t Bits(InflateState& s, int need)
        {
            uint32_t value = s.bitBuf;
            while (s.bitCount < need)
            {
                if (s.inPos >= s.inSize)
                {
                    s.error = InflateError::Truncated;
                    return 0;
                }
                value |= static_cast<uint32_t>(s.in[s.inPos++]) << s.bitCount;
                s.bitCount += 8;
            }
            s.bitBuf = value >> need;
            s.bitCount -= need;
            return value & ((1u << need) - 1);
        }

        // Canonical Huffman table from code lengths. Returns 0 for a complete code, > 0 for an
        // incomplete one and < 0 for an over-subscribed one.
        inline int Construct(Huffman& h, const uint8_t* lengths, int n)
        {
            std::memset(h.count, 0, sizeof(h.count));
            for (int i = 0; i < n; i++)
                h.count[lengths[i]]++;
            if (h.count[0] == n)
                return 0; // no codes: complete, but decoding will fail
            int left = 1;
            for (int len = 1; len <= kMaxBits; len++)
            {
                left <<= 1;
                left -= h.count[len];
                if (left < 0)
                    return left;
            }
            uint16_t offsets[kMaxBits + 1];
            offsets[1] = 0;
            for (int len = 1; len < kMaxBits; len++)
                offsets[len + 1] = static_cast<uint16_t>(offsets[len] + h.count[len]);
            for (int i = 0; i < n; i++)
                if (lengths[i] != 0)
                    h.symbol[offsets[lengths[i]]++] = static_cast<uint16_t>(i);
            return left;
        }

        // Decodes one symbol, or returns -1 (error set).
        inline int Decode(InflateState& s, const Huffman& h)
        {
            int code = 0, first = 0, index = 0;
            for (int len = 1; len <= kMaxBits; len++)
            {
                code |= static_cast<int>(Bits(s, 1));
                if (s.error != InflateError::Ok)
                    return -1;
                int count = h.count[len];
                if (code - count < first)
                    return h.symbol[index + (code - first)];
                index += count;
                first += count;
                first <<= 1;
                code <<= 1;
            }
            s.error = InflateError::BadSymbol;
            return -1;
        }

        inline void Stored(InflateState& s)
        {
            s.bitBuf = 0;
            s.bitCount = 0; // stored blocks start on a byte boundary
            if (s.inSize - s.inPos < 4)
            {
                s.error = InflateError::Truncated;
                return;
            }
            size_t len = s.in[s.inPos] | (s.in[s.inPos + 1] << 8);
            size_t nlen = s.in[s.inPos + 2] | (s.in[s.inPos + 3] << 8);
            s.inPos += 4;
            if (len != (~nlen & 0xFFFF))
            {
                s.error = InflateError::BadStoredLength;
                return;
            }
            if (s.inSize - s.inPos < len)
            {
                s.error = InflateError::Truncated;
                return;
            }
            if (s.outSize - s.outPos < len)
            {
                s.error = InflateError::OutputOverflow;
                return;
            }
            if (len != 0)
                std::memcpy(s.out + s.outPos, s.in + s.inPos, len);
            s.inPos += len;
            s.outPos += len;
        }

        inline void Codes(InflateState& s, const Huffman& lencode, const Huffman& distcode)
        {
            static constexpr uint16_t kLenBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                                      31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
            static constexpr uint8_t kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                                      2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
            static constexpr uint16_t kDistBase[30] = {1,    2,    3,    4,    5,    7,     9,     13,    17,  25,
                                                       33,   49,   65,   97,   129,  193,   257,   385,   513, 769,
                                                       1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
            static constexpr uint8_t kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                                       6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
            for (;;)
            {
                int symbol = Decode(s, lencode);
                if (symbol < 0)
                    return;
                if (symbol < 256)
                {
                    if (s.outPos >= s.outSize)
                    {
                        s.error = InflateError::OutputOverflow;
                        return;
                    }
                    s.out[s.outPos++] = static_cast<uint8_t>(symbol);
                    continue;
                }
                if (symbol == 256)
                    return;
                symbol -= 257;
                if (symbol >= 29)
                {
                    s.error = InflateError::BadSymbol;
                    return;
                }
                size_t len = kLenBase[symbol] + Bits(s, kLenExtra[symbol]);
                int distSymbol = Decode(s, distcode);
                if (distSymbol < 0)
                    return;
                if (distSymbol >= 30)
                {
                    s.error = InflateError::BadSymbol;
                    return;
                }
                size_t dist = kDistBase[distSymbol] + Bits(s, kDistExtra[distSymbol]);
                if (s.error != InflateError::Ok)
                    return;
                if (dist > s.outPos)
                {
                    s.error = InflateError::BadDistance;
                    return;
                }
                if (s.outSize - s.outPos < len)
                {
                    s.error = InflateError::OutputOverflow;
                    return;
                }
                // Byte by byte: the source may overlap the bytes being written (dist < len).
                uint8_t* dst = s.out + s.outPos;
                const uint8_t* src = dst - dist;
                for (size_t i = 0; i < len; i++)
                    dst[i] = src[i];
                s.outPos += len;
            }
        }

        inline void Fixed(InflateState& s)
        {
            Huffman lencode, distcode;
            uint8_t lengths[kMaxLitLen];
            int i = 0;
            for (; i < 144; i++)
                lengths[i] = 8;
            for (; i < 256; i++)
                lengths[i] = 9;
            for (; i < 280; i++)
                lengths[i] = 7;
            for (; i < kMaxLitLen; i++)
                lengths[i] = 8;
            Construct(lencode, lengths, kMaxLitLen);
            for (i = 0; i < kMaxDist; i++)
                lengths[i] = 5;
            Construct(distcode, lengths, kMaxDist);
            Codes(s, lencode, distcode);
        }

        inline void Dynamic(InflateState& s)
        {
            static constexpr uint8_t kOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
            int nlen = static_cast<int>(Bits(s, 5)) + 257;
            int ndist = static_cast<int>(Bits(s, 5)) + 1;
            int ncode = static_cast<int>(Bits(s, 4)) + 4;
            if (s.error != InflateError::Ok)
                return;
            if (nlen > 286 || ndist > kMaxDist)
            {
                s.error = InflateError::BadCodeLengths;
                return;
            }

            uint8_t lengths[kMaxLitLen + kMaxDist] = {};
            for (int i = 0; i < ncode; i++)
                lengths[kOrder[i]] = static_cast<uint8_t>(Bits(s, 3));
            if (s.error != InflateError::Ok)
                return;
            Huffman lencode, distcode;
            if (Construct(lencode, lengths, 19) != 0)
            {
                s.error = InflateError::BadCodeLengths;
                return;
            }

            int index = 0;
            while (index < nlen + ndist)
            {
                int symbol = Decode(s, lencode);
                if (symbol < 0)
                    return;
                if (symbol < 16)
                {
                    lengths[index++] = static_cast<uint8_t>(symbol);
                    continue;
                }
                uint8_t value = 0;
                int repeat;
                if (symbol == 16)
                {
                    if (index == 0)
                    {
                        s.error = InflateError::BadCodeLengths;
                        return;
                    }
                    value = lengths[index - 1];
                    repeat = 3 + static_cast<int>(Bits(s, 2));
                }
                else if (symbol == 17)
                {
                    repeat = 3 + static_cast<int>(Bits(s, 3));
                }
                else
                {
                    repeat = 11 + static_cast<int>(Bits(s, 7));
                }
                if (s.error != InflateError::Ok)
                    return;
                if (index + repeat > nlen + ndist)
                {
                    s.error = InflateError::BadCodeLengths;
                    return;
                }
                while (repeat-- > 0)
                    lengths[index++] = value;
            }

            // The end-of-block code must exist. An incomplete code is allowed only with one code.
            if (lengths[256] == 0)
            {
                s.error = InflateError::BadCodeLengths;
                return;
            }
            int err = Construct(lencode, lengths, nlen);
            if (err < 0 || (err > 0 && nlen - lencode.count[0] != 1))
            {
                s.error = InflateError::BadCodeLengths;
                return;
            }
            err = Construct(distcode, lengths + nlen, ndist);
            if (err < 0 || (err > 0 && ndist - distcode.count[0] != 1))
            {
                s.error = InflateError::BadCodeLengths;
                return;
            }
            Codes(s, lencode, distcode);
        }
    }

    // Decodes a raw deflate stream into dst. *written receives the number of bytes produced, also
    // on error. Input after the last block is ignored.
    inline InflateError Inflate(const uint8_t* src, size_t srcSize, uint8_t* dst, size_t dstSize, size_t* written)
    {
        detail::InflateState s{src, srcSize, 0, 0, 0, dst, dstSize, 0, InflateError::Ok};
        bool last;
        do
        {
            last = detail::Bits(s, 1) != 0;
            uint32_t type = detail::Bits(s, 2);
            if (s.error != InflateError::Ok)
                break;
            if (type == 0)
                detail::Stored(s);
            else if (type == 1)
                detail::Fixed(s);
            else if (type == 2)
                detail::Dynamic(s);
            else
                s.error = InflateError::BadBlockType;
        } while (!last && s.error == InflateError::Ok);
        if (written != nullptr)
            *written = s.outPos;
        return s.error;
    }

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
        SizeMismatch,      // stored or inflated size differs from the central directory
        CrcMismatch,
        TooLarge, // an entry is bigger than the caller allows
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

        bool IsDirectory() const { return !name.empty() && (name.back() == '/' || name.back() == '\\'); }
        // General purpose flag bit 11: the name is UTF-8 (otherwise code page 437).
        bool Utf8Name() const { return (flags & 0x0800) != 0; }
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
    }

    namespace detail
    {
        // Offset of the end of central directory record, or SIZE_MAX. It is the last 22 bytes plus
        // a comment of up to 65535 bytes.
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

    // CRC-32 of the central directory and end record. It covers every entry's name, sizes and CRC,
    // so it changes whenever the contents do; the mod cache keys on it as well as on the zip's
    // size and time (seed zips all carry the same entry times).
    inline bool ZipFingerprint(const uint8_t* data, size_t size, uint32_t& fingerprint)
    {
        using namespace detail;
        size_t endPos = FindEndRecord(data, size);
        if (endPos == SIZE_MAX)
            return false;
        uint32_t cdOffset = Read32(data + endPos + 16);
        size_t start = cdOffset <= endPos ? cdOffset : endPos;
        fingerprint = Crc32(data + start, endPos + kEndSize - start);
        return true;
    }

    // Reads the central directory of the zip in data[0, size).
    inline ZipError ReadZipDirectory(const uint8_t* data, size_t size, std::vector<ZipEntry>& entries)
    {
        using namespace detail;
        entries.clear();
        size_t endPos = FindEndRecord(data, size);
        if (endPos == SIZE_MAX)
            return ZipError::NoEndRecord;

        const uint8_t* end = data + endPos;
        uint16_t disk = Read16(end + 4);
        uint16_t cdDisk = Read16(end + 6);
        uint16_t diskEntries = Read16(end + 8);
        uint16_t totalEntries = Read16(end + 10);
        uint32_t cdSize = Read32(end + 12);
        uint32_t cdOffset = Read32(end + 16);
        if (totalEntries == 0xFFFF || cdSize == 0xFFFFFFFF || cdOffset == 0xFFFFFFFF ||
            (endPos >= 20 && Read32(data + endPos - 20) == kZip64LocatorSignature))
            return ZipError::Zip64;
        if (disk != 0 || cdDisk != 0 || diskEntries != totalEntries)
            return ZipError::MultiDisk;
        if (cdOffset > endPos || cdSize > endPos - cdOffset)
            return ZipError::BadCentralDirectory;

        size_t pos = cdOffset;
        size_t cdEnd = static_cast<size_t>(cdOffset) + cdSize;
        entries.reserve(totalEntries);
        for (uint32_t i = 0; i < totalEntries; i++)
        {
            if (cdEnd - pos < kCentralSize || Read32(data + pos) != kCentralSignature)
            {
                entries.clear();
                return ZipError::BadCentralDirectory;
            }
            const uint8_t* c = data + pos;
            size_t nameLen = Read16(c + 28);
            size_t extraLen = Read16(c + 30);
            size_t commentLen = Read16(c + 32);
            size_t recordSize = kCentralSize + nameLen + extraLen + commentLen;
            if (cdEnd - pos < recordSize || Read16(c + 34) != 0)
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

    // Extracts one entry (from ReadZipDirectory on the same data) into out, checking its size and CRC.
    inline ZipError ExtractZipEntry(const uint8_t* data, size_t size, const ZipEntry& e, std::vector<uint8_t>& out,
                                    size_t maxSize = 512u * 1024 * 1024)
    {
        using namespace detail;
        out.clear();
        if (e.flags & 0x0001)
            return ZipError::Encrypted;
        if (e.method != 0 && e.method != 8)
            return ZipError::UnsupportedMethod;
        if (e.uncompressedSize > maxSize)
            return ZipError::TooLarge;
        size_t pos = e.localHeaderOffset;
        if (pos > size || size - pos < kLocalSize || Read32(data + pos) != kLocalSignature)
            return ZipError::BadLocalHeader;
        size_t headerSize = kLocalSize + Read16(data + pos + 26) + Read16(data + pos + 28);
        if (size - pos < headerSize || size - pos - headerSize < e.compressedSize)
            return ZipError::BadLocalHeader;
        const uint8_t* src = data + pos + headerSize;

        out.resize(e.uncompressedSize);
        if (e.method == 0)
        {
            if (e.compressedSize != e.uncompressedSize)
            {
                out.clear();
                return ZipError::SizeMismatch;
            }
            if (e.uncompressedSize != 0)
                std::memcpy(out.data(), src, e.uncompressedSize);
        }
        else
        {
            size_t written = 0;
            InflateError err = Inflate(src, e.compressedSize, out.data(), out.size(), &written);
            if (err == InflateError::OutputOverflow)
            {
                out.clear();
                return ZipError::SizeMismatch;
            }
            if (err != InflateError::Ok)
            {
                out.clear();
                return ZipError::BadData;
            }
            if (written != e.uncompressedSize)
            {
                out.clear();
                return ZipError::SizeMismatch;
            }
        }
        if (Crc32(out.data(), out.size()) != e.crc)
        {
            out.clear();
            return ZipError::CrcMismatch;
        }
        return ZipError::Ok;
    }

    // Checks a zip entry name and turns it into a relative Windows path ('\' separators, no
    // trailing separator). Rejects anything that could land outside the extraction folder or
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
    // (the .cache folder, hidden files) are skipped, and so are other loose files.
    inline bool IsModName(std::wstring_view name, bool isDirectory)
    {
        if (name.empty() || name[0] == L'.')
            return false;
        return isDirectory || HasZipExtension(name);
    }

    // Cache folder name of a zip mod (the name without ".zip").
    inline std::wstring ZipCacheName(std::wstring_view zipName)
    {
        return std::wstring(HasZipExtension(zipName) ? zipName.substr(0, zipName.size() - 4) : zipName);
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
        void Build(const std::vector<ModFiles>& mods, std::vector<ModConflict>* conflicts)
        {
            _map.clear();
            for (size_t m = 0; m < mods.size(); m++)
            {
                for (const auto& file : mods[m].files)
                {
                    auto [it, inserted] = _map.try_emplace(FoldPath(file), m);
                    if (inserted || it->second == m)
                        continue;
                    if (conflicts != nullptr)
                        conflicts->push_back({file, it->second, m});
                    it->second = m;
                }
            }
        }

        // Index of the mod that provides path (relative to the mod root, any case, either slash), or -1.
        int Find(std::wstring_view path) const
        {
            auto it = _map.find(FoldPath(path));
            return it == _map.end() ? -1 : static_cast<int>(it->second);
        }

        size_t Size() const { return _map.size(); }
        bool Empty() const { return _map.empty(); }

    private:
        std::unordered_map<std::wstring, size_t> _map;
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
