#pragma once

// Reads the number of entry points (mEntry) from a room's .bscn (rSceneInfo, an XFS v15 file).
// Header-only and free of Windows APIs so that it can be unit tested.
//
// XFS layout (little-endian), as far as needed here:
//   0x00 "XFS\0", u16 version (15), u16 minor, u32, u32, u32 classCount, u32 schemaSize
//   0x18 u32 classOffsets[classCount] (relative to 0x18); each class:
//        u32 typeHash, u32 propCount (low 15 bits), then propCount x 0x18-byte properties:
//        u32 nameOffset (relative to 0x18), u8 type, u8 attr, u16 elementSize, 16 bytes unused
//   0x18 + schemaSize: the root object.
// An object is u16 (classIndex << 1 | 1), u16 id, u32 size (counted from the size field), then its
// properties in class order. Each property is u32 count followed by count elements: nested
// objects for types 1 and 2 (class, class ref), elementSize bytes each otherwise.
//
// rSceneInfo.mEntry is one container object (mAutoDelete, mpArray); mpArray's count is the
// number of entry points (1..10 in the shipped rooms). The game copies at most 16.

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace enhanced::scene
{
    namespace detail
    {
        struct Reader
        {
            const uint8_t* data;
            size_t size;

            bool U16(size_t at, uint16_t& v) const
            {
                if (at > size || size - at < 2)
                    return false;
                std::memcpy(&v, data + at, 2);
                return true;
            }

            bool U32(size_t at, uint32_t& v) const
            {
                if (at > size || size - at < 4)
                    return false;
                std::memcpy(&v, data + at, 4);
                return true;
            }

            // Name of a property, compared without copying. Names are NUL-terminated.
            bool NameIs(size_t at, size_t limit, const char* name) const
            {
                size_t n = std::strlen(name);
                if (limit > size || at > limit || limit - at < n + 1)
                    return false;
                return std::memcmp(data + at, name, n) == 0 && data[at + n] == 0;
            }
        };

        constexpr uint32_t kMaxClasses = 256;
        constexpr int kMaxDepth = 4;

        // Header of the object at pos. Returns false if malformed or null.
        inline bool ObjectHeader(const Reader& r, size_t pos, size_t limit, uint32_t classCount, uint32_t& cls,
                                 size_t& body, size_t& end)
        {
            if (limit > r.size || pos > limit || limit - pos < 8)
                return false;
            uint16_t word;
            uint32_t objSize;
            if (!r.U16(pos, word) || !r.U32(pos + 4, objSize))
                return false;
            if ((word & 1) == 0)
                return false;
            cls = word >> 1;
            if (cls >= classCount || objSize < 4 || objSize > limit - (pos + 4))
                return false;
            body = pos + 8;
            end = pos + 4 + objSize;
            return true;
        }

        // Walks the object at pos to the property path[0]; returns that property's element count
        // (last path element) or descends into its single nested object.
        inline int64_t Find(const Reader& r, size_t schema, size_t schemaSize, uint32_t classCount, size_t pos,
                            size_t limit, const char* const* path, int depth)
        {
            if (depth >= kMaxDepth)
                return -1;
            uint32_t cls;
            size_t p, end;
            if (!ObjectHeader(r, pos, limit, classCount, cls, p, end))
                return -1;
            uint32_t classOffset, propCount;
            if (!r.U32(schema + static_cast<size_t>(cls) * 4, classOffset))
                return -1;
            if (classOffset > schemaSize || schemaSize - classOffset < 8)
                return -1;
            if (!r.U32(schema + classOffset + 4, propCount))
                return -1;
            propCount &= 0x7FFF;
            size_t propsBytes = static_cast<size_t>(propCount) * 0x18;
            if (propsBytes > schemaSize - classOffset - 8)
                return -1;
            size_t props = schema + classOffset + 8;
            size_t schemaEnd = schema + schemaSize;
            for (uint32_t i = 0; i < propCount; i++)
            {
                size_t def = props + static_cast<size_t>(i) * 0x18;
                uint32_t nameOffset;
                uint16_t elementSize;
                if (!r.U32(def, nameOffset) || !r.U16(def + 6, elementSize))
                    return -1;
                if (nameOffset >= schemaSize)
                    return -1;
                uint8_t type = r.data[def + 4];
                uint32_t count;
                if (end - p < 4 || !r.U32(p, count))
                    return -1;
                p += 4;
                bool isObject = type == 1 || type == 2;
                if (r.NameIs(schema + nameOffset, schemaEnd, path[0]))
                {
                    if (path[1] == nullptr)
                        return count;
                    if (!isObject || count != 1)
                        return -1;
                    return Find(r, schema, schemaSize, classCount, p, end, path + 1, depth + 1);
                }
                if (isObject)
                {
                    for (uint32_t k = 0; k < count; k++)
                    {
                        uint32_t c;
                        size_t b, e;
                        if (!ObjectHeader(r, p, end, classCount, c, b, e))
                            return -1;
                        p = e;
                    }
                }
                else
                {
                    uint64_t skip = static_cast<uint64_t>(count) * elementSize;
                    if (skip > end - p)
                        return -1;
                    p += static_cast<size_t>(skip);
                }
                if (p > end)
                    return -1;
            }
            return -1;
        }
    }

    // Number of mEntry records in a .bscn file, or -1 if the file can't be read.
    inline int EntryCount(const uint8_t* data, size_t size)
    {
        if (data == nullptr)
            return -1;
        detail::Reader r{data, size};
        uint16_t version;
        uint32_t classCount, schemaSize;
        if (size < 0x18 || std::memcmp(data, "XFS\0", 4) != 0 || !r.U16(4, version) || version != 15 ||
            !r.U32(0x10, classCount) || !r.U32(0x14, schemaSize))
            return -1;
        if (classCount == 0 || classCount > detail::kMaxClasses || schemaSize > size - 0x18 ||
            schemaSize < static_cast<size_t>(classCount) * 4)
            return -1;
        static const char* const path[] = {"mEntry", "mpArray", nullptr};
        int64_t n = detail::Find(r, 0x18, schemaSize, classCount, 0x18 + schemaSize, size, path, 0);
        return n >= 0 && n <= 0xFFFF ? static_cast<int>(n) : -1;
    }
}
