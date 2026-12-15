// Tests for mod_format.h: the zip reader, entry path checks, mod load order and mod.ini.
//
// The loader inflates and checks CRCs with the game's own zlib (mods.cpp), which the tests can't
// call. They supply TestCodec instead: a table CRC-32 and a decoder for deflate streams made of
// stored blocks (BTYPE 00) only, which is what ZipWriter writes. Anything else (Huffman blocks)
// fails, as a bad stream would.
//
// Fixture (test/fixtures, found through MOD_FIXTURE_DIR):
//  * dotnet.zip: written by .NET's ZipArchive. Entries: a directory "nativePC/arc/",
//    "nativePC/arc/lines.txt" (Optimal: dynamic Huffman), "patches.dat" (Optimal: fixed Huffman),
//    "stored.txt" (NoCompression: method 0, "stored"), "empty.txt" (empty, stored) and
//    "nativePC/café.txt" (UTF-8 name flag, fixed Huffman).

#include "enhanced/mod_format.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#ifndef MOD_FIXTURE_DIR
#define MOD_FIXTURE_DIR "test/fixtures"
#endif

namespace
{
    int g_failures = 0;

    void Check(bool cond, const char* expr, int line)
    {
        if (!cond)
        {
            std::fprintf(stderr, "FAIL (line %d): %s\n", line, expr);
            ++g_failures;
        }
    }

    std::vector<uint8_t> ReadFixture(const char* name)
    {
        std::string path = std::string(MOD_FIXTURE_DIR) + "/" + name;
        std::ifstream f(path, std::ios::binary);
        if (!f)
        {
            std::fprintf(stderr, "FAIL: cannot open fixture %s\n", path.c_str());
            ++g_failures;
            return {};
        }
        return std::vector<uint8_t>(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    }

    std::vector<uint8_t> Bytes(const char* s) { return std::vector<uint8_t>(s, s + std::strlen(s)); }

    // Test data that doesn't repeat much.
    std::vector<uint8_t> Words(size_t n)
    {
        static const char* const kWords[] = {"alpha", "beta", "gamma", "delta", "nativePC", "arc",  "scene", "room",
                                             " ",     "\n",   "0",     "1",     "zz",       "q",    "\xff",  "end"};
        std::vector<uint8_t> out;
        uint32_t x = 12345;
        while (out.size() < n)
        {
            x = (x * 1103515245u + 12345u) & 0x7FFFFFFFu;
            int w = (x >> 16) & 15;
            if (w == 14)
            {
                // "\x00\xff" (strlen would stop at the NUL).
                out.push_back(0x00);
                out.push_back(0xFF);
            }
            else
            {
                out.insert(out.end(), kWords[w], kWords[w] + std::strlen(kWords[w]));
            }
        }
        out.resize(n);
        return out;
    }

    // CRC-32 (IEEE) from a table, continued from crc like zlib's crc32: the tests' stand-in for the
    // game's crc32.
    uint32_t TableCrc32(const uint8_t* data, size_t size, uint32_t crc = 0)
    {
        static const std::vector<uint32_t> table = [] {
            std::vector<uint32_t> t(256);
            for (uint32_t i = 0; i < 256; i++)
            {
                uint32_t c = i;
                for (int k = 0; k < 8; k++)
                    c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
                t[i] = c;
            }
            return t;
        }();
        crc = ~crc;
        for (size_t i = 0; i < size; i++)
            crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
        return ~crc;
    }

    // A zip in memory. Reads that touch [failFrom, end) fail, as an I/O error would.
    class MemoryZip : public enhanced::mods::ZipSource
    {
    public:
        explicit MemoryZip(std::vector<uint8_t> data) : _data(std::move(data)) {}
        uint64_t Size() const override { return _data.size(); }
        bool ReadAt(uint64_t offset, void* buffer, size_t size) const override
        {
            if (offset > _data.size() || _data.size() - offset < size || offset + size > failFrom)
                return false;
            if (size != 0)
                std::memcpy(buffer, _data.data() + offset, size);
            reads++;
            bytesRead += size;
            return true;
        }
        mutable int reads = 0;
        mutable size_t bytesRead = 0;
        uint64_t failFrom = UINT64_MAX;

    private:
        std::vector<uint8_t> _data;
    };

    // Stand-in for the game's zlib: stored deflate blocks only.
    class TestCodec : public enhanced::mods::ZipCodec
    {
    public:
        bool Inflate(const enhanced::mods::ZipSource& zip, uint64_t offset, uint32_t compressedSize, uint8_t* out,
                     size_t outSize) const override
        {
            inflates++;
            std::vector<uint8_t> in(compressedSize);
            if (!zip.ReadAt(offset, in.data(), in.size()))
                return false;
            size_t pos = 0, written = 0;
            for (;;)
            {
                if (in.size() - pos < 5 || (in[pos] & 0x06) != 0)
                    return false; // truncated, or not a stored block
                bool last = (in[pos] & 1) != 0;
                size_t len = in[pos + 1] | (in[pos + 2] << 8);
                size_t nlen = in[pos + 3] | (in[pos + 4] << 8);
                pos += 5;
                if (len != (~nlen & 0xFFFF) || in.size() - pos < len || outSize - written < len)
                    return false;
                if (len != 0)
                    std::memcpy(out + written, in.data() + pos, len);
                pos += len;
                written += len;
                if (last)
                    return written == outSize;
            }
        }
        uint32_t Crc32(uint32_t crc, const uint8_t* data, size_t size) const override { return TableCrc32(data, size, crc); }
        mutable int inflates = 0;
    };

    // Minimal zip writer for cases the fixtures don't cover. Method 8 entries hold the data in
    // stored deflate blocks (at most 65535 bytes each).
    struct ZipWriter
    {
        std::vector<uint8_t> data;
        std::vector<uint8_t> central;
        uint16_t count = 0;

        void Put16(std::vector<uint8_t>& v, uint32_t x)
        {
            v.push_back(static_cast<uint8_t>(x));
            v.push_back(static_cast<uint8_t>(x >> 8));
        }
        void Put32(std::vector<uint8_t>& v, uint32_t x)
        {
            Put16(v, x & 0xFFFF);
            Put16(v, x >> 16);
        }

        static std::vector<uint8_t> StoredDeflate(const std::vector<uint8_t>& raw)
        {
            std::vector<uint8_t> out;
            size_t pos = 0;
            do
            {
                size_t n = std::min<size_t>(raw.size() - pos, 0xFFFF);
                bool last = pos + n == raw.size();
                out.push_back(last ? 1 : 0);
                out.push_back(static_cast<uint8_t>(n));
                out.push_back(static_cast<uint8_t>(n >> 8));
                out.push_back(static_cast<uint8_t>(~n));
                out.push_back(static_cast<uint8_t>(~n >> 8));
                out.insert(out.end(), raw.begin() + pos, raw.begin() + pos + n);
                pos += n;
            } while (pos < raw.size());
            return out;
        }

        // How the local header may differ from the central record, as real zip writers do it.
        struct Local
        {
            size_t extra = 0;          // an extra field of this many bytes (the central record has none)
            bool dataDescriptor = false; // flag 0x08: zero CRC and sizes in the local header, a descriptor after the data
        };

        // (An overload rather than `Local local = {}`: GCC rejects a default argument that needs the
        // default member initializers of a class nested in one that isn't complete yet.)
        void Add(const std::string& name, const std::vector<uint8_t>& raw, uint16_t method = 0, uint16_t flags = 0)
        {
            Add(name, raw, method, flags, Local{});
        }

        void Add(const std::string& name, const std::vector<uint8_t>& raw, uint16_t method, uint16_t flags, Local local)
        {
            std::vector<uint8_t> body = method == 8 ? StoredDeflate(raw) : raw;
            uint32_t crc = TableCrc32(raw.data(), raw.size());
            uint32_t offset = static_cast<uint32_t>(data.size());
            if (local.dataDescriptor)
                flags |= 0x0008;
            Put32(data, 0x04034B50);
            Put16(data, 20);
            Put16(data, flags);
            Put16(data, method);
            Put32(data, 0);
            Put32(data, local.dataDescriptor ? 0 : crc);
            Put32(data, local.dataDescriptor ? 0 : static_cast<uint32_t>(body.size()));
            Put32(data, local.dataDescriptor ? 0 : static_cast<uint32_t>(raw.size()));
            Put16(data, static_cast<uint32_t>(name.size()));
            Put16(data, static_cast<uint32_t>(local.extra));
            data.insert(data.end(), name.begin(), name.end());
            data.insert(data.end(), local.extra, 0xEE);
            data.insert(data.end(), body.begin(), body.end());
            if (local.dataDescriptor)
            {
                Put32(data, 0x08074B50);
                Put32(data, crc);
                Put32(data, static_cast<uint32_t>(body.size()));
                Put32(data, static_cast<uint32_t>(raw.size()));
            }

            Put32(central, 0x02014B50);
            Put16(central, 20);
            Put16(central, 20);
            Put16(central, flags);
            Put16(central, method);
            Put32(central, 0);
            Put32(central, crc);
            Put32(central, static_cast<uint32_t>(body.size()));
            Put32(central, static_cast<uint32_t>(raw.size()));
            Put16(central, static_cast<uint32_t>(name.size()));
            Put16(central, 0);
            Put16(central, 0);
            Put16(central, 0);
            Put16(central, 0);
            Put32(central, 0);
            Put32(central, offset);
            central.insert(central.end(), name.begin(), name.end());
            count++;
        }

        std::vector<uint8_t> Finish(const std::string& comment = "")
        {
            std::vector<uint8_t> out = data;
            uint32_t cdOffset = static_cast<uint32_t>(out.size());
            out.insert(out.end(), central.begin(), central.end());
            Put32(out, 0x06054B50);
            Put16(out, 0);
            Put16(out, 0);
            Put16(out, count);
            Put16(out, count);
            Put32(out, static_cast<uint32_t>(central.size()));
            Put32(out, cdOffset);
            Put16(out, static_cast<uint32_t>(comment.size()));
            out.insert(out.end(), comment.begin(), comment.end());
            return out;
        }
    };

    // Reads every entry; must never crash. Returns true if all of it worked.
    bool ExtractAll(const std::vector<uint8_t>& data)
    {
        MemoryZip zip(data);
        TestCodec codec;
        std::vector<enhanced::mods::ZipEntry> entries;
        if (enhanced::mods::ReadZipDirectory(zip, entries) != enhanced::mods::ZipError::Ok)
            return false;
        bool ok = true;
        std::vector<uint8_t> out;
        for (auto& e : entries)
            if (!e.IsDirectory() && (enhanced::mods::LocateZipEntry(zip, e) != enhanced::mods::ZipError::Ok ||
                                     enhanced::mods::ReadZipEntry(zip, e, codec, out) != enhanced::mods::ZipError::Ok))
                ok = false;
        return ok;
    }
}

#define CHECK(expr) Check(static_cast<bool>(expr), #expr, __LINE__)

using namespace enhanced::mods;

void TestTestCodec()
{
    CHECK(TableCrc32(reinterpret_cast<const uint8_t*>("123456789"), 9) == 0xCBF43926u);
    CHECK(TableCrc32(nullptr, 0) == 0);

    // The stand-in decodes what ZipWriter writes, and nothing else.
    TestCodec codec;
    std::vector<uint8_t> raw = Words(70000); // two stored blocks
    MemoryZip stream(ZipWriter::StoredDeflate(raw));
    std::vector<uint8_t> out(raw.size());
    CHECK(codec.Inflate(stream, 0, static_cast<uint32_t>(stream.Size()), out.data(), out.size()));
    CHECK(out == raw);
    std::vector<uint8_t> small(raw.size() - 1);
    CHECK(!codec.Inflate(stream, 0, static_cast<uint32_t>(stream.Size()), small.data(), small.size()));
    const uint8_t fixed[] = {0x03, 0x00}; // a fixed Huffman block (an empty stream)
    MemoryZip huffman(std::vector<uint8_t>(fixed, fixed + 2));
    CHECK(!codec.Inflate(huffman, 0, 2, out.data(), 0));
}

ZipEntry* FindEntry(std::vector<ZipEntry>& entries, const char* name)
{
    for (auto& e : entries)
        if (e.name == name)
            return &e;
    return nullptr;
}

void TestDotNetZip()
{
    MemoryZip zip(ReadFixture("dotnet.zip"));
    TestCodec codec;
    std::vector<ZipEntry> entries;
    CHECK(ReadZipDirectory(zip, entries) == ZipError::Ok);
    CHECK(entries.size() == 6);
    // Two reads: the tail (here the whole small file) and the central directory.
    CHECK(zip.reads == 2);

    std::vector<uint8_t> out;
    ZipEntry* dir = FindEntry(entries, "nativePC/arc/");
    CHECK(dir != nullptr && dir->IsDirectory());

    // Huffman-coded entries go to the codec (which can't decode them, so: bad data).
    ZipEntry* lines = FindEntry(entries, "nativePC/arc/lines.txt");
    CHECK(lines != nullptr && lines->method == 8 && !lines->IsDirectory() && !lines->Stored());
    if (lines != nullptr)
    {
        CHECK(lines->uncompressedSize == 3741 && lines->compressedSize == 1122);
        CHECK(LocateZipEntry(zip, *lines) == ZipError::Ok);
        CHECK(lines->dataOffset == lines->localHeaderOffset + 30 + lines->name.size());
        int before = codec.inflates;
        CHECK(ReadZipEntry(zip, *lines, codec, out) == ZipError::BadData);
        CHECK(codec.inflates == before + 1);
        CHECK(out.empty());
        // Over the caller's size limit: not even inflated.
        CHECK(ReadZipEntry(zip, *lines, codec, out, 100) == ZipError::TooLarge);
        CHECK(codec.inflates == before + 1);
    }

    ZipEntry* stored = FindEntry(entries, "stored.txt");
    CHECK(stored != nullptr && stored->Stored());
    if (stored != nullptr)
    {
        CHECK(LocateZipEntry(zip, *stored) == ZipError::Ok);
        int before = codec.inflates;
        CHECK(ReadZipEntry(zip, *stored, codec, out) == ZipError::Ok);
        CHECK(out == Bytes("stored"));
        CHECK(codec.inflates == before);
    }

    ZipEntry* empty = FindEntry(entries, "empty.txt");
    CHECK(empty != nullptr);
    if (empty != nullptr)
    {
        CHECK(LocateZipEntry(zip, *empty) == ZipError::Ok);
        CHECK(ReadZipEntry(zip, *empty, codec, out) == ZipError::Ok);
        CHECK(out.empty());
    }

    ZipEntry* utf8 = FindEntry(entries, "nativePC/caf\xC3\xA9.txt");
    CHECK(utf8 != nullptr && utf8->Utf8Name());
    CHECK(lines == nullptr || !lines->Utf8Name());
    CHECK(FindEntry(entries, "patches.dat") != nullptr);
}

void TestBadZips()
{
    std::vector<uint8_t> data = ReadFixture("dotnet.zip");
    std::vector<ZipEntry> entries;
    TestCodec codec;

    {
        MemoryZip none(std::vector<uint8_t>{});
        CHECK(ReadZipDirectory(none, entries) == ZipError::NoEndRecord);
        MemoryZip text(Bytes("this is not a zip file at all, just some text"));
        CHECK(ReadZipDirectory(text, entries) == ZipError::NoEndRecord);
    }

    // Every truncation: the directory or an entry fails, never a crash. (dotnet.zip has Huffman
    // entries the stand-in can't decode, so this uses a zip that reads in full when whole.)
    {
        ZipWriter w;
        w.Add("nativePC/arc/a.arc", Words(3000));
        w.Add("mod.ini", Words(500), 8);
        w.Add("dd.txt", Words(200), 0, 0, {7, true});
        std::vector<uint8_t> full = w.Finish();
        CHECK(ExtractAll(full));
        int ok = 0;
        for (size_t n = 0; n < full.size(); n++)
            if (ExtractAll(std::vector<uint8_t>(full.begin(), full.begin() + n)))
                ok++;
        CHECK(ok == 0);
    }

    // I/O errors: in the tail, the directory or an entry's data.
    {
        ZipWriter w;
        w.Add("a.txt", Words(1000));
        w.Add("b.txt", Words(1000), 8);
        MemoryZip zip(w.Finish());
        zip.failFrom = zip.Size() - 1;
        CHECK(ReadZipDirectory(zip, entries) == ZipError::ReadError);
        zip.failFrom = UINT64_MAX;
        CHECK(ReadZipDirectory(zip, entries) == ZipError::Ok);
        for (auto& e : entries)
            CHECK(LocateZipEntry(zip, e) == ZipError::Ok);
        zip.failFrom = entries[0].dataOffset + 10;
        std::vector<uint8_t> out;
        CHECK(ReadZipEntry(zip, entries[0], codec, out) == ZipError::ReadError);
        CHECK(CheckStoredZipEntry(zip, entries[0], codec) == ZipError::ReadError);
        zip.failFrom = 5; // inside the first local header
        CHECK(LocateZipEntry(zip, entries[0]) == ZipError::ReadError);
        zip.failFrom = entries[1].dataOffset + 10;
        CHECK(ReadZipEntry(zip, entries[1], codec, out) == ZipError::BadData); // the codec's read failed
    }

    // A central directory larger than any real one is refused before it is read.
    {
        std::vector<uint8_t> z = data;
        size_t end = z.size() - 22;
        z[end + 15] = 0x02; // cdSize 32 MiB+
        z[end + 16] = z[end + 17] = z[end + 18] = z[end + 19] = 0; // at offset 0
        std::vector<uint8_t> big(33u * 1024 * 1024, 0);
        big.insert(big.end(), z.end() - 22, z.end());
        MemoryZip zip(big);
        CHECK(ReadZipDirectory(zip, entries) == ZipError::BadCentralDirectory);
        CHECK(zip.bytesRead < 100000);
    }

    // Every single-byte corruption: no crash.
    for (size_t i = 0; i < data.size(); i++)
    {
        std::vector<uint8_t> bad = data;
        bad[i] ^= 0xFF;
        ExtractAll(bad);
    }

    // A corrupt payload is caught by the CRC (stored) or the codec/CRC (deflate).
    for (uint16_t method : {uint16_t{0}, uint16_t{8}})
    {
        ZipWriter w;
        w.Add("a.txt", Bytes("abcdef"), method);
        std::vector<uint8_t> z = w.Finish();
        z[30 + 5 + (method == 8 ? 5 : 0)] ^= 1; // first byte of the data
        MemoryZip zip(z);
        CHECK(ReadZipDirectory(zip, entries) == ZipError::Ok);
        CHECK(LocateZipEntry(zip, entries[0]) == ZipError::Ok);
        std::vector<uint8_t> out;
        CHECK(ReadZipEntry(zip, entries[0], codec, out) == ZipError::CrcMismatch);
    }

    // Unsupported features, and a stored entry whose two sizes differ.
    {
        ZipWriter w;
        w.Add("enc.txt", Bytes("x"), 0, 0x0001);
        w.Add("bzip2.txt", Bytes("x"), 12);
        w.Add("sizes.txt", Bytes("xy"));
        std::vector<uint8_t> z = w.Finish();
        size_t sizes = z.size() - 22 - (46 + 9) + 20; // compressed size of sizes.txt in the central directory
        z[sizes] = 1;
        MemoryZip zip(z);
        CHECK(ReadZipDirectory(zip, entries) == ZipError::Ok);
        CHECK(LocateZipEntry(zip, entries[0]) == ZipError::Encrypted);
        CHECK(LocateZipEntry(zip, entries[1]) == ZipError::UnsupportedMethod);
        CHECK(LocateZipEntry(zip, entries[2]) == ZipError::SizeMismatch);
    }

    // A local header past the end, or one without its signature.
    {
        ZipWriter w;
        w.Add("a.txt", Bytes("abc"));
        std::vector<uint8_t> z = w.Finish();
        std::vector<uint8_t> moved = z;
        moved[z.size() - 22 - (46 + 5) + 42] = 0xF0; // local header offset
        MemoryZip zip(moved);
        CHECK(ReadZipDirectory(zip, entries) == ZipError::Ok);
        CHECK(LocateZipEntry(zip, entries[0]) == ZipError::BadLocalHeader);
        std::vector<uint8_t> unsigned_ = z;
        unsigned_[0] = 'X';
        MemoryZip zip2(unsigned_);
        CHECK(ReadZipDirectory(zip2, entries) == ZipError::Ok);
        CHECK(LocateZipEntry(zip2, entries[0]) == ZipError::BadLocalHeader);
    }

    // Zip64 markers.
    {
        std::vector<uint8_t> z = data;
        size_t end = z.size() - 22;
        z[end + 16] = z[end + 17] = z[end + 18] = z[end + 19] = 0xFF;
        MemoryZip zip(z);
        CHECK(ReadZipDirectory(zip, entries) == ZipError::Zip64);
    }

    // Central directory past the end record.
    {
        std::vector<uint8_t> z = data;
        size_t end = z.size() - 22;
        z[end + 12] = 0xFF; // cdSize
        z[end + 13] = 0xFF;
        MemoryZip zip(z);
        CHECK(ReadZipDirectory(zip, entries) == ZipError::BadCentralDirectory);
    }
}

void TestBuiltZip()
{
    // Stored and deflate (stored blocks) entries, a comment, and a large entry over 64 KiB.
    ZipWriter w;
    std::vector<uint8_t> big = Words(100000);
    w.Add("nativePC/arc/big.arc", big, 8);
    w.Add("readme.txt", Bytes("a small file\n"));
    w.Add("dup.txt", Bytes("first"));
    w.Add("dup.txt", Bytes("second"));
    w.Add("nativePC/arc/stored.arc", big);
    std::vector<uint8_t> z = w.Finish("a zip comment");

    MemoryZip zip(z);
    TestCodec codec;
    std::vector<ZipEntry> entries;
    CHECK(ReadZipDirectory(zip, entries) == ZipError::Ok);
    CHECK(entries.size() == 5);
    for (auto& e : entries)
        CHECK(LocateZipEntry(zip, e) == ZipError::Ok);
    std::vector<uint8_t> out;
    CHECK(ReadZipEntry(zip, entries[0], codec, out) == ZipError::Ok);
    CHECK(out == big);
    CHECK(ReadZipEntry(zip, entries[1], codec, out) == ZipError::Ok);
    CHECK(out == Bytes("a small file\n"));
    CHECK(ReadZipEntry(zip, entries[3], codec, out) == ZipError::Ok);
    CHECK(out == Bytes("second"));

    // A stored entry's data is in the zip as is, at dataOffset: what the loader reads in place.
    const ZipEntry& stored = entries[4];
    CHECK(stored.Stored() && stored.uncompressedSize == big.size());
    std::vector<uint8_t> part(1000);
    CHECK(zip.ReadAt(stored.dataOffset + 5000, part.data(), part.size()));
    CHECK(std::equal(part.begin(), part.end(), big.begin() + 5000));

    // A byte after the comment (e.g. padding) does not hide the end record.
    std::vector<uint8_t> trailing = z;
    trailing.push_back(0);
    MemoryZip padded(trailing);
    CHECK(ReadZipDirectory(padded, entries) == ZipError::Ok);
    CHECK(entries.size() == 5);

    // An empty zip.
    ZipWriter none;
    MemoryZip e(none.Finish());
    CHECK(e.Size() == 22);
    CHECK(ReadZipDirectory(e, entries) == ZipError::Ok);
    CHECK(entries.empty());

    // A long comment: the end record is still found when the zip is bigger than the tail read.
    std::vector<uint8_t> filler = Words(200000);
    ZipWriter longComment;
    longComment.Add("filler.bin", filler);
    MemoryZip lc(longComment.Finish(std::string(60000, 'c')));
    CHECK(ReadZipDirectory(lc, entries) == ZipError::Ok);
    CHECK(entries.size() == 1);
    // Only the tail and the central directory were read, not the data.
    CHECK(lc.reads == 2);
    CHECK(lc.bytesRead < 100000);
}

void TestEntryPaths()
{
    std::string out;
    CHECK(NormalizeEntryPath("nativePC/arc/scene/tr05.arc", out) && out == "nativePC\\arc\\scene\\tr05.arc");
    CHECK(NormalizeEntryPath("nativePC\\arc\\x.arc", out) && out == "nativePC\\arc\\x.arc");
    CHECK(NormalizeEntryPath("nativePC/arc/", out) && out == "nativePC\\arc");
    CHECK(NormalizeEntryPath("patches.dat", out) && out == "patches.dat");
    CHECK(NormalizeEntryPath(".hidden/a.txt", out) && out == ".hidden\\a.txt");
    CHECK(NormalizeEntryPath("console.txt", out));
    CHECK(NormalizeEntryPath("nul2.txt", out));

    const char* bad[] = {"",
                         "/",
                         "/abs.txt",
                         "\\abs.txt",
                         "C:/x.txt",
                         "C:x.txt",
                         "a/../../x.txt",
                         "..",
                         "../x",
                         "a/./b",
                         "a//b",
                         "a/b./c",
                         "a/b /c",
                         "file.txt.",
                         "file.txt ",
                         "a/b:stream",
                         "a*b",
                         "a?b",
                         "a\"b",
                         "a<b",
                         "a>b",
                         "a|b",
                         "a\tb",
                         "nul",
                         "NUL.txt",
                         "dir/con",
                         "Com1.dat",
                         "lpt9",
                         "conout$"};
    for (const char* name : bad)
    {
        bool ok = NormalizeEntryPath(name, out);
        if (ok)
            std::fprintf(stderr, "  accepted unsafe name '%s'\n", name);
        CHECK(!ok);
    }
}

void TestModNames()
{
    CHECK(IsModName(L"example.zip", false));
    CHECK(IsModName(L"EXAMPLE.ZIP", false));
    CHECK(IsModName(L"my mod", true));
    CHECK(IsModName(L"x.zip", true)); // a folder named like a zip is still a folder mod
    CHECK(!IsModName(L".cache", true));
    CHECK(!IsModName(L".hidden.zip", false));
    CHECK(!IsModName(L"readme.txt", false));
    CHECK(!IsModName(L"archive.7z", false));
    CHECK(!IsModName(L".zip", false));
    CHECK(!IsModName(L"zip", false));
    CHECK(!IsModName(L"", true));

    std::vector<std::wstring> names = {L"zeta.zip", L"Example.zip", L"alpha", L"beta", L"example", L"ALPHA2", L"10-x",
                                       L"2-x"};
    SortModNames(names);
    std::vector<std::wstring> expected = {L"10-x", L"2-x", L"alpha", L"ALPHA2", L"beta", L"example", L"Example.zip",
                                          L"zeta.zip"};
    CHECK(names == expected);

    // Names that differ only in case still sort the same way every time.
    std::vector<std::wstring> a = {L"mod", L"MOD"}, b = {L"MOD", L"mod"};
    SortModNames(a);
    SortModNames(b);
    CHECK(a == b);
}

// The mod and file a path resolves to, as "mod:file", or "none".
std::string Where(const ModIndex& index, const wchar_t* path)
{
    const ModIndex::Hit* hit = index.Lookup(path);
    return hit == nullptr ? "none" : std::to_string(hit->mod) + ":" + std::to_string(hit->file);
}

void TestModIndex()
{
    std::vector<ModFiles> mods = {
        {L"a-base", {L"nativePC\\arc\\a.arc", L"nativePC\\arc\\shared.arc", L"patches.dat", L"readme.txt"}},
        {L"b-mod.zip", {L"nativePC\\arc\\b.arc", L"NATIVEPC\\ARC\\SHARED.ARC", L"patches.dat"}},
        {L"c-last", {L"nativePC/arc/shared.arc"}},
    };
    ModIndex index;
    std::vector<ModConflict> conflicts;
    index.Build(mods, &conflicts);

    CHECK(index.Size() == 5);
    CHECK(Where(index, L"nativePC\\arc\\a.arc") == "0:0");
    CHECK(Where(index, L"nativepc/ARC/a.arc") == "0:0");
    CHECK(Where(index, L"nativePC\\arc\\b.arc") == "1:0");
    CHECK(Where(index, L"nativePC\\arc\\shared.arc") == "2:0"); // later wins
    CHECK(Where(index, L"patches.dat") == "1:2");
    CHECK(Where(index, L"readme.txt") == "0:3");
    CHECK(Where(index, L"nativePC\\arc\\missing.arc") == "none");

    CHECK(conflicts.size() == 3);
    if (conflicts.size() == 3)
    {
        CHECK(conflicts[0].path == L"NATIVEPC\\ARC\\SHARED.ARC" && conflicts[0].loser == 0 && conflicts[0].winner == 1);
        CHECK(conflicts[1].path == L"patches.dat" && conflicts[1].loser == 0 && conflicts[1].winner == 1);
        CHECK(conflicts[2].path == L"nativePC/arc/shared.arc" && conflicts[2].loser == 1 && conflicts[2].winner == 2);
    }

    // The same file listed twice by one mod (a zip with a duplicate entry) is not a conflict, and the
    // later entry is the one used, as the zip's central directory has it.
    ModIndex single;
    std::vector<ModConflict> none;
    single.Build({{L"m.zip", {L"x.txt", L"other.txt", L"X.TXT"}}}, &none);
    CHECK(none.empty());
    CHECK(Where(single, L"x.txt") == "0:2");
    CHECK(Where(single, L"other.txt") == "0:1");

    // Across mods: the later mod's entry, also when it lists the file twice.
    ModIndex both;
    both.Build({{L"a.zip", {L"x.txt"}}, {L"b.zip", {L"y.txt", L"x.txt", L"x.txt"}}}, nullptr);
    CHECK(Where(both, L"x.txt") == "1:2");

    // A dropped mod keeps its place with no files (mods.cpp): the earlier mod wins again.
    ModIndex dropped;
    dropped.Build({{L"a", {L"x.txt"}}, {L"b.zip", {}}}, nullptr);
    CHECK(Where(dropped, L"x.txt") == "0:0");

    ModIndex empty;
    empty.Build({}, nullptr);
    CHECK(empty.Empty());
    CHECK(Where(empty, L"patches.dat") == "none");
}

// Local headers that differ from the central record, as real writers make them.
void TestLocalHeaders()
{
    std::vector<uint8_t> a = Words(5000), b = Words(700), c = Words(300);
    ZipWriter w;
    w.Add("nativePC/arc/extra.arc", a, 0, 0, {64});            // an extra field only in the local header
    w.Add("descriptor.txt", b, 8, 0, {0, true});              // data descriptor, zero local sizes
    w.Add("both.arc", c, 0, 0, {9, true});
    MemoryZip zip(w.Finish());
    TestCodec codec;
    std::vector<ZipEntry> entries;
    CHECK(ReadZipDirectory(zip, entries) == ZipError::Ok);
    CHECK(entries.size() == 3);
    std::vector<uint8_t> out;
    for (auto& e : entries)
        CHECK(LocateZipEntry(zip, e) == ZipError::Ok);
    CHECK(entries[0].dataOffset == entries[0].localHeaderOffset + 30 + entries[0].name.size() + 64);
    CHECK(ReadZipEntry(zip, entries[0], codec, out) == ZipError::Ok && out == a);
    CHECK(entries[1].uncompressedSize == b.size()); // from the central directory
    CHECK(ReadZipEntry(zip, entries[1], codec, out) == ZipError::Ok && out == b);
    CHECK(ReadZipEntry(zip, entries[2], codec, out) == ZipError::Ok && out == c);
    CHECK(CheckStoredZipEntry(zip, entries[0], codec) == ZipError::Ok);
    CHECK(CheckStoredZipEntry(zip, entries[2], codec) == ZipError::Ok);
    CHECK(CheckStoredZipEntry(zip, entries[1], codec) == ZipError::UnsupportedMethod);
}

void TestStoredCrcCheck()
{
    // Over 1 MiB, so the check reads it in pieces and continues the CRC.
    std::vector<uint8_t> big = Words(2500000);
    ZipWriter w;
    w.Add("nativePC/arc/big.arc", big);
    w.Add("empty.arc", {});
    std::vector<uint8_t> z = w.Finish();
    TestCodec codec;
    std::vector<ZipEntry> entries;
    {
        MemoryZip zip(z);
        CHECK(ReadZipDirectory(zip, entries) == ZipError::Ok);
        for (auto& e : entries)
            CHECK(LocateZipEntry(zip, e) == ZipError::Ok);
        int before = zip.reads;
        CHECK(CheckStoredZipEntry(zip, entries[0], codec) == ZipError::Ok);
        CHECK(zip.reads - before == 3);
        CHECK(CheckStoredZipEntry(zip, entries[1], codec) == ZipError::Ok);
    }
    // One flipped byte near the end of the data.
    z[static_cast<size_t>(entries[0].dataOffset) + big.size() - 3] ^= 0x40;
    MemoryZip bad(z);
    CHECK(CheckStoredZipEntry(bad, entries[0], codec) == ZipError::CrcMismatch);
}

void TestModIni()
{
    auto entries = ParseIni("\xEF\xBB\xBF# comment\r\n[section]\r\nName = Example mod 5\r\n; other\r\n"
                            "start=sh03:0\nno equals\n=empty key\n  PARTNER\t= 0 \nstart=sh04:1\n");
    CHECK(entries.size() == 3);
    const std::string* name = FindIni(entries, "name");
    CHECK(name != nullptr && *name == "Example mod 5");
    const std::string* start = FindIni(entries, "start");
    CHECK(start != nullptr && *start == "sh04:1"); // last value wins
    const std::string* partner = FindIni(entries, "partner");
    CHECK(partner != nullptr && *partner == "0");
    CHECK(FindIni(entries, "description") == nullptr);
    CHECK(ParseIni("").empty());

    // Settings merge in load order; name and description stay per mod.
    ModSettings settings;
    CHECK(settings.Empty());
    settings.Add(0, ParseIni("name=base\nstart=sh03:0\nitem_box=typewriter\n"));
    settings.Add(1, ParseIni("name=later\ndescription=d\nitem_box=box\n"));
    CHECK(settings.Find("name") == nullptr);
    CHECK(settings.Find("description") == nullptr);
    const auto* box = settings.Find("item_box");
    CHECK(box != nullptr && box->value == "box" && box->mod == 1);
    const auto* s = settings.Find("start");
    CHECK(s != nullptr && s->value == "sh03:0" && s->mod == 0);
    CHECK(settings.Find("partner") == nullptr);

    // Groups come from one mod: a Solo mod (mod 0) then a Coop mod (mod 1) gives the Coop start alone.
    ModSettings grouped;
    grouped.Add(0, ParseIni("start=sh03:0\npartner=0\npartner_join=pl21:1\nitem_box=box\nallow_leave=1\n"));
    grouped.Add(1, ParseIni("start=sh13:0\nitem_box=typewriter\n"));
    const std::string* start2 = grouped.FindInGroup("start", "start");
    CHECK(start2 != nullptr && *start2 == "sh13:0");
    CHECK(grouped.FindInGroup("start", "partner") == nullptr);
    CHECK(grouped.FindInGroup("start", "partner_join") == nullptr);
    CHECK(grouped.Find("partner") != nullptr); // merged view still has it, the group view does not
    const std::string* box2 = grouped.FindInGroup("item_box", "item_box");
    CHECK(box2 != nullptr && *box2 == "typewriter");
    CHECK(grouped.FindInGroup("item_box", "allow_leave") == nullptr);
    CHECK(grouped.FindInGroup("missing", "start") == nullptr);

    // mod.ini saved as UTF-16 is recognised for the log.
    CHECK(LooksLikeUtf16(std::string("\xFF\xFEn\0a\0", 6)));
    CHECK(LooksLikeUtf16(std::string("n\0a\0m\0e\0", 8)));
    CHECK(!LooksLikeUtf16("name=x\n"));
}

int main()
{
    TestTestCodec();
    TestDotNetZip();
    TestBadZips();
    TestBuiltZip();
    TestEntryPaths();
    TestModNames();
    TestModIndex();
    TestLocalHeaders();
    TestStoredCrcCheck();
    TestModIni();

    if (g_failures == 0)
    {
        std::printf("mod_format_test: all assertions passed\n");
        return 0;
    }
    std::fprintf(stderr, "mod_format_test: %d failures\n", g_failures);
    return 1;
}
