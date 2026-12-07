#pragma once

// Zero-dependency debug warp syntax parsing and mEntry bounds validation for re0hd.exe (Jan 28 2025).

#include <cerrno>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace biorand
{
    inline constexpr int kStageCount = 11;
    inline constexpr int kGameplayRoomCount = 175; // 0xAF, matches SCENE_LAST = 0xAE (0..174)
    inline constexpr int kRoomCount = 0x163;        // 355, total slots across all 11 stages (0..0x162)
    inline constexpr int kMaxSceneEntries = 16;     // cScene mEntry fixed buffer capacity

    inline constexpr const char* kStageCodes[kStageCount] = {
        "tr", "sh", "dm", "ch", "bt", "pl", "dt", "ds", "dd", "dc", "dp",
    };

    inline constexpr int kStageBaseRoomIndex[kStageCount] = {
        0, 36, 86, 99, 132, 141, 175, 205, 231, 239, 274,
    };

    // Number of mEntry spawn records in each gameplay room's .bscn (rSceneInfo).
    // 0 indicates a room slot with no nativePC/arc/scene/<room>.arc.
    inline constexpr uint8_t kGameplayRoomEntryCounts[kGameplayRoomCount] = {
        // tr (0..35)
        3, 2, 6, 2, 1, 1, 4, 3, 6, 3, 2, 4, 4, 1, 3, 5, // tr00..tr0f
        5, 2, 0, 0, 0, 5, 2, 0, 4, 0, 1, 5, 1, 1, 4, 5, // tr10..tr1f
        4, 4, 5, 0,                                     // tr20..tr23
        // sh (36..85)
        10, 3, 1, 1, 3, 1, 3, 4, 2, 3, 9, 4, 3, 1, 4, 1, // sh00..sh0f
        1, 3, 1, 1, 1, 2, 4, 3, 1, 1, 1, 1, 3, 6, 3, 2,  // sh10..sh1f
        6, 0, 4, 4, 4, 1, 1, 3, 2, 9, 5, 0, 0, 0, 3, 4,  // sh20..sh2f
        3, 3,                                            // sh30..sh31
        // dm (86..98)
        3, 2, 3, 2, 5, 2, 1, 1, 1, 3, 3, 2, 3,           // dm00..dm0c
        // ch (99..131)
        5, 4, 2, 6, 8, 4, 3, 1, 2, 1, 1, 2, 1, 2, 4, 1, // ch00..ch0f
        5, 4, 0, 3, 6, 3, 0, 4, 4, 4, 0, 2, 1, 1, 0, 2, // ch10..ch1f
        1,                                              // ch20
        // bt (132..140)
        3, 2, 7, 1, 1, 3, 2, 3, 4, // bt00..bt08
        // pl (141..174)
        3, 2, 1, 3, 3, 2, 2, 2, 0, 2, 2, 2, 2, 2, 2, 4, // pl00..pl0f
        3, 1, 1, 6, 3, 3, 2, 4, 5, 1, 2, 2, 0, 1, 2, 2, // pl10..pl1f
        1, 2,                                           // pl20..pl21
    };

    static_assert(sizeof(kGameplayRoomEntryCounts) == kGameplayRoomCount);

    struct VariantMaxEntryOverride
    {
        int room;
        uint8_t maxEntries;
    };

    // Base rooms whose bgchange.bct2 variants have MORE mEntry records than the base room:
    //   tr07 (7): base 3 -> tr1f (31) has 5 (flag 64)
    //   sh07 (43): base 4 -> sh20 (68) has 6 (flag 129)
    // Parse-time validation permits entries up to maxEntries across variants, while
    // runtime validation checks the active resolved variant's exact entry count.
    inline constexpr VariantMaxEntryOverride kVariantMaxEntryOverrides[] = {
        {7, 5},
        {43, 6},
    };

    struct WarpTarget
    {
        int room = -1;
        int entry = 0;
    };

    enum class WarpValidationError
    {
        Ok = 0,
        InvalidRoom,
        DemoRoom,
        NoSceneData,
        EntryOutOfRange,
    };

    struct WarpValidationResult
    {
        WarpValidationError error = WarpValidationError::Ok;
        int requestedRoom = -1;
        int resolvedRoom = -1;
        int requestedEntry = 0;
        uint8_t validEntryCount = 0;

        bool Ok() const { return error == WarpValidationError::Ok; }
    };

    namespace detail
    {
        inline char AsciiLower(char c)
        {
            return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        }

        inline int HexDigitValue(char c)
        {
            if (c >= '0' && c <= '9')
                return c - '0';
            const char lc = AsciiLower(c);
            if (lc >= 'a' && lc <= 'f')
                return 10 + (lc - 'a');
            return -1;
        }
    } // namespace detail

    // Formats room index as "tr05", "pl11", "dc12", etc. Out of range: "#<index>".
    inline void FormatWarpRoomCode(int index, char (&out)[16])
    {
        if (index >= 0 && index < kRoomCount)
        {
            for (int s = kStageCount - 1; s >= 0; --s)
            {
                if (index >= kStageBaseRoomIndex[s])
                {
                    std::snprintf(out, sizeof(out), "%.2s%02x", kStageCodes[s], index - kStageBaseRoomIndex[s]);
                    return;
                }
            }
        }
        std::snprintf(out, sizeof(out), "#%d", index);
    }

    // Parses a room code ("tr05", "sh1e") or numeric index ("5", "0x24"). Returns -1 if invalid.
    inline int ParseRoomSpec(const char* s)
    {
        if (s == nullptr || s[0] == '\0')
            return -1;

        if (s[0] >= '0' && s[0] <= '9')
        {
            errno = 0;
            char* end = nullptr;
            const long long v = std::strtoll(s, &end, 0);
            if (errno == ERANGE || end == s || *end != '\0' || v < 0 || v >= kRoomCount)
                return -1;
            return static_cast<int>(v);
        }

        if (std::strlen(s) != 4)
            return -1;

        const int hi = detail::HexDigitValue(s[2]);
        const int lo = detail::HexDigitValue(s[3]);
        if (hi < 0 || lo < 0)
            return -1;
        const int hex = (hi << 4) | lo;

        const char c0 = detail::AsciiLower(s[0]);
        const char c1 = detail::AsciiLower(s[1]);
        for (int st = 0; st < kStageCount; ++st)
        {
            if (kStageCodes[st][0] != c0 || kStageCodes[st][1] != c1)
                continue;
            const int index = kStageBaseRoomIndex[st] + hex;
            const int next = st + 1 < kStageCount ? kStageBaseRoomIndex[st + 1] : kRoomCount;
            return index < next ? index : -1;
        }
        return -1;
    }

    // Parses "<room>[:<entry>]" syntax. Defaults omitted entry to 0.
    // Explicit non-negative entries >= 16 are accepted here so validation can report room-specific bounds.
    inline bool ParseWarpSpec(const char* s, WarpTarget& outWarp)
    {
        if (s == nullptr)
            return false;

        char roomBuf[32];
        const char* colon = std::strchr(s, ':');
        const size_t len = colon != nullptr ? static_cast<size_t>(colon - s) : std::strlen(s);
        if (len == 0 || len >= sizeof(roomBuf))
            return false;

        std::memcpy(roomBuf, s, len);
        roomBuf[len] = '\0';

        const int room = ParseRoomSpec(roomBuf);
        if (room < 0)
            return false;

        int entry = 0;
        if (colon != nullptr)
        {
            const char* entryStr = colon + 1;
            if (entryStr[0] < '0' || entryStr[0] > '9')
                return false;

            errno = 0;
            char* end = nullptr;
            const long long parsed = std::strtoll(entryStr, &end, 0);
            if (errno == ERANGE || end == entryStr || *end != '\0' || parsed < 0 || parsed > INT_MAX)
                return false;
            entry = static_cast<int>(parsed);
        }

        outWarp.room = room;
        outWarp.entry = entry;
        return true;
    }

    inline uint8_t GetRoomEntryCount(int room)
    {
        if (room < 0 || room >= kGameplayRoomCount)
            return 0;
        return kGameplayRoomEntryCounts[room];
    }

    inline uint8_t GetMaxPossibleEntryCount(int room)
    {
        if (room < 0 || room >= kGameplayRoomCount)
            return 0;
        uint8_t maxCount = kGameplayRoomEntryCounts[room];
        for (const auto& ov : kVariantMaxEntryOverrides)
        {
            if (ov.room == room && ov.maxEntries > maxCount)
                maxCount = ov.maxEntries;
        }
        return maxCount;
    }

    // Parse-time validation before game state (bgchange flags) exists.
    inline WarpValidationResult ValidateWarpStatic(int room, int entry)
    {
        WarpValidationResult res{};
        res.requestedRoom = room;
        res.resolvedRoom = room;
        res.requestedEntry = entry;

        if (room < 0 || room >= kRoomCount)
        {
            res.error = WarpValidationError::InvalidRoom;
            return res;
        }
        if (room >= kGameplayRoomCount)
        {
            res.error = WarpValidationError::DemoRoom;
            return res;
        }

        const uint8_t maxCount = GetMaxPossibleEntryCount(room);
        res.validEntryCount = maxCount;
        if (maxCount == 0)
        {
            res.error = WarpValidationError::NoSceneData;
            return res;
        }
        if (entry < 0 || entry >= static_cast<int>(maxCount) || entry >= kMaxSceneEntries)
        {
            res.error = WarpValidationError::EntryOutOfRange;
            return res;
        }

        res.error = WarpValidationError::Ok;
        return res;
    }

    // Runtime validation against the active bgchange-resolved room.
    inline WarpValidationResult ValidateWarpRuntime(int requestedRoom, int resolvedRoom, int entry)
    {
        WarpValidationResult res{};
        res.requestedRoom = requestedRoom;
        res.resolvedRoom = resolvedRoom;
        res.requestedEntry = entry;

        if (requestedRoom < 0 || requestedRoom >= kRoomCount || resolvedRoom < 0 || resolvedRoom >= kRoomCount)
        {
            res.error = WarpValidationError::InvalidRoom;
            return res;
        }
        if (requestedRoom >= kGameplayRoomCount || resolvedRoom >= kGameplayRoomCount)
        {
            res.error = WarpValidationError::DemoRoom;
            return res;
        }

        const uint8_t count = GetRoomEntryCount(resolvedRoom);
        res.validEntryCount = count;
        if (count == 0)
        {
            res.error = WarpValidationError::NoSceneData;
            return res;
        }
        if (entry < 0 || entry >= static_cast<int>(count) || entry >= kMaxSceneEntries)
        {
            res.error = WarpValidationError::EntryOutOfRange;
            return res;
        }

        res.error = WarpValidationError::Ok;
        return res;
    }

    inline void FormatWarpValidationError(const WarpValidationResult& result, char (&out)[160])
    {
        char reqCode[16];
        char resCode[16];
        FormatWarpRoomCode(result.requestedRoom, reqCode);
        FormatWarpRoomCode(result.resolvedRoom, resCode);
        const bool hasVariant =
            result.resolvedRoom != result.requestedRoom && result.resolvedRoom >= 0 && result.resolvedRoom < kRoomCount;

        switch (result.error)
        {
        case WarpValidationError::Ok:
            std::snprintf(out, sizeof(out), "ok");
            return;

        case WarpValidationError::InvalidRoom:
            if (result.requestedRoom < 0 || result.requestedRoom >= kRoomCount)
                std::snprintf(out, sizeof(out), "unknown room %s", reqCode);
            else
                std::snprintf(out, sizeof(out), "invalid variant room %s for %s", resCode, reqCode);
            return;

        case WarpValidationError::DemoRoom:
            if (result.requestedRoom >= kGameplayRoomCount)
            {
                std::snprintf(out, sizeof(out),
                              "%s is a demo/cutscene room (id %d >= %d; changeRoom requires 0..%d)",
                              reqCode, result.requestedRoom, kGameplayRoomCount, kGameplayRoomCount - 1);
            }
            else
            {
                std::snprintf(out, sizeof(out),
                              "%s resolved to demo/cutscene room %s (id %d >= %d)",
                              reqCode, resCode, result.resolvedRoom, kGameplayRoomCount);
            }
            return;

        case WarpValidationError::NoSceneData:
            if (hasVariant)
                std::snprintf(out, sizeof(out), "variant %s (from %s) has no scene data (0 entries)", resCode, reqCode);
            else
                std::snprintf(out, sizeof(out), "room %s has no scene data (0 entries)", reqCode);
            return;

        case WarpValidationError::EntryOutOfRange:
        {
            const unsigned count = static_cast<unsigned>(result.validEntryCount);
            if (count == 0)
            {
                std::snprintf(out, sizeof(out), "entry %d out of range for %s (0 entries)",
                              result.requestedEntry, hasVariant ? resCode : reqCode);
                return;
            }
            if (hasVariant)
            {
                if (count == 1)
                {
                    std::snprintf(out, sizeof(out),
                                  "entry %d out of range for variant %s of %s (1 entry; valid entry: 0)",
                                  result.requestedEntry, resCode, reqCode);
                }
                else
                {
                    std::snprintf(out, sizeof(out),
                                  "entry %d out of range for variant %s of %s (%u entries; valid entries: 0..%u)",
                                  result.requestedEntry, resCode, reqCode, count, count - 1u);
                }
                return;
            }
            if (result.validEntryCount > GetRoomEntryCount(result.requestedRoom))
            {
                std::snprintf(out, sizeof(out),
                              "entry %d out of range for %s (max %u entries across variants; valid entries: 0..%u)",
                              result.requestedEntry, reqCode, count, count - 1u);
                return;
            }
            if (count == 1)
            {
                std::snprintf(out, sizeof(out),
                              "entry %d out of range for %s (1 entry; valid entry: 0)",
                              result.requestedEntry, reqCode);
            }
            else
            {
                std::snprintf(out, sizeof(out),
                              "entry %d out of range for %s (%u entries; valid entries: 0..%u)",
                              result.requestedEntry, reqCode, count, count - 1u);
            }
            return;
        }
        }
        std::snprintf(out, sizeof(out), "unknown warp validation error");
    }
} // namespace biorand
