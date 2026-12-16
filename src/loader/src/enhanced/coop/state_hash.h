#pragma once

// Desync detection for co-op state sync: block hashes, the comparison and its rules.
//
// Hash: FNV-1a 64 (net::Fnv1a64: offset 0xCBF29CE484222325, prime 0x100000001B3, byte at a time),
// seeded per block kind so equal bytes in different blocks don't collide by construction. The
// blocks are small (flags 0x11C, a bag 0x44, a room a few KiB) and hashed every 2 s, so speed is
// not an issue; FNV-1a is already used for the mods hash and is trivial to reproduce in tools.
//
// Rules (DesyncDetector):
//  * Rate: each side sends StateHashes every intervalMs (2 s), on the reliable channel.
//  * Quiescence: the receiver compares only if the sender had received every sync message the
//    receiver sent before (hashes.recvCount == my sentCount) and the receiver has received every
//    message the sender sent before the hashes (hashes.sentCount == my recvCount; always true on
//    the ordered channel). Both sides then hash the same history, so a difference is real.
//    Flags and bags are hashed from the sync shadows (the state the sync layer has seen and
//    applied), not from game memory, so a change the game made after the last diff can't cause a
//    false alarm.
//  * Hysteresis: a block must differ in `confirmations` (2) comparisons in a row before it is
//    resynced, and a block is not resynced again within cooldownMs.
//  * Who fixes it: the block's authority (flags, save: host; bag, HP: the PC controlling that
//    character; room: the room's owner) sends a ResyncBlock; the other side sends a ResyncRequest.

#include "sync_format.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <vector>

namespace enhanced::coop::sync
{
    inline uint64_t StateHash(BlockKind kind, const void* data, size_t size)
    {
        uint8_t seed = static_cast<uint8_t>(kind);
        return net::Fnv1a64(data, size, net::Fnv1a64(&seed, 1));
    }

    inline uint64_t HashFlags(const uint8_t* bits) { return StateHash(BlockKind::Flags, bits, kFlagBytes); }
    inline uint64_t HashBag(const BagData& bag) { return StateHash(BlockKind::Bag, bag.bytes.data(), kBagDataBytes); }

    // Node bytes left out of the room hash: record +0x44..+0x4F (node +0x4C..+0x57), a unit matrix
    // row written when a room is stored. The save record doesn't restore it, so right after a join
    // the locfix nodes of ~37 rooms differed only there (in game, Jan 28 2025).
    inline constexpr size_t kNodeUnhashedBegin = 0x4C;
    inline constexpr size_t kNodeUnhashedEnd = 0x58;

    // The record's pos[3] and rot[3] (node +0x28..+0x3F) are hashed rounded. A store (saveRoomOnExit) writes them
    // back from the live unit, and that round trip isn't exact: a dropped item's yaw came back one ulp off on the PC
    // that spawned it from the node (-pi/2 as 0xBFC90FD9, the dropper's 0xBFC90FDA), and after a join tr08's fixed
    // objects (nodes 1004-1006) were a few ulps off and had -0.0 for 0.0. Each was a room resync (one per drop, one
    // tr08 per join; in game, 15 Dec 2026). Rounded to 8 mantissa bits fewer (2^-15 of the value: 0.016 units at
    // x = 800, 0.00003 rad at pi/2), and magnitudes below 1e-3 (and -0.0) as 0. Real differences (a moved enemy)
    // are far larger. The bytes sent and applied stay exact.
    inline constexpr size_t kNodeRoundedBegin = 0x28;
    inline constexpr size_t kNodeRoundedEnd = 0x40;
    inline uint32_t HashedFloatBits(uint32_t bits)
    {
        float f;
        std::memcpy(&f, &bits, sizeof(f));
        if (!(std::fabs(f) >= 1e-3f)) // NaN too
            return 0;
        return (bits + 0x80u) & ~0xFFu;
    }

    // A node as the room hash sees it: the rounded floats rounded, the unhashed bytes zeroed.
    inline void HashedNode(const uint8_t* in, uint8_t* out)
    {
        std::memcpy(out, in, kNodeSize);
        for (size_t o = kNodeRoundedBegin; o < kNodeRoundedEnd; o += 4)
        {
            uint32_t bits;
            std::memcpy(&bits, out + o, 4);
            bits = HashedFloatBits(bits);
            std::memcpy(out + o, &bits, 4);
        }
        std::memset(out + kNodeUnhashedBegin, 0, kNodeUnhashedEnd - kNodeUnhashedBegin);
    }

    // A room's state: its (slot, node) list in list order. An empty room hashes to a constant.
    inline uint64_t HashRoom(const RoomNodes& r)
    {
        uint8_t seed = static_cast<uint8_t>(BlockKind::Room);
        uint64_t h = net::Fnv1a64(&seed, 1);
        uint8_t room[2] = {static_cast<uint8_t>(r.room), static_cast<uint8_t>(r.room >> 8)};
        h = net::Fnv1a64(room, 2, h);
        for (const auto& e : r.nodes)
        {
            uint8_t s[2] = {static_cast<uint8_t>(e.slot), static_cast<uint8_t>(e.slot >> 8)};
            h = net::Fnv1a64(s, 2, h);
            uint8_t node[kNodeSize];
            HashedNode(e.node.bytes.data(), node);
            h = net::Fnv1a64(node, kNodeUnhashedBegin, h);
            h = net::Fnv1a64(node + kNodeUnhashedEnd, kNodeSize - kNodeUnhashedEnd, h);
        }
        return h;
    }

    // The receiver's own view, computed at compare time.
    struct LocalHashes
    {
        uint32_t sentCount = 0;
        uint32_t recvCount = 0;
        uint64_t flags = 0;
        uint64_t bag[2] = {};
        int32_t hp[2] = {};
        std::vector<RoomHash> rooms; // same room set rule as StateHashes (rooms nobody is in)
    };

    // Quiescent: both sides have applied the same sync messages.
    inline bool Comparable(const StateHashes& remote, const LocalHashes& local)
    {
        return remote.recvCount == local.sentCount && remote.sentCount == local.recvCount;
    }

    // Blocks whose hashes differ. A room missing from one list counts as empty there.
    inline std::vector<BlockId> DiffHashes(const StateHashes& remote, const LocalHashes& local, uint64_t emptyRoomHash(uint16_t))
    {
        std::vector<BlockId> diff;
        if (remote.flags != local.flags)
            diff.push_back(BlockId{BlockKind::Flags, 0, 0});
        for (uint8_t c = 0; c < 2; c++)
            if (remote.bag[c] != local.bag[c])
                diff.push_back(BlockId{BlockKind::Bag, c, 0});
        for (uint8_t c = 0; c < 2; c++)
            if (remote.hp[c] != local.hp[c])
                diff.push_back(BlockId{BlockKind::Hp, c, 0});
        std::map<uint16_t, std::pair<uint64_t, uint64_t>> rooms;
        for (const auto& r : remote.rooms)
            rooms[r.room] = {r.hash, emptyRoomHash(r.room)};
        for (const auto& r : local.rooms)
        {
            auto it = rooms.find(r.room);
            if (it == rooms.end())
                rooms[r.room] = {emptyRoomHash(r.room), r.hash};
            else
                it->second.second = r.hash;
        }
        for (const auto& [room, h] : rooms)
            if (h.first != h.second)
                diff.push_back(BlockId{BlockKind::Room, 0, room});
        return diff;
    }

    inline uint64_t EmptyRoomHash(uint16_t room)
    {
        RoomNodes r;
        r.room = room;
        return HashRoom(r);
    }

    struct DesyncConfig
    {
        uint32_t intervalMs = 2000;
        uint32_t confirmations = 2;
        uint32_t cooldownMs = 3000;
    };

    struct DesyncStats
    {
        uint32_t hashesSent = 0;
        uint32_t hashesReceived = 0;
        uint32_t compared = 0;
        uint32_t skippedBusy = 0;     // not quiescent
        uint32_t mismatches = 0;      // block differences seen (before confirmation)
        uint32_t resyncs = 0;         // blocks confirmed and handed to the resync path
    };

    // Rate limit, quiescence and hysteresis around DiffHashes.
    class DesyncDetector
    {
    public:
        explicit DesyncDetector(const DesyncConfig& config = {}) : m_config(config) {}

        // Time to send our hashes?
        bool Due(uint64_t nowMs)
        {
            if (m_haveSent && nowMs - m_lastSend < m_config.intervalMs)
                return false;
            m_haveSent = true;
            m_lastSend = nowMs;
            m_stats.hashesSent++;
            return true;
        }

        // Compares the peer's hashes with ours; returns the blocks to resync now.
        std::vector<BlockId> OnHashes(const StateHashes& remote, const LocalHashes& local, uint64_t nowMs)
        {
            m_stats.hashesReceived++;
            std::vector<BlockId> out;
            if (!Comparable(remote, local))
            {
                m_stats.skippedBusy++;
                return out;
            }
            m_stats.compared++;
            auto diff = DiffHashes(remote, local, EmptyRoomHash);
            m_stats.mismatches += static_cast<uint32_t>(diff.size());
            m_lastDiff = diff;
            std::map<uint32_t, uint32_t> streaks;
            for (const auto& b : diff)
            {
                uint32_t key = Key(b);
                uint32_t n = m_streak.count(key) ? m_streak[key] + 1 : 1;
                streaks[key] = n;
                if (n < m_config.confirmations)
                    continue;
                auto last = m_lastResync.find(key);
                if (last != m_lastResync.end() && nowMs - last->second < m_config.cooldownMs)
                    continue;
                m_lastResync[key] = nowMs;
                streaks[key] = 0;
                m_stats.resyncs++;
                out.push_back(b);
            }
            m_streak = std::move(streaks); // a block that matched resets its streak
            return out;
        }

        // The peer's session was made anew (SyncRestart): mismatches seen before don't count toward a confirmation.
        void ResetStreaks()
        {
            m_streak.clear();
            m_lastDiff.clear();
        }

        const DesyncStats& Stats() const { return m_stats; }
        const DesyncConfig& Config() const { return m_config; }
        // The blocks that differed at the last comparison (before confirmation; empty when they matched).
        const std::vector<BlockId>& LastDiff() const { return m_lastDiff; }

    private:
        static uint32_t Key(const BlockId& b)
        {
            return (static_cast<uint32_t>(b.kind) << 24) | (static_cast<uint32_t>(b.index) << 16) | b.room;
        }

        DesyncConfig m_config;
        bool m_haveSent = false;
        uint64_t m_lastSend = 0;
        std::map<uint32_t, uint32_t> m_streak;
        std::map<uint32_t, uint64_t> m_lastResync;
        std::vector<BlockId> m_lastDiff;
        DesyncStats m_stats;
    };
}
