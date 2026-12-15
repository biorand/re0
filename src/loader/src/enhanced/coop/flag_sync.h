#pragma once

// Co-op flag sync (sFlagManager bitset, 0x11C bytes at *0xDCC014 + 0x20). Pure: works on a copy of the
// bitset handed in each frame and returns what the game glue must apply.
//
// Model: one shared bitset, host-authoritative order.
//  * Each frame the glue passes the live bitset to OnLocalFrame. The diff against the shadow (the
//    last bitset seen, plus every remote change applied since) is the local changes; they go out
//    in one FlagDelta. No single hook sees every writer (seven setters, raw writes, loads), so a
//    diff is the only complete source.
//  * The guest applies its own changes at once (the game already did) and sends them. The host
//    applies every guest change it receives, in arrival order: the host's order is the truth. So
//    the last change in the host's order wins a conflict.
//  * The host's FlagDelta carries `ack` = newest guest seq applied. The guest remembers, per flag,
//    the seq of its newest unacked change; a host change to a flag with a newer pending guest change
//    is skipped, because in the host's order the guest's change comes later and wins. When the host
//    has acked a guest delta but has nothing of its own to send, it sends an empty delta (ack only).
//  * No echo: applied remote changes are written into the shadow at once, so the next diff
//    doesn't see them as local. The glue must apply all returned ops before the next OnLocalFrame.
//
// Apply method by flag range (see wiki Co-op "Flags (sFlagManager)"):
//   0x312..0x411 enemy:  sFlagManager::set (0x59BD50) when the flag's records are in the receiver's current
//                        room (the glue answers via the callback), else a raw bit write (0x59CD20),
//                        since sFlagManager::set would spawn/despawn units of the wrong room.
//   0x812..0x8DF BGM:    sFlagManager::set, then one BGM refresh (0x643490) after the batch.
//   everything else:     sFlagManager::set (runs the side effects: effects, display, ...).

#include "state_hash.h"
#include "sync_format.h"

#include <algorithm>
#include <array>
#include <functional>
#include <vector>

namespace enhanced::coop::sync
{
    enum class FlagGroup : uint8_t
    {
        Story,   // 0x000..0x2C7
        Map,     // 0x2C8..0x2CE
        File,    // 0x2D2..0x2F0
        Unknown, // gaps (0x2CF..0x2D1, 0x2F1..0x311)
        Enemy,   // 0x312..0x411
        Effect,  // 0x412..0x611
        Act,     // 0x612..0x711
        Display, // 0x712..0x811
        Bgm,     // 0x812..0x8DF
    };

    inline FlagGroup FlagGroupOf(uint16_t id)
    {
        if (id <= 0x2C7) return FlagGroup::Story;
        if (id <= 0x2CE) return FlagGroup::Map;
        if (id <= 0x2D1) return FlagGroup::Unknown;
        if (id <= 0x2F0) return FlagGroup::File;
        if (id <= 0x311) return FlagGroup::Unknown;
        if (id <= 0x411) return FlagGroup::Enemy;
        if (id <= 0x611) return FlagGroup::Effect;
        if (id <= 0x711) return FlagGroup::Act;
        if (id <= 0x811) return FlagGroup::Display;
        return FlagGroup::Bgm;
    }

    enum class FlagApplyMethod : uint8_t
    {
        SetFlag,    // sFlagManager::set 0x59BD50 (side effects)
        Raw,        // sFlagManager::setRaw 0x59CD20 (bit only)
        SetFlagBgm, // sFlagManager::set; FlagApply::bgmRefresh is set so the glue calls 0x643490 once
    };

    struct FlagOp
    {
        uint16_t id = 0;
        uint8_t value = 0;
        FlagApplyMethod method = FlagApplyMethod::SetFlag;
    };

    struct FlagApply
    {
        std::vector<FlagOp> ops;
        bool bgmRefresh = false; // call 0x643490 after applying ops
    };

    // Answers "are the records gated by this enemy flag in my current room" (so sFlagManager::set spawns
    // them where they belong). Empty: always raw.
    using EnemyFlagInRoom = std::function<bool(uint16_t flagId)>;

    struct LocalFlagChange
    {
        uint16_t id = 0;
        uint8_t value = 0;
        FlagGroup group = FlagGroup::Story;
    };

    class FlagSync
    {
    public:
        explicit FlagSync(Player self) : m_self(self) {}

        Player Self() const { return m_self; }

        // Adopts `bits` as the shadow without sending anything (after a load or a hard resync, or
        // at connect before the host's FlagFull). Pending guest changes are forgotten.
        void Reset(const uint8_t* bits)
        {
            std::copy(bits, bits + kFlagBytes, m_shadow.begin());
            m_pending.fill(0);
        }

        // Diffs the live bitset; sends a FlagDelta (and the host's pending ack). Returns the local
        // changes sorted by id (and so grouped by range).
        std::vector<LocalFlagChange> OnLocalFrame(const uint8_t* bits, Outbox& out)
        {
            std::vector<LocalFlagChange> changes;
            for (size_t i = 0; i < kFlagBytes; i++)
            {
                uint8_t x = static_cast<uint8_t>(bits[i] ^ m_shadow[i]);
                if (x == 0)
                    continue;
                for (unsigned b = 0; b < 8; b++)
                    if (x & (1u << b))
                    {
                        auto id = static_cast<uint16_t>(i * 8 + b);
                        uint8_t v = (bits[i] >> b) & 1;
                        changes.push_back(LocalFlagChange{id, v, FlagGroupOf(id)});
                    }
                m_shadow[i] = bits[i];
            }
            if (!changes.empty())
            {
                FlagDelta d;
                d.seq = ++m_sentSeq;
                d.ack = m_recvSeq;
                d.changes.reserve(changes.size());
                for (const auto& c : changes)
                {
                    d.changes.push_back(FlagChange{c.id, c.value});
                    if (m_self == Player::Guest)
                        m_pending[c.id] = d.seq;
                }
                Post(out, SyncMessage::FlagDelta, d);
                m_ackDirty = false;
            }
            else if (m_ackDirty)
            {
                FlagDelta d;
                d.seq = m_sentSeq;
                d.ack = m_recvSeq;
                Post(out, SyncMessage::FlagDelta, d);
                m_ackDirty = false;
            }
            return changes;
        }

        // A FlagDelta from the peer. Returns the bits to write into the game.
        FlagApply OnDelta(const FlagDelta& d, const EnemyFlagInRoom& inRoom)
        {
            FlagApply apply;
            if (d.seq != m_recvSeq)
            {
                m_recvSeq = d.seq;
                if (m_self == Player::Host)
                    m_ackDirty = true;
            }
            if (m_self == Player::Guest)
                m_ackedByPeer = std::max(m_ackedByPeer, d.ack);
            for (const auto& c : d.changes)
            {
                if (m_self == Player::Guest && m_pending[c.id] > d.ack)
                    continue; // our newer change wins in the host's order
                ApplyOne(c.id, c.value, inRoom, apply);
            }
            return apply;
        }

        // The host's whole bitset (join, resync). The guest takes it, keeping only its own changes
        // the host hadn't applied yet (seq > full.ack), as for a delta.
        FlagApply OnFull(const FlagFull& f, const EnemyFlagInRoom& inRoom)
        {
            FlagApply apply;
            if (m_self != Player::Guest || HashFlags(f.bits.data()) != f.hash)
                return apply;
            m_recvSeq = f.seq;
            m_ackedByPeer = std::max(m_ackedByPeer, f.ack);
            for (uint16_t id = 0; id < kFlagCount; id++)
            {
                if (m_pending[id] > f.ack)
                    continue;
                ApplyOne(id, GetBit(f.bits.data(), id) ? 1 : 0, inRoom, apply);
            }
            return apply;
        }

        // Host: the whole bitset to send to the guest.
        FlagFull MakeFull() const
        {
            FlagFull f;
            f.seq = m_sentSeq;
            f.ack = m_recvSeq;
            f.bits = m_shadow;
            f.hash = HashFlags(f.bits.data());
            return f;
        }

        const uint8_t* Shadow() const { return m_shadow.data(); }
        uint64_t Hash() const { return HashFlags(m_shadow.data()); }
        uint32_t SentSeq() const { return m_sentSeq; }
        uint32_t ReceivedSeq() const { return m_recvSeq; }
        // Guest: changes not yet acked by the host.
        size_t PendingCount() const
        {
            size_t n = 0;
            for (auto s : m_pending)
                n += s > m_ackedByPeer ? 1 : 0;
            return n;
        }

    private:
        void ApplyOne(uint16_t id, uint8_t value, const EnemyFlagInRoom& inRoom, FlagApply& apply)
        {
            if ((GetBit(m_shadow.data(), id) ? 1 : 0) == value)
                return;
            SetBit(m_shadow.data(), id, value != 0);
            FlagOp op{id, value, FlagApplyMethod::SetFlag};
            switch (FlagGroupOf(id))
            {
            case FlagGroup::Enemy:
                op.method = inRoom && inRoom(id) ? FlagApplyMethod::SetFlag : FlagApplyMethod::Raw;
                break;
            case FlagGroup::Bgm:
                op.method = FlagApplyMethod::SetFlagBgm;
                apply.bgmRefresh = true;
                break;
            default:
                break;
            }
            apply.ops.push_back(op);
        }

        Player m_self;
        std::array<uint8_t, kFlagBytes> m_shadow{};
        std::array<uint32_t, kFlagCount> m_pending{}; // guest: seq of the newest local change per flag
        uint32_t m_sentSeq = 0;
        uint32_t m_recvSeq = 0;
        uint32_t m_ackedByPeer = 0;
        bool m_ackDirty = false;
    };
}
