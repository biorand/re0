// Tests for scene_format.h with small synthetic XFS files (no game data).

#include "enhanced/scene_format.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace
{
    int g_failures = 0;

#define CHECK(expr)                                                                                                    \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(expr))                                                                                                   \
        {                                                                                                              \
            std::fprintf(stderr, "FAIL (%s:%d): %s\n", __FILE__, __LINE__, #expr);                                    \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (false)

    struct Buffer
    {
        std::vector<uint8_t> data;

        void U8(uint8_t v) { data.push_back(v); }
        void U16(uint16_t v)
        {
            U8(static_cast<uint8_t>(v));
            U8(static_cast<uint8_t>(v >> 8));
        }
        void U32(uint32_t v)
        {
            U16(static_cast<uint16_t>(v));
            U16(static_cast<uint16_t>(v >> 16));
        }
        void PutU32(size_t at, uint32_t v) { std::memcpy(&data[at], &v, 4); }
        size_t Size() const { return data.size(); }
    };

    struct Prop
    {
        const char* name;
        uint8_t type;
        uint16_t size;
    };

    struct Class
    {
        uint32_t hash;
        std::vector<Prop> props;
    };

    // Writes an XFS header and schema; returns the buffer positioned at the data.
    Buffer Schema(const std::vector<Class>& classes)
    {
        // Names go at the end of the schema.
        std::string names;
        std::vector<std::vector<uint32_t>> nameOffsets;
        size_t classBytes = 0;
        for (const auto& c : classes)
            classBytes += 8 + c.props.size() * 0x18;
        size_t namesStart = classes.size() * 4 + classBytes;
        for (const auto& c : classes)
        {
            nameOffsets.emplace_back();
            for (const auto& p : c.props)
            {
                nameOffsets.back().push_back(static_cast<uint32_t>(namesStart + names.size()));
                names += p.name;
                names += '\0';
            }
        }
        uint32_t schemaSize = static_cast<uint32_t>(namesStart + names.size());

        Buffer b;
        for (char ch : std::string("XFS", 4))
            b.U8(static_cast<uint8_t>(ch));
        b.U16(15);
        b.U16(1);
        b.U32(1);
        b.U32(0);
        b.U32(static_cast<uint32_t>(classes.size()));
        b.U32(schemaSize);
        uint32_t offset = static_cast<uint32_t>(classes.size() * 4);
        for (const auto& c : classes)
        {
            b.U32(offset);
            offset += static_cast<uint32_t>(8 + c.props.size() * 0x18);
        }
        for (size_t ci = 0; ci < classes.size(); ci++)
        {
            b.U32(classes[ci].hash);
            b.U32(static_cast<uint32_t>(classes[ci].props.size()));
            for (size_t pi = 0; pi < classes[ci].props.size(); pi++)
            {
                b.U32(nameOffsets[ci][pi]);
                b.U8(classes[ci].props[pi].type);
                b.U8(0);
                b.U16(classes[ci].props[pi].size);
                for (int k = 0; k < 4; k++)
                    b.U32(0);
            }
        }
        for (char ch : names)
            b.U8(static_cast<uint8_t>(ch));
        return b;
    }

    // Object header; returns the position of the size field to patch with EndObject.
    size_t BeginObject(Buffer& b, uint16_t cls, uint16_t id)
    {
        b.U16(static_cast<uint16_t>(cls << 1 | 1));
        b.U16(id);
        size_t at = b.Size();
        b.U32(0);
        return at;
    }

    void EndObject(Buffer& b, size_t sizeAt)
    {
        b.PutU32(sizeAt, static_cast<uint32_t>(b.Size() - sizeAt));
    }

    const std::vector<Class> kClasses = {
        {0x0B2FACE7, {{"mQuality", 6, 4}, {"mTrans", 0x23, 12}, {"mCameraList", 1, 4}, {"mEntry", 1, 4}}},
        {0x71134D41, {{"mAutoDelete", 3, 1}, {"mpArray", 2, 4}}},
        {0x42890DA7, {{"trans0", 0x23, 12}, {"rot0", 0x23, 12}}},
    };

    void Container(Buffer& b, uint16_t& id, int count)
    {
        size_t c = BeginObject(b, 1, id++);
        b.U32(1); // mAutoDelete
        b.U8(1);
        b.U32(static_cast<uint32_t>(count)); // mpArray
        for (int i = 0; i < count; i++)
        {
            size_t e = BeginObject(b, 2, id++);
            b.U32(1);
            for (int k = 0; k < 3; k++)
                b.U32(0);
            b.U32(1);
            for (int k = 0; k < 3; k++)
                b.U32(0);
            EndObject(b, e);
        }
        EndObject(b, c);
    }

    std::vector<uint8_t> Scene(int cameras, int entries)
    {
        Buffer b = Schema(kClasses);
        uint16_t id = 0;
        size_t root = BeginObject(b, 0, id++);
        b.U32(1); // mQuality
        b.U32(2);
        b.U32(1); // mTrans
        for (int k = 0; k < 3; k++)
            b.U32(0);
        b.U32(1); // mCameraList
        Container(b, id, cameras);
        b.U32(1); // mEntry
        Container(b, id, entries);
        EndObject(b, root);
        return b.data;
    }

    int Count(const std::vector<uint8_t>& data)
    {
        return enhanced::scene::EntryCount(data.data(), data.size());
    }
}

int main()
{
    CHECK(Count(Scene(3, 1)) == 1);
    CHECK(Count(Scene(0, 10)) == 10);
    CHECK(Count(Scene(8, 4)) == 4);

    // Truncated anywhere: never reads past the end, returns -1 or a count.
    auto good = Scene(2, 3);
    for (size_t n = 0; n < good.size(); n++)
    {
        std::vector<uint8_t> cut(good.begin(), good.begin() + n);
        int c = Count(cut);
        CHECK(c == -1 || c == 3);
    }

    // Bad magic, version and class count.
    auto bad = good;
    bad[0] = 'Y';
    CHECK(Count(bad) == -1);
    bad = good;
    bad[4] = 14;
    CHECK(Count(bad) == -1);
    bad = good;
    std::memset(&bad[0x10], 0xFF, 4);
    CHECK(Count(bad) == -1);

    // A null object where the camera list should be.
    bad = Scene(1, 2);
    {
        size_t schemaSize;
        uint32_t s;
        std::memcpy(&s, &bad[0x14], 4);
        schemaSize = s;
        // Root object starts at 0x18 + schemaSize; its mCameraList object header follows
        // mQuality (8 bytes), mTrans (16 bytes) and the camera count (4 bytes), after the 8-byte root header.
        size_t camera = 0x18 + schemaSize + 8 + 8 + 16 + 4;
        bad[camera] = 0;
        CHECK(Count(bad) == -1);
    }

    // No mEntry property at all.
    {
        std::vector<Class> classes = {{0x0B2FACE7, {{"mQuality", 6, 4}}}};
        Buffer b = Schema(classes);
        size_t root = BeginObject(b, 0, 0);
        b.U32(1);
        b.U32(2);
        EndObject(b, root);
        CHECK(Count(b.data) == -1);
    }

    // Null buffer and schemaSize smaller than classCount * 4.
    CHECK(enhanced::scene::EntryCount(nullptr, 0) == -1);
    CHECK(enhanced::scene::EntryCount(nullptr, 64) == -1);
    {
        bad = good;
        std::memcpy(&bad[0x14], "\x0B\x00\x00\x00", 4); // 11 < 3 * 4
        CHECK(Count(bad) == -1);
        std::memset(&bad[0x14], 0, 4);
        CHECK(Count(bad) == -1);
    }

    // Helper to read a little-endian u32 from a test buffer.
    auto getU32 = [](const std::vector<uint8_t>& v, size_t at) {
        uint32_t out = 0;
        std::memcpy(&out, &v[at], 4);
        return out;
    };
    auto putU32 = [](std::vector<uint8_t>& v, size_t at, uint32_t val) { std::memcpy(&v[at], &val, 4); };

    // Malformed classOffset values: 32-bit wraparound and out-of-schema offsets.
    {
        const uint32_t schemaSize = getU32(good, 0x14);
        const uint32_t badOffsets[] = {
            0xFFFFFFE8u, // 0x18 + classOffset == 0 on 32-bit
            0xFFFFFFE4u, // 0x18 + classOffset + 4 == 0 on 32-bit
            0xFFFFFFE0u, // 0x18 + classOffset + 8 == 0 on 32-bit
            0xFFFFFFFFu,
            schemaSize,
            schemaSize - 4, // < 8 bytes remaining in schema
        };
        for (uint32_t off : badOffsets)
        {
            // Root class (class 0) offset at 0x18.
            bad = good;
            putU32(bad, 0x18, off);
            CHECK(Count(bad) == -1);

            // Nested mEntry container class (class 1) offset at 0x1C.
            bad = good;
            putU32(bad, 0x1C, off);
            CHECK(Count(bad) == -1);
        }
    }

    // Malformed propCount overflowing past schemaSize (including into object data).
    {
        const uint32_t schemaSize = getU32(good, 0x14);
        const uint32_t class0Off = getU32(good, 0x18);
        const uint32_t class1Off = getU32(good, 0x1C);
        const uint32_t class0Overflow = (schemaSize - class0Off - 8) / 0x18 + 1;
        const uint32_t class1Overflow = (schemaSize - class1Off - 8) / 0x18 + 1;

        bad = good;
        putU32(bad, 0x18 + class0Off + 4, class0Overflow);
        CHECK(Count(bad) == -1);

        bad = good;
        putU32(bad, 0x18 + class0Off + 4, 0x7FFFu);
        CHECK(Count(bad) == -1);

        bad = good;
        putU32(bad, 0x18 + class1Off + 4, class1Overflow);
        CHECK(Count(bad) == -1);

        bad = good;
        putU32(bad, 0x18 + class1Off + 4, 0x7FFFu);
        CHECK(Count(bad) == -1);
    }

    // Malformed nameOffset values: 32-bit wraparound, past schemaSize, and straddling schema end.
    {
        const uint32_t schemaSize = getU32(good, 0x14);
        const uint32_t class0Off = getU32(good, 0x18);
        const size_t prop0Def = 0x18 + class0Off + 8;             // mQuality (skipped before mEntry)
        const size_t prop3Def = 0x18 + class0Off + 8 + 3 * 0x18;  // mEntry

        const uint32_t badNameOffsets[] = {
            0xFFFFFFE8u, // 0x18 + nameOffset == 0 on 32-bit
            0xFFFFFFFFu,
            schemaSize,
            schemaSize + 8,
        };
        for (uint32_t off : badNameOffsets)
        {
            bad = good;
            putU32(bad, prop0Def, off);
            CHECK(Count(bad) == -1);

            bad = good;
            putU32(bad, prop3Def, off);
            CHECK(Count(bad) == -1);
        }

        // Put "mEntry\0" in trailing bytes past schemaSize and point prop 0's nameOffset there.
        bad = good;
        const size_t fakeNamePos = bad.size();
        for (char ch : std::string("mEntry", 7))
            bad.push_back(static_cast<uint8_t>(ch));
        putU32(bad, prop0Def, static_cast<uint32_t>(fakeNamePos - 0x18));
        CHECK(Count(bad) == -1);

        // NameIs must reject strings that cross schemaEnd into object data.
        const uint8_t buf[] = {'X', 'F', 'S', '\0', 'm', 'E', 'n', 't', 'r', 'y', '\0'};
        enhanced::scene::detail::Reader r{buf, sizeof(buf)};
        CHECK(r.NameIs(4, sizeof(buf), "mEntry"));
        CHECK(!r.NameIs(4, 10, "mEntry")); // NUL byte is at index 10 == limit
        CHECK(!r.NameIs(4, 7, "mEntry"));  // straddles limit
    }

    // Nested object whose size exceeds its enclosing root object's end (even within file size).
    {
        bad = Scene(1, 2);
        const uint32_t schemaSize = getU32(bad, 0x14);
        const size_t cameraObj = 0x18 + schemaSize + 8 + 8 + 16 + 4;
        const uint32_t origCamSize = getU32(bad, cameraObj + 4);
        // Append trailing space so objSize fits in the file buffer, only exceeding root's end.
        bad.resize(bad.size() + 64, 0);
        putU32(bad, cameraObj + 4, origCamSize + 32);
        CHECK(Count(bad) == -1);
    }

    // 32-bit count * elementSize multiplication overflow in skipped property.
    {
        bad = Scene(1, 2);
        const uint32_t schemaSize = getU32(bad, 0x14);
        const size_t qualityCountAt = 0x18 + schemaSize + 8; // mQuality count (elementSize = 4)
        putU32(bad, qualityCountAt, 0x40000001u);            // 0x40000001 * 4 wraps to 4 in 32-bit
        CHECK(Count(bad) == -1);
    }

    if (g_failures == 0)
        std::printf("scene_format_test: all passed\n");
    return g_failures == 0 ? 0 : 1;
}
