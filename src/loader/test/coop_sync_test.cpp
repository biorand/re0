// Co-op shared state sync (sync_format.h, flag_sync.h, bag_sync.h, room_sync.h, state_hash.h,
// sync_session.h): two simulated peers, a host and a guest, each with its own copy of the game
// state (flag bitset, bags, an sArrange buffer), exchanging messages through two reliable
// connections (reliable.h) over a simulated lossy link.

#include "enhanced/coop/net_format.h"
#include "enhanced/coop/reliable.h"
#include "enhanced/coop/newgame_sync.h"
#include "enhanced/coop/caption_sync.h"
#include "enhanced/coop/pause_death.h"
#include "enhanced/coop/sync_session.h"
#include "enhanced/coop/team_stats.h"
#include "enhanced/coop/box_sync.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <deque>
#include <random>
#include <set>
#include <string>
#include <vector>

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
}

#define CHECK(expr) Check(static_cast<bool>(expr), #expr, __LINE__)

using namespace enhanced::coop;
using namespace enhanced::coop::sync;

namespace
{
    constexpr uint16_t kRecordType = 0x71;

    // Random test records get empty bags (record +0x1C78C): decoders check those (review finding 3).
    void EmptyRecordBags(std::vector<uint8_t>& record) { std::fill_n(record.begin() + kSaveItemBlock, 2 * 0x3C, uint8_t{0}); }

    Node MakeNode(uint16_t room, int32_t type, int32_t id, int32_t amount)
    {
        Node n;
        StoreI32(n.bytes.data() + 0x00, -1);
        StoreI32(n.bytes.data() + 0x04, room);
        StoreI32(n.bytes.data() + 0x08, room); // record room
        StoreI32(n.bytes.data() + 0x0C, type);
        StoreI32(n.bytes.data() + 0x10, id);
        StoreI32(n.bytes.data() + 0x20, amount);
        return n;
    }

    // The test glue's Bag_addItem / Bag_removeItem: the first free grid slot / the first slot
    // holding the item (emptied at 0).
    bool TestAddItem(BagData& b, const ItemStack& it)
    {
        for (int s = 0; s < kBagGridSlots; s++)
            if (SlotId(b, s) == 0)
            {
                SetSlot(b, s, it.id, it.count);
                return true;
            }
        return false;
    }
    bool TestRemoveItem(BagData& b, const ItemStack& it)
    {
        for (int s = 0; s < kBagSlots; s++)
            if (SlotId(b, s) == it.id && SlotCount(b, s) >= it.count)
            {
                int32_t left = SlotCount(b, s) - it.count;
                SetSlot(b, s, left == 0 ? 0 : it.id, left);
                return true;
            }
        return false;
    }

    // One PC: its game state and the session. Apply() is the test's game glue.
    struct Peer
    {
        SyncSession s;
        std::vector<uint8_t> flags = std::vector<uint8_t>(kFlagBytes);
        BagData bags[2];
        int32_t hp[2] = {100, 100};
        std::vector<uint8_t> arrange = std::vector<uint8_t>(kArrangeSize);
        ArrangeView view{arrange.data(), arrange.size()};
        std::set<uint16_t> freeDynamic;
        FreeList freeList;
        uint16_t room = kNoRoom;
        std::vector<uint8_t> saveRecord;
        int undoPickups = 0;
        int pickupsSent = 0, claimsKept = 0, claimsRepeated = 0;
        int rejectedProposals = 0;
        int undone = 0;
        std::vector<ItemStack> floor; // bag undos that didn't fit (the glue drops them)
        std::deque<net::Message> inbox;
        uint64_t offUntil = 0; // no session here before this: what comes is dropped (the glue's ResetSession clears its inbox)
        int bgmRefreshes = 0;
        std::vector<FlagOp> lastFlagOps;
        Outbox out;

        static SyncConfig Config(Player p)
        {
            SyncConfig c;
            c.self = p;
            c.local = p == Player::Host ? net::Character::Rebecca : net::Character::Billy;
            c.enemyFlagInRoom = [](uint16_t id) { return id == 0x320; };
            return c;
        }

        explicit Peer(Player p) : s(Config(p))
        {
            freeList.take = [this](uint16_t slot) { freeDynamic.erase(slot); };
            freeList.release = [this](uint16_t slot) {
                if (slot >= kDefaultFirstDynamicSlot)
                    freeDynamic.insert(slot);
            };
            InitArrange();
            for (int c = 0; c < 2; c++)
            {
                uint8_t bag[kBagBytes] = {};
                StoreI32(bag, c == 0 ? 1 : 5);
                StoreI32(bag + 4, 4);
                StoreI32(bag + 8, 15);
                bags[c] = BagData::From(bag, 0);
            }
            s.SetArrange(&view);
        }

        // 20 rooms with 5 loctbl pickups each; every dynamic node free.
        void InitArrange()
        {
            std::fill(arrange.begin(), arrange.end(), uint8_t{0});
            for (uint16_t r = 0; r < kRoomCount; r++)
                view.SetHead(r, -1);
            for (uint16_t slot = 0; slot < kArrangeNodes; slot++)
            {
                StoreI32(view.NodePtr(slot) + 0, -1);
                StoreI32(view.NodePtr(slot) + 4, -1);
            }
            freeDynamic.clear();
            for (uint16_t slot = kDefaultFirstDynamicSlot; slot < kArrangeNodes; slot++)
                freeDynamic.insert(slot);
            for (uint16_t r = 0; r < 20; r++)
                for (uint16_t i = 0; i < 5; i++)
                    view.WriteNode(r, static_cast<uint16_t>(r * 5 + i), MakeNode(r, kRecordType, 10 + i, i + 1), freeList);
        }

        GameFrame Frame() const
        {
            GameFrame g;
            g.flags = flags.data();
            g.bags[0] = bags[0];
            g.bags[1] = bags[1];
            g.hp[0] = hp[0];
            g.hp[1] = hp[1];
            return g;
        }

        uint16_t AllocateDynamic()
        {
            uint16_t slot = *freeDynamic.begin();
            return slot;
        }

        void MoveTo(uint16_t newRoom)
        {
            room = newRoom;
            for (const auto& h : s.OnLocalRoom(newRoom, out))
                if (h.snapshot && h.from == s.Self())
                    s.SendRoomSnapshot(h.room, out);
        }

        // The game picked up (room, slot) locally (the item id from its record). Returns OnLocalPickup's answer.
        bool Pickup(uint16_t r, uint16_t slot)
        {
            int32_t id = LoadI32(view.NodePtr(slot) + kNodeRecordId);
            view.RemovePickup(r, slot, freeList);
            bool sent = true;
            s.LocalEvent(out, [&](RoomSync& rs, Outbox& o) { sent = rs.OnLocalPickup(r, slot, id, 1, o); });
            return sent;
        }

        // The game dropped an item locally (allocating from its own free list).
        uint16_t Drop(uint16_t r, int32_t id)
        {
            uint16_t slot = AllocateDynamic();
            Node n = MakeNode(r, kRecordType, id, 1);
            view.WriteNode(r, slot, n, freeList);
            s.LocalEvent(out, [&](RoomSync& rs, Outbox& o) { rs.OnLocalDrop(r, slot, n, id, 1, o); });
            return slot;
        }

        void Apply(SyncApply& a)
        {
            lastFlagOps = a.flags.ops;
            for (const auto& op : a.flags.ops)
                SetBit(flags.data(), op.id, op.value != 0);
            if (a.flags.bgmRefresh)
                bgmRefreshes++;
            for (const auto& w : a.bags)
                bags[w.character] = w.bag;
            for (const auto& op : a.nodes)
            {
                switch (op.kind)
                {
                case NodeOpKind::RemovePickup:
                    view.RemovePickup(op.room, op.slot, freeList);
                    break;
                case NodeOpKind::WriteNode:
                    view.WriteNode(op.room, op.slot, op.node, freeList);
                    break;
                case NodeOpKind::FreeNode:
                    view.FreeNode(op.room, op.slot, freeList);
                    break;
                case NodeOpKind::AllocateForPeer:
                {
                    uint16_t slot = AllocateDynamic();
                    view.WriteNode(op.room, slot, op.node, freeList);
                    s.LocalEvent(out, [&](RoomSync& rs, Outbox& o) { rs.ConfirmPeerDrop(op.room, slot, op.fromSlot, op.node, o); });
                    break;
                }
                case NodeOpKind::MoveNode:
                    if (op.freeFrom)
                        view.FreeNode(op.room, op.fromSlot, freeList);
                    view.WriteNode(op.room, op.slot, op.node, freeList);
                    break;
                case NodeOpKind::UndoPickup:
                    undoPickups++;
                    break;
                case NodeOpKind::PickupSent:
                    pickupsSent++;
                    break;
                case NodeOpKind::ClaimKept:
                    claimsKept++;
                    break;
                case NodeOpKind::ClaimRepeated:
                    claimsRepeated++;
                    break;
                }
            }
            for (const auto& r : a.rooms)
                view.ApplyRoom(r, freeList);
            for (const auto& h : a.handoffs)
                if (h.snapshot && h.from == s.Self())
                    s.SendRoomSnapshot(h.room, out);
            for (const auto& [c, life] : a.hp)
                hp[c] = life;
            if (a.saveRecord)
                saveRecord = *a.saveRecord;
            rejectedProposals += static_cast<int>(a.rejectedProposals.size());
            for (const auto& r : a.rejectedProposals)
            {
                undone += r.outcome == BagOutcome::Undone ? 1 : 0;
            }
            for (const auto& u : a.bagUndos)
            {
                CHECK(u.character == static_cast<uint8_t>(s.Self() == Player::Host ? 0 : 1));
                for (const auto& it : u.remove)
                    TestRemoveItem(bags[u.character], it);
                for (const auto& it : u.add)
                    if (!TestAddItem(bags[u.character], it))
                        floor.push_back(it);
            }
        }
    };

    // Host and guest joined by two reliable connections over a lossy, reordering link.
    struct World
    {
        struct InFlight
        {
            uint64_t at;
            int to;
            std::vector<uint8_t> data;
        };

        Peer host{Player::Host};
        Peer guest{Player::Guest};
        net::Connection a;
        net::Connection b;
        std::mt19937 rng;
        double loss = 0;
        uint32_t latencyMs = 1;
        uint32_t jitterMs = 0;
        uint64_t now = 1000;
        std::vector<InFlight> wire;
        bool frames = true; // call OnLocalFrame every step

        explicit World(uint32_t seed) : a(0x55, 1000), b(0x55, 1000), rng(seed) {}

        Peer& P(int i) { return i == 0 ? host : guest; }
        net::Connection& C(int i) { return i == 0 ? a : b; }

        double Uniform() { return std::uniform_real_distribution<double>(0, 1)(rng); }

        void Start()
        {
            host.s.Start(host.Frame(), host.out);
            guest.s.Start(guest.Frame(), guest.out);
        }

        void Flush(int i)
        {
            for (auto& m : P(i).out)
                CHECK(C(i).QueueReliable(m.type, m.payload.data(), m.payload.size()));
            P(i).out.clear();
        }

        // One 16 ms game frame on both PCs.
        void Step(uint32_t ms = 16)
        {
            now += ms;
            for (int i = 0; i < 2; i++)
            {
                if (frames && now >= P(i).offUntil)
                    P(i).s.OnLocalFrame(P(i).Frame(), now, P(i).out);
                Flush(i);
            }
            std::vector<InFlight> due, later;
            for (auto& f : wire)
                (f.at <= now ? due : later).push_back(std::move(f));
            wire = std::move(later);
            std::stable_sort(due.begin(), due.end(), [](const InFlight& x, const InFlight& y) { return x.at < y.at; });
            for (auto& f : due)
                C(f.to).OnPacket(f.data.data(), f.data.size(), now);
            for (int i = 0; i < 2; i++)
            {
                net::Message m;
                while (C(i).Receive(m))
                    P(i).inbox.push_back(std::move(m));
                if (now < P(i).offUntil)
                    P(i).inbox.clear();
                // As the glue: after a bag undo (the game edits our own bag) the rest waits for
                // the next diff.
                while (!P(i).inbox.empty())
                {
                    m = std::move(P(i).inbox.front());
                    P(i).inbox.pop_front();
                    SyncApply apply;
                    CHECK(P(i).s.OnMessage(m.type, m.payload, now, apply, P(i).out));
                    P(i).Apply(apply);
                    if (!apply.bagUndos.empty())
                        break;
                }
                Flush(i);
                std::vector<std::vector<uint8_t>> packets;
                C(i).Update(now, packets);
                for (auto& p : packets)
                {
                    if (Uniform() < loss)
                        continue;
                    uint64_t at = now + latencyMs + (jitterMs ? rng() % (jitterMs + 1) : 0);
                    wire.push_back(InFlight{at, 1 - i, std::move(p)});
                }
            }
        }

        void Run(uint32_t ms)
        {
            for (uint32_t t = 0; t < ms; t += 16)
                Step();
        }

        // Per-PC flags (kPerPcFlags) are each PC's own.
        bool FlagsEqual() const
        {
            auto hf = host.flags, gf = guest.flags;
            for (uint16_t f : kPerPcFlags)
            {
                SetBit(hf.data(), f, false);
                SetBit(gf.data(), f, false);
            }
            return hf == gf;
        }
        bool BagsEqual() const { return host.bags[0] == guest.bags[0] && host.bags[1] == guest.bags[1]; }
        bool RoomsEqual() const
        {
            for (uint16_t r = 0; r < kRoomCount; r++)
                if (host.view.HashOf(r) != guest.view.HashOf(r))
                    return false;
            return host.freeDynamic == guest.freeDynamic;
        }
        bool ShadowsMatchMemory() const
        {
            for (const Peer* p : {&host, &guest})
            {
                if (std::memcmp(p->s.Flags().Shadow(), p->flags.data(), kFlagBytes) != 0)
                    return false;
                for (uint8_t c = 0; c < 2; c++)
                    if (!(p->s.Bags().Shadow(c) == p->bags[c]))
                        return false;
            }
            return true;
        }
    };

    // What a new session posts before anything else (sync_session.h), and nothing more.
    bool OnlyRestartMarker(const Outbox& out)
    {
        return out.size() == 1 && out[0].type == static_cast<uint16_t>(SyncMessage::Restart);
    }

    template <class T>
    T RoundTrip(const T& m)
    {
        T back;
        auto bytes = Encode(m);
        CHECK(bytes.size() == EncodedSize(m));
        CHECK(Decode(bytes, back));
        // Truncated and padded payloads are refused.
        if (!bytes.empty())
        {
            T bad;
            CHECK(!Decode(bytes.data(), bytes.size() - 1, bad));
        }
        auto longer = bytes;
        longer.push_back(0);
        T bad2;
        CHECK(!Decode(longer, bad2));
        return back;
    }
}

void TestFormat()
{
    FlagDelta d;
    d.seq = 7;
    d.ack = 3;
    d.changes = {{0, 1}, {0x8DF, 0}, {0x320, 1}};
    auto d2 = RoundTrip(d);
    CHECK(d2.seq == 7 && d2.ack == 3 && d2.changes == d.changes);
    CHECK(Encode(d).size() == 0x0C + 3 * 4);

    FlagFull f;
    f.seq = 9;
    f.bits[3] = 0x81;
    f.hash = HashFlags(f.bits.data());
    auto f2 = RoundTrip(f);
    CHECK(f2.bits == f.bits && f2.hash == f.hash && f2.seq == 9);
    CHECK(Encode(f).size() == 0x12C);

    BagState s;
    s.character = 1;
    s.answer = BagAnswer::Rejected;
    s.version = 42;
    s.proposal = 5;
    s.bag.SetWord(0, 0xDEADBEEF); // unknown00 (the other words are range-checked)
    s.bag.SetWord(3, 77);
    auto s2 = RoundTrip(s);
    CHECK(s2.character == 1 && s2.answer == BagAnswer::Rejected && s2.version == 42 && s2.proposal == 5 && s2.bag == s.bag);
    CHECK(Encode(s).size() == 0x50);

    BagProposal p;
    p.character = 0;
    p.id = 2;
    p.baseVersion = 1;
    p.words = {{1, 4, 0}, {16, 0, 1}};
    p.moves = {{4, 1, false, 0, true}};
    auto p2 = RoundTrip(p);
    CHECK(p2.words == p.words && p2.moves == p.moves && p2.id == 2);

    RoomNodes r;
    r.room = 174;
    r.reason = RoomNodesReason::Resync;
    r.nodes = {{3, MakeNode(174, 0x71, 1, 2)}, {1000, MakeNode(174, 0x71, 2, 3)}};
    auto r2 = RoundTrip(r);
    CHECK(r2.room == 174 && r2.reason == RoomNodesReason::Resync && r2.nodes == r.nodes);
    CHECK(Encode(r).size() == 8 + 2 * 0x60);

    NodeEvent e;
    e.room = 12;
    e.slot = 1003;
    e.kind = NodeEventKind::Drop;
    e.tempSlot = 1001;
    e.item = -1;
    e.amount = 30;
    e.node = MakeNode(12, 0x71, 5, 30);
    auto e2 = RoundTrip(e);
    CHECK(e2.room == 12 && e2.slot == 1003 && e2.kind == NodeEventKind::Drop && e2.tempSlot == 1001 && e2.item == -1 &&
          e2.amount == 30 && e2.node == e.node);
    CHECK(Encode(e).size() == 0x6C);

    PlayerRoom pr{33, 4};
    auto pr2 = RoundTrip(pr);
    CHECK(pr2.room == 33 && pr2.seq == 4);

    StateHashes h;
    h.sentCount = 10;
    h.recvCount = 11;
    h.flags = 0x1122334455667788ull;
    h.bag[1] = 5;
    h.hp[0] = -3;
    h.rooms = {{1, 2}, {170, 3}};
    auto h2 = RoundTrip(h);
    CHECK(h2.flags == h.flags && h2.bag[1] == 5 && h2.hp[0] == -3 && h2.rooms == h.rooms && h2.recvCount == 11);

    ResyncRequest q;
    q.blocks = {{BlockKind::Room, 0, 44}, {BlockKind::Bag, 1, 0}};
    auto q2 = RoundTrip(q);
    CHECK(q2.blocks == q.blocks);

    ResyncBlock big;
    big.block = BlockId{BlockKind::Save, 0, 0};
    big.payload.resize(kSaveRecordSize);
    for (size_t i = 0; i < big.payload.size(); i++)
        big.payload[i] = static_cast<uint8_t>(i * 31 + 7);
    EmptyRecordBags(big.payload);
    auto big2 = RoundTrip(big);
    CHECK(big2.payload == big.payload && big2.block == big.block);
    CHECK(Encode(big).size() <= net::kMaxReliableSize);

    // Out-of-range values are refused.
    FlagDelta badFlag;
    badFlag.changes = {{kFlagCount, 1}};
    FlagDelta tmp;
    CHECK(!Decode(Encode(badFlag), tmp));
    NodeEvent badRoom = e;
    badRoom.room = kRoomCount;
    NodeEvent tmpE;
    CHECK(!Decode(Encode(badRoom), tmpE));
    // A temp slot outside sArrange would make the receiver free a node past the array.
    NodeEvent badTemp = e;
    badTemp.tempSlot = static_cast<uint16_t>(kMaxRoomNodes);
    CHECK(!Decode(Encode(badTemp), tmpE));

    CHECK(IsSyncMessage(0x180) && IsSyncMessage(0x1BF) && !IsSyncMessage(0x17F) && !IsSyncMessage(0x1C0));
    CHECK(FlagGroupOf(0x2C7) == FlagGroup::Story && FlagGroupOf(0x2C8) == FlagGroup::Map &&
          FlagGroupOf(0x2D2) == FlagGroup::File && FlagGroupOf(0x312) == FlagGroup::Enemy &&
          FlagGroupOf(0x411) == FlagGroup::Enemy && FlagGroupOf(0x412) == FlagGroup::Effect &&
          FlagGroupOf(0x612) == FlagGroup::Act && FlagGroupOf(0x712) == FlagGroup::Display &&
          FlagGroupOf(0x812) == FlagGroup::Bgm && FlagGroupOf(0x8DF) == FlagGroup::Bgm &&
          FlagGroupOf(0x300) == FlagGroup::Unknown);
}

// Remote flag changes are applied with the right method and never come back as local changes.
void TestFlagsNoEcho()
{
    World w(1);
    w.Start();
    w.Run(200);
    CHECK(w.FlagsEqual());

    SetBit(w.host.flags.data(), 5, true);
    SetBit(w.host.flags.data(), 0x820, true); // BGM
    SetBit(w.host.flags.data(), 0x320, true); // enemy, "in the guest's room"
    SetBit(w.host.flags.data(), 0x330, true); // enemy, elsewhere
    uint32_t guestSeqBefore = w.guest.s.Flags().SentSeq();
    w.Run(200);
    CHECK(w.FlagsEqual());
    CHECK(w.guest.bgmRefreshes == 1);
    CHECK(w.guest.s.Flags().SentSeq() == guestSeqBefore); // nothing echoed
    CHECK(w.host.s.Flags().ReceivedSeq() == guestSeqBefore);

    // The methods the guest was told to use.
    {
        FlagSync guest(Player::Guest);
        std::vector<uint8_t> zero(kFlagBytes);
        guest.Reset(zero.data());
        FlagDelta d;
        d.seq = 1;
        d.changes = {{5, 1}, {0x320, 1}, {0x330, 1}, {0x820, 1}, {0x712, 1}};
        auto a = guest.OnDelta(d, [](uint16_t id) { return id == 0x320; });
        CHECK(a.ops.size() == 5 && a.bgmRefresh);
        CHECK(a.ops[0].method == FlagApplyMethod::SetFlag);
        CHECK(a.ops[1].method == FlagApplyMethod::SetFlag);
        CHECK(a.ops[2].method == FlagApplyMethod::Raw);
        CHECK(a.ops[3].method == FlagApplyMethod::SetFlagBgm);
        CHECK(a.ops[4].method == FlagApplyMethod::SetFlag);
        // Applied: the next diff sees nothing.
        std::vector<uint8_t> mem(zero);
        for (const auto& op : a.ops)
            SetBit(mem.data(), op.id, op.value != 0);
        Outbox out;
        CHECK(guest.OnLocalFrame(mem.data(), out).empty() && out.empty());
        // The same delta again changes nothing.
        CHECK(guest.OnDelta(d, {}).ops.empty());
    }

    // Guest -> host: the host applies and only acks (an empty delta), no echo of the change.
    SetBit(w.guest.flags.data(), 77, true);
    uint32_t hostSeq = w.host.s.Flags().SentSeq();
    w.Run(300);
    CHECK(w.FlagsEqual());
    CHECK(w.host.s.Flags().SentSeq() == hostSeq);
    CHECK(w.guest.s.Flags().PendingCount() == 0);
    CHECK(w.ShadowsMatchMemory());
}

// Per-PC flags (kPerPcFlags: tr08's sliding door, 103 / 104) are neither sent, applied nor hashed: each PC
// runs its own door (16 Dec 2026).
void TestPerPcFlags()
{
    CHECK(PerPcFlag(103) && PerPcFlag(104) && PerPcFlag(408) && !PerPcFlag(92) && !PerPcFlag(105) && !PerPcFlag(240));
    World w(1);
    w.Start();
    w.Run(200);
    SetBit(w.host.flags.data(), 103, true);
    SetBit(w.host.flags.data(), 104, true);
    uint32_t hostSeq = w.host.s.Flags().SentSeq();
    w.Run(200);
    CHECK(w.host.s.Flags().SentSeq() == hostSeq); // nothing sent
    CHECK(!GetBit(w.guest.flags.data(), 103) && !GetBit(w.guest.flags.data(), 104));
    CHECK(w.host.s.Flags().Hash() == w.guest.s.Flags().Hash()); // no desync either
    // The guest's own door the other way round, and a real flag next to it still goes over.
    SetBit(w.guest.flags.data(), 103, false);
    SetBit(w.guest.flags.data(), 104, true);
    SetBit(w.guest.flags.data(), 92, true);
    w.Run(300);
    CHECK(GetBit(w.host.flags.data(), 92) && GetBit(w.host.flags.data(), 103));
    CHECK(w.host.s.Flags().Hash() == w.guest.s.Flags().Hash());
    // A delta or a full bitset that carries them anyway (an older peer) leaves ours alone.
    FlagSync guest(Player::Guest);
    std::vector<uint8_t> zero(kFlagBytes);
    guest.Reset(zero.data());
    FlagDelta d;
    d.seq = 1;
    d.changes = {{103, 1}, {104, 1}, {5, 1}};
    auto a = guest.OnDelta(d, {});
    CHECK(a.ops.size() == 1 && a.ops[0].id == 5);
    std::vector<uint8_t> a1(zero), a2(zero);
    SetBit(a1.data(), 103, true);
    CHECK(HashSharedFlags(a1.data()) == HashSharedFlags(a2.data()));
    SetBit(a1.data(), 102, true);
    CHECK(HashSharedFlags(a1.data()) != HashSharedFlags(a2.data()));
}

// Concurrent changes to the same flag end in the host's order.
void TestFlagConflict()
{
    // Host and guest set flag 10 to different values in the same frame: the host receives the
    // guest's change after its own, so the guest's value wins on both.
    {
        World w(2);
        w.latencyMs = 30;
        w.Start();
        w.Run(200);
        SetBit(w.host.flags.data(), 10, true);
        SetBit(w.guest.flags.data(), 10, true);
        w.Step();
        SetBit(w.guest.flags.data(), 10, false);
        w.Run(500);
        CHECK(w.FlagsEqual());
        CHECK(!GetBit(w.host.flags.data(), 10));
    }
    // The host changes a flag after it applied the guest's change: the host's value wins.
    {
        World w(3);
        w.latencyMs = 30;
        w.Start();
        w.Run(200);
        SetBit(w.guest.flags.data(), 11, true);
        w.Run(48); // the guest's delta reaches the host
        CHECK(GetBit(w.host.flags.data(), 11));
        SetBit(w.host.flags.data(), 11, false);
        w.Run(500);
        CHECK(w.FlagsEqual());
        CHECK(!GetBit(w.guest.flags.data(), 11));
    }
}

// Random flag and bag edits on both PCs over a lossy link converge, with no false desync.
void TestRandomConvergence(uint32_t seed, double loss, const char* name)
{
    World w(seed);
    w.loss = loss;
    w.latencyMs = 20;
    w.jitterMs = 40;
    w.Start();
    std::mt19937 rng(seed * 7 + 1);
    auto pick = [&](uint32_t n) { return static_cast<uint32_t>(rng() % n); };
    for (int frame = 0; frame < 2500; frame++)
    {
        for (int i = 0; i < 2; i++)
        {
            Peer& p = w.P(i);
            // A few flags, often the same small set on both sides (conflicts).
            if (pick(4) == 0)
                for (uint32_t k = pick(4); k > 0; k--)
                {
                    auto id = static_cast<uint16_t>(pick(3) == 0 ? pick(16) : pick(kFlagCount));
                    SetBit(p.flags.data(), id, pick(2) != 0);
                }
            uint8_t own = static_cast<uint8_t>(i);
            // Values a game bag can hold (decoders refuse others): item ids 0..180, counts, equipped -1..5.
            auto value = [&](uint32_t word) -> uint32_t {
                if (word == 15)
                    return pick(7) - 1;
                if (word == 16)
                    return pick(256);
                return word % 2 == 1 ? pick(181) : pick(200);
            };
            if (pick(10) == 0) // own bag: ammo, items
            {
                uint32_t word = 1 + pick(16);
                p.bags[own].SetWord(word, value(word));
            }
            if (pick(60) == 0) // the partner's bag: an exchange
            {
                uint32_t word = 1 + pick(12);
                p.bags[1 - own].SetWord(word, value(word));
            }
        }
        w.Step();
    }
    w.Run(6000);
    CHECK(w.FlagsEqual());
    CHECK(w.BagsEqual());
    CHECK(w.ShadowsMatchMemory());
    CHECK(w.guest.s.Flags().PendingCount() == 0);
    CHECK(w.host.s.Bags().PendingProposals() == 0 && w.guest.s.Bags().PendingProposals() == 0);
    CHECK(w.host.s.Desync().Stats().resyncs == 0);
    CHECK(w.guest.s.Desync().Stats().resyncs == 0);
    CHECK(w.host.s.Desync().Stats().compared > 0 && w.guest.s.Desync().Stats().compared > 0);
    if (!w.FlagsEqual() || !w.BagsEqual())
        std::fprintf(stderr, "%s: did not converge\n", name);
    std::printf("%s: host compared %u skipped %u, guest compared %u skipped %u, rejected proposals %d/%d\n", name,
                w.host.s.Desync().Stats().compared, w.host.s.Desync().Stats().skippedBusy,
                w.guest.s.Desync().Stats().compared, w.guest.s.Desync().Stats().skippedBusy,
                w.host.rejectedProposals, w.guest.rejectedProposals);
}

// Bag proposals: accepted when the owner's words still match, rejected (and reported) otherwise.
void TestBagProposals()
{
    BagSync owner(net::Character::Rebecca); // owns bag 0
    BagSync other(net::Character::Billy);
    BagData bags[2];
    bags[0].SetWord(1, 4);
    bags[0].SetWord(2, 15);
    owner.Reset(bags);
    other.Reset(bags);

    // The guest gives Rebecca an item in slot 2.
    BagData guestBags[2] = {bags[0], bags[1]};
    guestBags[0].SetWord(3, 0x30);
    guestBags[0].SetWord(4, 1);
    Outbox out;
    CHECK(other.OnLocalFrame(guestBags, out));
    CHECK(out.size() == 1 && out[0].type == static_cast<uint16_t>(SyncMessage::BagProposal));
    BagProposal p;
    CHECK(Decode(out[0].payload, p));
    CHECK(p.words.size() == 2);
    out.clear();

    // Meanwhile Rebecca fires (word 2): no conflict with the proposal's words.
    BagData hostBags[2] = {bags[0], bags[1]};
    hostBags[0].SetWord(2, 14);
    CHECK(owner.OnLocalFrame(hostBags, out));
    BagState fired;
    CHECK(Decode(out[0].payload, fired));
    out.clear();
    // The non-owner holds the owner's state while its proposal is pending (no flicker).
    CHECK(!other.OnState(fired, out).has_value());

    auto w = owner.OnProposal(p, out);
    CHECK(w.has_value() && w->bag.Word(3) == 0x30 && w->bag.Word(2) == 14);
    BagState answer;
    CHECK(Decode(out[0].payload, answer));
    CHECK(answer.answer == BagAnswer::Accepted && answer.proposal == p.id);
    out.clear();
    auto applied = other.OnState(answer, out);
    CHECK(applied.has_value() && applied->bag == w->bag);
    CHECK(other.PendingProposals() == 0 && other.TakeRejected().empty());

    // A proposal based on a stale word is rejected and reported.
    BagData stale[2] = {other.Shadow(0), other.Shadow(1)};
    stale[0].SetWord(2, 99); // the guest thinks it changed ammo 14 -> 99
    CHECK(other.OnLocalFrame(stale, out));
    BagProposal p2;
    CHECK(Decode(out[0].payload, p2));
    out.clear();
    hostBags[0] = owner.Shadow(0);
    hostBags[0].SetWord(2, 13); // but Rebecca fired again first
    owner.OnLocalFrame(hostBags, out);
    BagState fired2;
    CHECK(Decode(out[0].payload, fired2));
    out.clear();
    CHECK(!owner.OnProposal(p2, out).has_value());
    BagState no;
    CHECK(Decode(out[0].payload, no));
    CHECK(no.answer == BagAnswer::Rejected);
    out.clear();
    other.OnState(fired2, out);
    auto reverted = other.OnState(no, out);
    CHECK(reverted.has_value() && reverted->bag.Word(2) == 13);
    auto rejected = other.TakeRejected();
    CHECK(rejected.size() == 1 && rejected[0].proposal.id == p2.id);
    // Not a move (only one bag changed): nothing to retry or undo.
    CHECK(rejected[0].outcome == BagOutcome::Dropped && other.TakeUndos().empty() && out.empty());
}

namespace
{
    int CountItem(const BagData& bag, int32_t id)
    {
        int n = 0;
        for (int s = 0; s < kBagSlots; s++)
            n += SlotId(bag, s) == id ? 1 : 0;
        return n;
    }
    int CountItem(const BagData bags[2], int32_t id) { return CountItem(bags[0], id) + CountItem(bags[1], id); }

    // The one BagProposal in `out` (other messages are dropped).
    BagProposal TakeProposal(Outbox& out)
    {
        BagProposal p;
        int n = 0;
        for (const auto& m : out)
            if (m.type == static_cast<uint16_t>(SyncMessage::BagProposal))
                n += Decode(m.payload, p) ? 1 : 0;
        CHECK(n == 1);
        out.clear();
        return p;
    }
    bool HasProposal(const Outbox& out)
    {
        for (const auto& m : out)
            if (m.type == static_cast<uint16_t>(SyncMessage::BagProposal))
                return true;
        return false;
    }

    // One BagSync answer round: `owner` changes its bag with `ownerEdit` (a concurrent local change),
    // then answers the proposal in `out`; `other` gets the owner's state and the answer.
    template <class F>
    BagAnswer Round(BagSync& owner, BagSync& other, Outbox& out, F&& ownerEdit)
    {
        BagProposal p = TakeProposal(out);
        if (p.words.empty())
            return BagAnswer::None;
        BagData ob[2] = {owner.Shadow(0), owner.Shadow(1)};
        ownerEdit(ob[p.character]);
        Outbox ownerOut;
        owner.OnLocalFrame(ob, ownerOut);
        owner.OnProposal(p, ownerOut);
        BagAnswer answer = BagAnswer::None;
        for (const auto& m : ownerOut)
        {
            BagState st;
            CHECK(Decode(m.payload, st));
            if (st.proposal == p.id)
                answer = st.answer;
            other.OnState(st, out);
        }
        return answer;
    }
}

// Moves (the two halves of a give/exchange) and their replay on a changed owner bag.
void TestBagMoves()
{
    // A two-slot item (filler 180 after it) given into Rebecca's slots 0-1 ...
    BagData ownBefore, ownAfter, otherBefore, otherAfter;
    SetSlot(ownBefore, 2, 30, 7);
    SetSlot(ownBefore, 3, kBagFiller, 0);
    SetSlot(otherAfter, 0, 30, 7);
    SetSlot(otherAfter, 1, kBagFiller, 0);
    // ... and ammo onto a stack of hers.
    SetSlot(ownBefore, 1, 7, 30);
    SetSlot(otherBefore, 4, 7, 10);
    SetSlot(otherAfter, 4, 7, 40);
    // Not a move: her personal slot changed by itself.
    SetSlot(otherAfter, kBagPersonalSlot, 0x6A, 1);
    auto moves = MatchMoves(ownBefore, ownAfter, otherBefore, otherAfter);
    CHECK(moves.size() == 2);
    BagMove big, ammo;
    for (const auto& m : moves)
        (m.id == 30 ? big : ammo) = m;
    CHECK(big.toPartner && big.id == 30 && big.count == 7 && big.slot == 0 && big.whole && big.twoSlot);
    CHECK(ammo.toPartner && ammo.id == 7 && ammo.count == 30 && ammo.slot == 4 && !ammo.whole && ammo.stackTo == 40);

    // Her bag meanwhile: slot 0 taken, the stack grew to 12 (30 more would pass 40).
    BagData now = otherBefore;
    SetSlot(now, 0, 60, 1);
    SetSlot(now, 4, 7, 12);
    BagData b = now;
    CHECK(PlaceMoves(b, moves));
    CHECK(SlotId(b, 2) == 30 && SlotCount(b, 2) == 7 && SlotId(b, 3) == kBagFiller); // same column, not 1-2
    CHECK(SlotId(b, 1) == 7 && SlotCount(b, 1) == 30);                              // a new stack
    CHECK(SlotId(b, 4) == 7 && SlotCount(b, 4) == 12 && SlotId(b, 0) == 60);
    CHECK(SlotId(b, kBagPersonalSlot) == 0);
    // Full: no room for the two-slot item: nothing changes.
    for (int s = 1; s < kBagGridSlots; s += 2)
        SetSlot(now, s, 61, 1);
    b = now;
    CHECK(!PlaceMoves(b, moves) && b == now);

    // An exchange: Billy's knife (Rebecca's slot 2 <- Billy's slot 1) for her handgun.
    BagData billyBefore, billyAfter, rebBefore, rebAfter;
    SetSlot(billyBefore, 1, 50, 1);
    SetSlot(billyAfter, 1, 51, 15);
    SetSlot(rebBefore, 2, 51, 15);
    SetSlot(rebAfter, 2, 50, 1);
    rebBefore.SetWord(kBagEquippedWord, 2);
    rebAfter.SetWord(kBagEquippedWord, 0xFFFFFFFFu);
    moves = MatchMoves(billyBefore, billyAfter, rebBefore, rebAfter);
    CHECK(moves.size() == 2);
    // Her gun fired once since: it isn't the gun that was taken any more.
    now = rebBefore;
    SetSlot(now, 2, 51, 14);
    b = now;
    CHECK(!PlaceMoves(b, moves));
    // She equipped another slot instead: the exchange still fits.
    now = rebBefore;
    now.SetWord(kBagEquippedWord, 0);
    b = now;
    CHECK(PlaceMoves(b, moves));
    CHECK(SlotId(b, 2) == 50 && b.Word(kBagEquippedWord) == 0);
}

// The receiving owner decides where a given item goes (PlaceMoves): never onto another item, the aimed slot if it is
// free, else the first free grid slot; a two-slot item needs an even slot and the next one free; the personal slot
// only takes the personal slot; a taken item is found where it is now; with no room, nothing changes.
void TestPlaceMovesSlots()
{
    BagMove give{58, 1, true, 4, true};
    BagData bag;
    for (int s = 0; s < 4; s++)
        SetSlot(bag, s, 70 + s, 1);
    SetSlot(bag, 4, 99, 1); // the aimed slot was filled meanwhile (a pickup)
    BagData b = bag;
    CHECK(PlaceMoves(b, {give}));
    CHECK(SlotId(b, 4) == 99 && SlotId(b, 5) == 58); // kept; the one free slot
    SetSlot(bag, 5, 98, 1);
    b = bag;
    CHECK(!PlaceMoves(b, {give}) && b == bag); // full: refused, nothing overwritten

    // A two-slot item aimed at 2-3: 2 is taken, 3 is free; 4-5 is the first free pair (not 3-4).
    BagData two;
    SetSlot(two, 0, 70, 1);
    SetSlot(two, 2, 71, 1);
    BagMove big{30, 7, true, 2, true};
    big.twoSlot = true;
    b = two;
    CHECK(PlaceMoves(b, {big}));
    CHECK(SlotId(b, 4) == 30 && SlotId(b, 5) == kBagFiller && SlotId(b, 3) == 0 && SlotId(b, 1) == 0);

    // The personal slot takes only the personal slot.
    BagData personal;
    SetSlot(personal, kBagPersonalSlot, 105, 1);
    BagMove key{0x6A, 1, true, static_cast<uint8_t>(kBagPersonalSlot), true};
    b = personal;
    CHECK(!PlaceMoves(b, {key}) && b == personal);

    // An exchange whose taken item moved to another slot (the owner sorted its bag): taken from there, and the given
    // item goes into the aimed slot, still free.
    BagData moved;
    SetSlot(moved, 1, 99, 1);
    moved.SetWord(kBagEquippedWord, 1);
    BagMove take{99, 1, false, 4, true};
    b = moved;
    CHECK(PlaceMoves(b, {give, take}));
    CHECK(SlotId(b, 1) == 0 && SlotId(b, 4) == 58 && b.Word(kBagEquippedWord) == 0xFFFFFFFFu);
    // The taken item is gone (used): refused, nothing changes.
    BagData used;
    b = used;
    CHECK(!PlaceMoves(b, {give, take}) && b == used);

    // A stack: onto the aimed stack while it stays within what the original action made, else a new stack.
    BagData ammo;
    SetSlot(ammo, 2, 7, 10);
    BagMove onto{7, 30, true, 2, false};
    onto.stackTo = 40;
    b = ammo;
    CHECK(PlaceMoves(b, {onto}) && SlotCount(b, 2) == 40);
    SetSlot(ammo, 2, 7, 25);
    b = ammo;
    CHECK(PlaceMoves(b, {onto}) && SlotCount(b, 2) == 25 && SlotId(b, 0) == 7 && SlotCount(b, 0) == 30);
}

// The 16 Dec 2026 session: Billy (owner: the guest) picked up Microfilm A (99) into slot 4; the host's mirror had it
// when Rebecca exchanged her item 100 for it. That is a real exchange on both sides: the owner accepts it, Rebecca
// keeps 99, Billy gets 100 in that slot, and both PCs agree (the item was lost afterwards by the pickup guard, glue).
void TestBagSessionExchange()
{
    BagSync owner(net::Character::Billy);
    BagSync host(net::Character::Rebecca);
    BagData bags[2];
    SetSlot(bags[0], 2, 100, 1);
    SetSlot(bags[1], 4, 99, 1);
    owner.Reset(bags);
    host.Reset(bags);
    BagData traded[2] = {bags[0], bags[1]};
    SetSlot(traded[0], 2, 99, 1);
    SetSlot(traded[1], 4, 100, 1);
    Outbox out;
    CHECK(host.OnLocalFrame(traded, out));
    CHECK(Round(owner, host, out, [](BagData&) {}) == BagAnswer::Accepted);
    CHECK(SlotId(owner.Shadow(1), 4) == 100 && CountItem(owner.Shadow(1), 99) == 0);
    CHECK(host.Shadow(1) == owner.Shadow(1) && SlotId(host.Shadow(0), 2) == 99);
    CHECK(host.TakeUndos().empty() && host.TakeRejected().empty());
}

// The inventory selected an empty slot and subsequently received its new contents. The game
// still writes its original selection. The receiving owner must preserve the intervening pickup
// even though the word diff describes an overwrite whose old value matches the owner exactly.
void TestBagStaleSelection(bool full)
{
    BagSync owner(net::Character::Billy);
    BagSync giver(net::Character::Rebecca);
    BagData bags[2];
    SetSlot(bags[0], 0, 58, 1);
    SetSlot(bags[1], 5, 60, 1);
    if (full)
        for (int slot = 0; slot < 5; slot++)
            SetSlot(bags[1], slot, 70 + slot, 1);
    owner.Reset(bags);
    giver.Reset(bags);

    BagData edited[2] = {bags[0], bags[1]};
    SetSlot(edited[0], 0, 0, 0);
    SetSlot(edited[1], 5, 58, 1);
    Outbox out;
    CHECK(giver.OnLocalFrame(edited, out));
    CHECK(Round(owner, giver, out, [](BagData&) {}) == (full ? BagAnswer::Rejected : BagAnswer::Accepted));
    CHECK(SlotId(owner.Shadow(1), 5) == 60);
    CHECK(owner.Shadow(1) == giver.Shadow(1));
    const auto undo = giver.TakeUndos();
    if (full)
    {
        CHECK(CountItem(owner.Shadow(1), 58) == 0);
        CHECK(undo.size() == 1 && undo[0].remove.empty() && undo[0].add == (std::vector<ItemStack>{{58, 1}}));
    }
    else
    {
        CHECK(SlotId(owner.Shadow(1), 0) == 58);
        CHECK(undo.empty());
    }
}

// A resync block for the mirrored bag doesn't drop proposals in flight: they are still answered.
void TestBagResyncHolds()
{
    for (int conflict = 0; conflict < 2; conflict++)
    {
        BagSync owner(net::Character::Rebecca);
        BagSync other(net::Character::Billy);
        BagData bags[2];
        SetSlot(bags[1], 1, 50, 1);
        owner.Reset(bags);
        other.Reset(bags);
        BagState block = owner.MakeState(0); // sent before the proposal reached the owner
        BagData give[2] = {bags[0], bags[1]};
        SetSlot(give[1], 1, 0, 0);
        SetSlot(give[0], 1, 50, 1);
        Outbox out;
        CHECK(other.OnLocalFrame(give, out));
        CHECK(!other.OnResync(block, out).has_value()); // held
        CHECK(other.PendingProposals() == 1 && other.TakeRejected().empty() && other.TakeUndos().empty());
        CHECK(HasProposal(out));
        BagAnswer a = Round(owner, other, out, [&](BagData& b) { if (conflict) SetSlot(b, 1, 60, 1); });
        CHECK(a == BagAnswer::Accepted);
        CHECK(SlotId(owner.Shadow(0), conflict ? 0 : 1) == 50);
        CHECK(other.PendingProposals() == 0 && other.TakeUndos().empty());
        CHECK(owner.Shadow(0) == other.Shadow(0) && CountItem(owner.Shadow(0), 50) == 1);
    }
}

namespace
{
    // Rebecca's bag is the host's, Billy's the guest's. `seed` sets the same bags on both PCs.
    template <class F>
    void StartBags(World& w, double loss, F&& seed)
    {
        w.loss = loss;
        w.latencyMs = 20;
        w.jitterMs = loss > 0 ? 40 : 0;
        seed(w.host.bags);
        seed(w.guest.bags);
        w.Start();
        w.Run(500);
        CHECK(w.BagsEqual());
    }

    void SettleBags(World& w, const char* name)
    {
        w.Run(10000);
        CHECK(w.BagsEqual());
        CHECK(w.ShadowsMatchMemory());
        CHECK(w.host.s.Bags().PendingProposals() == 0 && w.guest.s.Bags().PendingProposals() == 0);
        if (!w.BagsEqual())
            std::fprintf(stderr, "%s: bags differ\n", name);
    }
}

// The guest gives Rebecca an item into the slot she picks something up into at the same time.
void TestBagGiveVsPickup(double loss)
{
    World w(21);
    StartBags(w, loss, [](BagData* b) { SetSlot(b[1], 1, 50, 1); });
    SetSlot(w.guest.bags[1], 1, 0, 0);
    SetSlot(w.guest.bags[0], 1, 50, 1); // give
    SetSlot(w.host.bags[0], 1, 60, 1);  // her pickup
    w.Step();
    SettleBags(w, "give vs pickup");
    CHECK(CountItem(w.host.bags[0], 50) == 1 && CountItem(w.host.bags[0], 60) == 1); // nothing lost
    CHECK(CountItem(w.host.bags, 50) == 1);
    CHECK(w.guest.undone == 0 && w.guest.floor.empty());
}

// Rebecca's bag fills up before the give arrives: the item goes back to Billy (or on the floor
// when his bag filled up too).
void TestBagOwnerFull(double loss, bool giverFull)
{
    World w(22);
    StartBags(w, loss, [](BagData* b) { SetSlot(b[1], 1, 50, 1); });
    SetSlot(w.guest.bags[1], 1, 0, 0);
    SetSlot(w.guest.bags[0], 1, 50, 1);
    for (int s = 1; s < kBagGridSlots; s++)
        SetSlot(w.host.bags[0], s, 60 + s, 1);
    w.Step();
    if (giverFull)
    {
        for (int s = 1; s < kBagGridSlots; s++)
            SetSlot(w.guest.bags[1], s, 70 + s, 1);
        w.Step();
    }
    SettleBags(w, "owner full");
    CHECK(w.guest.undone == 1);
    if (giverFull)
    {
        CHECK(CountItem(w.host.bags, 50) == 0);
        CHECK(w.guest.floor.size() == 1 && w.guest.floor[0] == (ItemStack{50, 1}));
    }
    else
    {
        CHECK(CountItem(w.host.bags[1], 50) == 1 && CountItem(w.host.bags, 50) == 1);
        CHECK(w.guest.floor.empty());
    }
}

// Billy exchanges his knife (50) for Rebecca's handgun (51, 15 rounds, equipped) while she
// fires it / uses it up / equips something else.
void TestBagSwap(double loss, int variant)
{
    World w(23 + variant);
    StartBags(w, loss, [](BagData* b) {
        SetSlot(b[1], 1, 50, 1);
        SetSlot(b[0], 2, 51, 15);
        b[0].SetWord(kBagEquippedWord, 2);
    });
    SetSlot(w.guest.bags[1], 1, 51, 15);
    SetSlot(w.guest.bags[0], 2, 50, 1);
    w.guest.bags[0].SetWord(kBagEquippedWord, 0xFFFFFFFFu);
    switch (variant)
    {
    case 0: SetSlot(w.host.bags[0], 2, 51, 14); break;                // fired
    case 1: SetSlot(w.host.bags[0], 2, 0, 0); break;                  // used up / dropped
    case 2: w.host.bags[0].SetWord(kBagEquippedWord, 0); break;       // equipped her first slot
    }
    w.Step();
    SettleBags(w, "swap");
    CHECK(CountItem(w.host.bags, 50) == 1); // never duplicated, never lost
    CHECK(CountItem(w.host.bags, 51) == (variant == 1 ? 0 : 1));
    if (variant == 2)
    {
        CHECK(w.guest.undone == 0);
        CHECK(CountItem(w.host.bags[0], 50) == 1 && CountItem(w.host.bags[1], 51) == 1);
        CHECK(w.host.bags[0].Word(kBagEquippedWord) == 0);
    }
    else
    {
        CHECK(w.guest.undone == 1);
        CHECK(CountItem(w.host.bags[1], 50) == 1 && CountItem(w.host.bags[1], 51) == 0);
        if (variant == 0)
            CHECK(SlotId(w.host.bags[0], 2) == 51 && SlotCount(w.host.bags[0], 2) == 14);
    }
    CHECK(w.guest.floor.empty());
}

// A bag resync block reaches the guest while its give is in flight: the give still counts
// even when the receiver needs a different slot.
void TestBagResyncInFlight(double loss, bool conflict)
{
    World w(30 + (conflict ? 1 : 0));
    StartBags(w, loss, [](BagData* b) { SetSlot(b[1], 1, 50, 1); });
    ResyncRequest q;
    q.blocks.push_back(BlockId{BlockKind::Bag, 0, 0});
    w.guest.s.LocalEvent(w.guest.out, [&](RoomSync&, Outbox& o) { Post(o, SyncMessage::ResyncRequest, q); });
    w.Step();
    SetSlot(w.guest.bags[1], 1, 0, 0);
    SetSlot(w.guest.bags[0], 1, 50, 1);
    if (conflict)
        SetSlot(w.host.bags[0], 1, 60, 1);
    w.Step();
    SettleBags(w, "resync in flight");
    CHECK(w.guest.s.Stats().blocksReceived >= 1);
    CHECK(CountItem(w.host.bags, 50) == 1 && CountItem(w.host.bags[0], 50) == 1);
    CHECK(w.guest.undone == 0 && w.guest.floor.empty());
    CHECK(CountItem(w.host.bags[0], 60) == (conflict ? 1 : 0));
}

// The ownership table and its hand-offs.
void TestOwnership()
{
    RoomOwnership o;
    CHECK(o.Owner(5) == Player::Host);
    auto h = o.SetRoom(Player::Host, 5);
    CHECK(h.empty()); // nobody's room -> the host's room: the host owns it before and after

    h = o.SetRoom(Player::Guest, 7);
    CHECK(o.Owner(7) == Player::Guest && o.Owner(5) == Player::Host);
    CHECK(h.size() == 1 && h[0].room == 7 && h[0].from == Player::Host && h[0].to == Player::Guest && h[0].snapshot);

    h = o.SetRoom(Player::Guest, 5); // the guest joins the host
    CHECK(o.Owner(5) == Player::Host && o.Owner(7) == Player::Host);
    CHECK(h.size() == 1 && h[0].room == 7 && h[0].from == Player::Guest && h[0].to == Player::Host && h[0].snapshot);

    h = o.SetRoom(Player::Host, 9); // the host leaves the shared room
    CHECK(o.Owner(5) == Player::Guest && o.Owner(9) == Player::Host);
    CHECK(h.size() == 1 && h[0].room == 5 && h[0].from == Player::Host && h[0].to == Player::Guest);

    h = o.SetRoom(Player::Host, 10); // the host leaves a room nobody else is in: still the host's, but snapshot
    CHECK(h.size() == 1 && h[0].room == 9 && h[0].from == Player::Host && h[0].to == Player::Host && h[0].snapshot);

    h = o.SetRoom(Player::Host, 5); // the host enters the guest's room and takes it over
    CHECK(o.Owner(5) == Player::Host);
    bool found = false;
    for (const auto& x : h)
        if (x.room == 5)
            found = x.from == Player::Guest && x.to == Player::Host && x.snapshot;
    CHECK(found);

    h = o.SetRoom(Player::Guest, 5); // no change
    CHECK(h.empty());
    h = o.SetRoom(Player::Guest, kNoRoom); // the guest leaves the shared room (not the owner)
    CHECK(h.empty());
    CHECK(o.Owner(5) == Player::Host);
}

// Room events and hand-offs between the two PCs.
void TestRooms()
{
    World w(4);
    w.latencyMs = 25;
    w.Start();
    w.host.MoveTo(1);
    w.guest.MoveTo(3);
    w.Run(300);
    CHECK(w.host.s.Rooms().Owns(1) && w.guest.s.Rooms().Owns(3));
    CHECK(w.RoomsEqual());

    // The guest owns room 3: its pickup and drop are facts on the host.
    w.guest.Pickup(3, 15);
    uint16_t slot = w.guest.Drop(3, 0x40);
    CHECK(slot == 1000);
    w.Run(300);
    CHECK(w.RoomsEqual());
    CHECK(!w.host.view.HasItem(3, 15) && w.host.view.HasItem(3, 1000));

    // The guest leaves room 3 (hand-off snapshot to the host) and joins the host in room 1.
    w.guest.MoveTo(1);
    w.Run(300);
    CHECK(w.host.s.Rooms().Owns(1) && w.guest.s.Rooms().Ownership().Owner(1) == Player::Host);
    CHECK(w.RoomsEqual());

    // Both pick up the same item in the same frame: the host (owner) wins, the guest undoes.
    w.host.Pickup(1, 6);
    w.guest.Pickup(1, 6);
    // The guest also picks up another item alone: accepted.
    w.guest.Pickup(1, 7);
    w.Run(300);
    CHECK(w.RoomsEqual());
    CHECK(w.guest.undoPickups == 1 && w.host.undoPickups == 0);
    CHECK(!w.host.view.HasItem(1, 7));

    // Both drop in the same frame in the host's room: both allocate slot 1001 locally; the host
    // answers the guest's request with another slot and the guest moves its node there.
    uint16_t hs = w.host.Drop(1, 0x50);
    uint16_t gs = w.guest.Drop(1, 0x51);
    CHECK(hs == gs);
    CHECK(w.guest.s.Rooms().PendingDrops() == 1);
    w.Run(400);
    CHECK(w.RoomsEqual());
    CHECK(w.guest.s.Rooms().PendingDrops() == 0);
    auto slots = w.host.view.Slots(1);
    int ids50 = 0, ids51 = 0;
    for (auto s : slots)
    {
        int32_t id = LoadI32(w.host.view.NodePtr(s) + 0x10);
        ids50 += id == 0x50;
        ids51 += id == 0x51;
    }
    CHECK(ids50 == 1 && ids51 == 1);

    // A lone guest drop in the shared room (no clash): moved or kept, still converges.
    w.guest.Drop(1, 0x52);
    w.Run(300);
    CHECK(w.RoomsEqual());

    // The host leaves: room 1 passes to the guest with a snapshot.
    w.host.MoveTo(2);
    w.Run(300);
    CHECK(w.guest.s.Rooms().Owns(1) && w.host.s.Rooms().Ownership().Owner(1) == Player::Guest);
    CHECK(w.RoomsEqual());
    CHECK(w.host.s.Desync().Stats().resyncs == 0 && w.guest.s.Desync().Stats().resyncs == 0);
}

// Desyncs injected behind the sync layer's back are detected and healed by resending the block.
void TestDesyncHeal()
{
    World w(5);
    w.loss = 0.1;
    w.latencyMs = 20;
    w.jitterMs = 20;
    w.Start();
    w.host.MoveTo(1);
    w.guest.MoveTo(1);
    w.Run(1000);
    CHECK(w.FlagsEqual() && w.BagsEqual() && w.RoomsEqual());

    // 1. A flag the guest changed without the diff seeing it (e.g. a load): guest memory and
    //    shadow both differ from the host. The host is the authority: it resends the flags.
    SetBit(w.guest.flags.data(), 123, true);
    w.guest.s.Rebase(w.guest.Frame());
    // 2. The host's mirror of Billy's bag (owned by the guest) is wrong: the host requests it.
    w.host.bags[1].SetWord(5, 77);
    w.host.s.Rebase(w.host.Frame());
    // 3. The guest's copy of room 9 (nobody's there, the host owns it) is wrong.
    w.guest.view.RemovePickup(9, 46, w.guest.freeList);
    CHECK(!w.FlagsEqual() && !w.BagsEqual() && !w.RoomsEqual());

    w.Run(12000);
    CHECK(w.FlagsEqual());
    CHECK(w.BagsEqual());
    CHECK(w.RoomsEqual());
    CHECK(!GetBit(w.guest.flags.data(), 123));
    CHECK(w.host.bags[1].Word(5) != 77);
    CHECK(w.guest.view.HasItem(9, 46));
    CHECK(w.ShadowsMatchMemory());
    const auto& hs = w.host.s.Desync().Stats();
    const auto& gs = w.guest.s.Desync().Stats();
    CHECK(hs.resyncs + gs.resyncs >= 3);
    CHECK(w.host.s.Stats().requestsSent >= 1); // for Billy's bag
    std::printf("desync: host resyncs %u (sent %u blocks, %u requests), guest resyncs %u (sent %u blocks, %u requests)\n",
                hs.resyncs, w.host.s.Stats().blocksSent, w.host.s.Stats().requestsSent, gs.resyncs,
                w.guest.s.Stats().blocksSent, w.guest.s.Stats().requestsSent);

    // Healed: no more resyncs once both match.
    uint32_t before = hs.resyncs + gs.resyncs;
    w.Run(8000);
    CHECK(w.host.s.Desync().Stats().resyncs + w.guest.s.Desync().Stats().resyncs == before);
}

// Open items day (16 Dec 2026): a SyncSession made anew on one PC while the other's goes on, on the same connection
// (the guest's Quit to title and rejoin). The SyncRestart markers start both counts again, so the state hashes are
// compared again: before, Comparable never held again, and no desync was found for the rest of the connection.
// who: 0 the guest restarts, 1 the host, 2 both at once, 3 the guest twice in a row (two markers back to back).
void TestSessionRestart(int who)
{
    World w(60 + static_cast<uint32_t>(who));
    w.loss = 0.1;
    w.latencyMs = 20;
    w.jitterMs = 10;
    w.Start();
    w.host.MoveTo(1);
    w.guest.MoveTo(1);
    for (uint16_t f = 10; f < 20; f++) // counted traffic both ways
    {
        SetBit(w.P(f & 1).flags.data(), f, true);
        w.Run(200);
    }
    w.Run(4000);
    auto countsMatch = [&] {
        return w.host.s.Stats().sent == w.guest.s.Stats().received && w.guest.s.Stats().sent == w.host.s.Stats().received;
    };
    CHECK(w.FlagsEqual());
    CHECK(countsMatch());
    CHECK(w.host.s.Desync().Stats().compared > 0 && w.guest.s.Desync().Stats().compared > 0);

    // The old session goes (its inbox with it); for 300 ms there is none, then a new one starts.
    bool guest = who == 0 || who == 2 || who == 3, host = who == 1 || who == 2;
    auto restart = [&](Peer& p) {
        p.s = SyncSession(Peer::Config(p.s.Self()));
        p.s.SetArrange(&p.view);
        p.out.clear();
        p.s.Start(p.Frame(), p.out);
        p.MoveTo(p.room); // the glue's first frame after the start (its last room is none)
    };
    for (Peer* p : {&w.guest, &w.host})
        if (p == &w.guest ? guest : host)
        {
            p->out.clear();
            p->inbox.clear();
            p->offUntil = w.now + 300;
        }
    // Changes the guest never hears of (dropped with its inbox): only a hash comparison finds them.
    for (uint16_t f = 30; f < 34; f++)
    {
        SetBit(w.host.flags.data(), f, true);
        w.Run(64);
    }
    if (guest)
        restart(w.guest);
    if (host)
        restart(w.host);
    if (who == 3)
    {
        w.Flush(1); // the first new session's marker is on its way
        w.Step();
        restart(w.guest);
    }
    w.Run(2000);
    SetBit(w.guest.flags.data(), 40, true); // the new guest's changes reach the host
    w.Run(12000);
    CHECK(w.FlagsEqual());
    CHECK(GetBit(w.host.flags.data(), 40) && GetBit(w.guest.flags.data(), 33));
    CHECK(w.BagsEqual() && w.RoomsEqual());
    CHECK(countsMatch());
    CHECK(w.host.s.Stats().restartsReceived >= 1 || w.guest.s.Stats().restartsReceived >= 1);
    // And the comparisons go on.
    uint32_t hc = w.host.s.Desync().Stats().compared, gc = w.guest.s.Desync().Stats().compared;
    w.Run(6000);
    CHECK(w.host.s.Desync().Stats().compared >= hc + 2);
    CHECK(w.guest.s.Desync().Stats().compared >= gc + 2);
    std::printf("session restart %d: host sent %u received %u (restarts %u/%u), guest sent %u received %u (restarts %u/%u), "
                "compared %u/%u, resyncs %u/%u\n",
                who, w.host.s.Stats().sent, w.host.s.Stats().received, w.host.s.Stats().restartsSent, w.host.s.Stats().restartsReceived,
                w.guest.s.Stats().sent, w.guest.s.Stats().received, w.guest.s.Stats().restartsSent, w.guest.s.Stats().restartsReceived,
                w.host.s.Desync().Stats().compared, w.guest.s.Desync().Stats().compared, w.host.s.Desync().Stats().resyncs,
                w.guest.s.Desync().Stats().resyncs);
}

// The flags across a peer's restart (FlagSync::OnPeerRestart): the host's ack of the old guest doesn't answer the new
// guest's changes, and the old host's acks don't hold the new host's changes back.
void TestFlagPeerRestart()
{
    std::vector<uint8_t> hb(kFlagBytes), gb(kFlagBytes);
    EnemyFlagInRoom none;
    auto send = [](FlagSync& from, std::vector<uint8_t>& bits) {
        Outbox o;
        from.OnLocalFrame(bits.data(), o);
        FlagDelta d;
        CHECK(o.size() == 1 && Decode(o[0].payload, d));
        return d;
    };
    auto apply = [](const FlagApply& a, std::vector<uint8_t>& bits) {
        for (const auto& op : a.ops)
            SetBit(bits.data(), op.id, op.value != 0);
        return a.ops.size();
    };
    {
        // The guest restarts after the host applied 10 of its old deltas.
        FlagSync host(Player::Host), old(Player::Guest);
        host.Reset(hb.data());
        old.Reset(gb.data());
        for (uint16_t f = 0; f < 10; f++)
        {
            SetBit(gb.data(), static_cast<uint16_t>(120 + f), true); // not the per-PC 103 / 104
            apply(host.OnDelta(send(old, gb), none), hb);
        }
        FlagSync guest(Player::Guest);
        guest.Reset(gb.data());
        host.OnPeerRestart();
        // Both change flag 6: the guest first in its game, the host's change is older in the host's order.
        SetBit(gb.data(), 6, true);
        FlagDelta g1 = send(guest, gb);
        CHECK(g1.seq == 1);
        SetBit(hb.data(), 6, true);
        send(host, hb);
        SetBit(hb.data(), 6, false);
        FlagDelta h = send(host, hb);
        CHECK(h.ack == 0); // not the old guest's 10: the new guest's seq 1 isn't applied there yet
        CHECK(apply(guest.OnDelta(h, none), gb) == 0);
        apply(host.OnDelta(g1, none), hb);
        CHECK(GetBit(gb.data(), 6) && GetBit(hb.data(), 6));
    }
    {
        // The host restarts after the old one acked the guest's changes.
        std::fill(hb.begin(), hb.end(), uint8_t{0});
        std::fill(gb.begin(), gb.end(), uint8_t{0});
        FlagSync old(Player::Host), guest(Player::Guest);
        old.Reset(hb.data());
        guest.Reset(gb.data());
        SetBit(gb.data(), 200, true);
        apply(old.OnDelta(send(guest, gb), none), hb);
        apply(guest.OnDelta(send(old, hb), none), gb); // an ack-only delta: seq 1 acked
        CHECK(guest.PendingCount() == 0);
        FlagSync host(Player::Host);
        host.Reset(hb.data());
        guest.OnPeerRestart();
        SetBit(hb.data(), 200, false);
        FlagDelta h = send(host, hb);
        CHECK(h.ack == 0);
        CHECK(apply(guest.OnDelta(h, none), gb) == 1); // no longer held back by the old host's ack
        CHECK(!GetBit(gb.data(), 200));
    }
    {
        // The marker's format.
        SyncRestart r{1}, back;
        auto bytes = Encode(r);
        CHECK(bytes.size() == 4 && Decode(bytes, back) && back.reply == 1);
        bytes[0] = 2;
        CHECK(!Decode(bytes, back));
    }
}

// A mismatch must be confirmed twice before it is resynced, and is skipped while busy.
void TestDetectorRules()
{
    DesyncDetector d;
    CHECK(d.Due(0));
    CHECK(!d.Due(1999));
    CHECK(d.Due(2000));

    StateHashes remote;
    LocalHashes local;
    remote.flags = 1;
    local.flags = 2;
    remote.recvCount = 5;
    local.sentCount = 6; // the peer hasn't seen our last message yet
    CHECK(d.OnHashes(remote, local, 0).empty());
    CHECK(d.Stats().skippedBusy == 1);
    local.sentCount = 5;
    CHECK(d.OnHashes(remote, local, 2000).empty()); // first sighting
    auto r = d.OnHashes(remote, local, 4000);       // confirmed
    CHECK(r.size() == 1 && r[0].kind == BlockKind::Flags);
    CHECK(d.OnHashes(remote, local, 6000).empty()); // streak restarted
    // A match resets the streak.
    remote.flags = local.flags;
    CHECK(d.OnHashes(remote, local, 8000).empty());
    remote.flags = 9;
    CHECK(d.OnHashes(remote, local, 10000).empty());

    // A room missing on one side counts as empty there.
    StateHashes rr;
    LocalHashes ll;
    rr.rooms = {{4, EmptyRoomHash(4)}, {6, 123}};
    auto diff = DiffHashes(rr, ll, EmptyRoomHash);
    CHECK(diff.size() == 1 && diff[0].kind == BlockKind::Room && diff[0].room == 6);

    // Record +0x44..+0x4F (node +0x4C..+0x57) isn't hashed; every other node byte is.
    RoomNodes a;
    a.room = 3;
    a.nodes.resize(1);
    a.nodes[0].slot = 1000;
    RoomNodes b = a;
    for (size_t i = kNodeUnhashedBegin; i < kNodeUnhashedEnd; i++)
        b.nodes[0].node.bytes[i] = 0x5A;
    CHECK(HashRoom(a) == HashRoom(b));
    b = a;
    b.nodes[0].node.bytes[kNodeUnhashedEnd] = 1;
    CHECK(HashRoom(a) != HashRoom(b));
    b = a;
    b.nodes[0].node.bytes[kNodeUnhashedBegin - 1] = 1;
    CHECK(HashRoom(a) != HashRoom(b));
}

// A whole save record (hard resync) crosses the lossy link in one reliable message.
void TestLargeResyncBlock()
{
    World w(6);
    w.loss = 0.2;
    w.latencyMs = 20;
    w.jitterMs = 30;
    w.Start();
    std::vector<uint8_t> record(kSaveRecordSize);
    for (size_t i = 0; i < record.size(); i++)
        record[i] = static_cast<uint8_t>((i * 2654435761u) >> 13);
    EmptyRecordBags(record);
    w.host.s.SendSave(record.data(), record.size(), w.host.out);
    w.Run(15000);
    CHECK(w.guest.saveRecord == record);
    CHECK(w.guest.s.Stats().blocksReceived == 1);

    // Asking for a Save block makes the authority's glue capture one.
    SyncApply apply;
    Outbox out;
    ResyncRequest q;
    q.blocks = {BlockId{BlockKind::Save, 0, 0}};
    CHECK(w.host.s.OnMessage(static_cast<uint16_t>(SyncMessage::ResyncRequest), Encode(q), w.now, apply, out));
    CHECK(apply.saveRequested);

    // #176: after a join's resume the host drops asks for the record for the cooldown (an ask that
    // crossed the join record), then takes them again.
    SyncSession h(Peer::Config(Player::Host));
    h.HoldSaveRequests(10000);
    SyncApply held;
    CHECK(h.OnMessage(static_cast<uint16_t>(SyncMessage::ResyncRequest), Encode(q), 10100, held, out));
    CHECK(!held.saveRequested);
    SyncApply later;
    CHECK(h.OnMessage(static_cast<uint16_t>(SyncMessage::ResyncRequest), Encode(q), 13100, later, out));
    CHECK(later.saveRequested);
}

// Malformed payloads are refused without touching state.
void TestMalformed()
{
    SyncSession s(Peer::Config(Player::Guest));
    SyncApply apply;
    Outbox out;
    CHECK(!s.OnMessage(0x100, {}, 0, apply, out));
    CHECK(!s.OnMessage(static_cast<uint16_t>(SyncMessage::FlagDelta), {1, 2, 3}, 0, apply, out));
    CHECK(!s.OnMessage(0x1A0, {}, 0, apply, out)); // reserved id
    CHECK(s.Stats().malformed == 2);
    CHECK(apply.Empty() && OnlyRestartMarker(out)); // a new session's first message posts its SyncRestart
    // A FlagFull with a wrong hash is ignored.
    FlagFull f;
    f.bits[0] = 1;
    f.hash = 0;
    CHECK(s.OnMessage(static_cast<uint16_t>(SyncMessage::FlagFull), Encode(f), 0, apply, out));
    CHECK(apply.flags.ops.empty());
}

// Review S3: two guest drops in flight. The owner puts drop A on drop B's temporary slot; B's answer
// then moves B's node but must not free that slot (A lives there now).
void TestTwoDropsInFlight()
{
    RoomSync g(Player::Guest);
    Outbox out;
    g.OnLocalRoom(1, out);
    g.OnPlayerRoom(PlayerRoom{1, 1}); // the host is in room 1 too: it owns it
    Node a, b;
    a.bytes[0x10] = 0x50;
    b.bytes[0x10] = 0x51;
    g.OnLocalDrop(1, 1001, a, 0x50, 1, out); // A at local slot 1001
    g.OnLocalDrop(1, 1002, b, 0x51, 1, out); // B at local slot 1002
    CHECK(g.PendingDrops() == 2);
    ArrangeView none(nullptr, 0);
    NodeEvent ansA;
    ansA.room = 1;
    ansA.kind = NodeEventKind::Drop;
    ansA.slot = 1002; // the owner gave A the slot B holds here
    ansA.tempSlot = 1001;
    ansA.node = a;
    auto ops = g.OnNodeEvent(ansA, none, out);
    CHECK(ops.size() == 1 && ops[0].kind == NodeOpKind::MoveNode && ops[0].fromSlot == 1001 && ops[0].freeFrom);
    NodeEvent ansB = ansA;
    ansB.slot = 1003;
    ansB.tempSlot = 1002;
    ansB.node = b;
    ops = g.OnNodeEvent(ansB, none, out);
    CHECK(ops.size() == 1 && ops[0].kind == NodeOpKind::MoveNode && ops[0].fromSlot == 1002 && !ops[0].freeFrom);
    CHECK(g.PendingDrops() == 0);
    // An owner's Update onto a pending drop's slot counts the same.
    g.OnLocalDrop(1, 1004, b, 0x51, 1, out);
    NodeEvent up;
    up.room = 1;
    up.kind = NodeEventKind::Update;
    up.slot = 1004;
    up.node = a;
    g.OnNodeEvent(up, none, out);
    NodeEvent ansC = ansB;
    ansC.slot = 1005;
    ansC.tempSlot = 1004;
    ops = g.OnNodeEvent(ansC, none, out);
    CHECK(ops.size() == 1 && ops[0].kind == NodeOpKind::MoveNode && !ops[0].freeFrom);
}

// Review finding 3: a node from the other PC must hold a record type sArrange can hold.
void TestNodeRanges()
{
    auto make = [](uint32_t type, uint32_t id) {
        Node n;
        for (int i = 0; i < 4; i++)
        {
            n.bytes[0x0C + i] = static_cast<uint8_t>(type >> (8 * i));
            n.bytes[0x10 + i] = static_cast<uint8_t>(id >> (8 * i));
        }
        return n;
    };
    for (uint32_t t : {0x00u, 0x02u, 0x05u, 0x10u, 0x3Bu, 0x6Fu, 0x70u})
        CHECK(make(t, 0).Valid());
    CHECK(make(0x71, 4).Valid() && make(0x78, 179).Valid());
    for (uint32_t t : {0x01u, 0x03u, 0x0Fu, 0x72u, 0x77u, 0x79u, 0xFFu, 0x80000010u})
        CHECK(!make(t, 0).Valid());
    CHECK(!make(0x71, 181).Valid() && !make(0x78, 0xFFFFFFFFu).Valid());
    // The decoders refuse a message with one: a node event, or any node of a room's list.
    NodeEvent e;
    e.room = 7;
    e.slot = 1000;
    e.kind = NodeEventKind::Drop;
    e.node = make(0x71, 4);
    NodeEvent back;
    CHECK(Decode(Encode(e), back) && back.node == e.node);
    e.node = make(0x99, 0);
    CHECK(!Decode(Encode(e), back));
    e.node = Node{};
    e.kind = NodeEventKind::PickupRejected;
    e.item = 200; // no such item to take back out of the bag
    CHECK(!Decode(Encode(e), back));
    RoomNodes r;
    r.room = 7;
    r.nodes.push_back(RoomNodeEntry{3, make(0x21, 0)});
    r.nodes.push_back(RoomNodeEntry{4, make(0x71, 12)});
    RoomNodes rb;
    CHECK(Decode(Encode(r), rb) && rb.nodes.size() == 2);
    r.nodes.push_back(RoomNodeEntry{5, make(0x71, 300)});
    CHECK(!Decode(Encode(r), rb));
}

// Review finding 3: a bag from the other PC is checked word by word (item ids, counts, equipped).
void TestBagRanges()
{
    BagData b;
    b.SetWord(0, 0x12345678); // unknown00: anything
    b.SetWord(1, 4);          // items[0]: Samurai Edge, 15 rounds
    b.SetWord(2, 15);
    b.SetWord(3, 6);          // items[1..2]: a two-slot item and the filler
    b.SetWord(5, 180);
    b.SetWord(13, 123);       // the personal item (Mixing Set)
    b.SetWord(15, 0);         // equipped: items[0]
    b.SetWord(16, 1);
    CHECK(b.Valid());
    BagData bad = b;
    bad.SetWord(1, 181); // no such item
    CHECK(!bad.Valid());
    bad = b;
    bad.SetWord(1, static_cast<uint32_t>(-5));
    CHECK(!bad.Valid());
    bad = b;
    bad.SetWord(15, 6); // equipped past the six slots
    CHECK(!bad.Valid());
    bad = b;
    bad.SetWord(15, static_cast<uint32_t>(-1)); // nothing equipped is fine
    CHECK(bad.Valid());
    bad.SetWord(2, static_cast<uint32_t>(-2)); // a count below -1
    CHECK(!bad.Valid());
    bad = b;
    bad.SetWord(16, 0x100);
    CHECK(!bad.Valid());
    // The decoders refuse them: a whole BagState, or one word of a proposal.
    BagState s;
    s.character = 1;
    s.version = 1;
    s.bag = b;
    BagState back;
    CHECK(Decode(Encode(s), back));
    s.bag.SetWord(15, 9);
    CHECK(!Decode(Encode(s), back));
    BagProposal p;
    p.character = 0;
    p.id = 1;
    p.words = {{15, 0, 3}};
    BagProposal pb;
    CHECK(Decode(Encode(p), pb));
    p.words = {{1, 4, 999}};
    CHECK(!Decode(Encode(p), pb));
}

// Review finding 7 and S1: resync blocks only from their authority; block ids checked by kind.
void TestResyncAuthority()
{
    // Decoders: each kind's index and room are checked (a room id indexed sArrange's room table).
    auto requestOf = [](BlockId b) {
        ResyncRequest q;
        q.blocks = {b};
        return Encode(q);
    };
    ResyncRequest q;
    CHECK(Decode(requestOf(BlockId{BlockKind::Room, 0, kRoomCount - 1}), q));
    CHECK(!Decode(requestOf(BlockId{BlockKind::Room, 0, kRoomCount}), q));
    CHECK(!Decode(requestOf(BlockId{BlockKind::Room, 0, 0xFFFF}), q));
    CHECK(!Decode(requestOf(BlockId{BlockKind::Bag, 2, 0}), q));
    CHECK(!Decode(requestOf(BlockId{BlockKind::Flags, 0, 5}), q));
    CHECK(!Decode(requestOf(BlockId{static_cast<BlockKind>(6), 0, 0}), q));
    ResyncBlock rb;
    rb.block = BlockId{BlockKind::Save, 0, 0};
    rb.payload.assign(16, 0);
    ResyncBlock back;
    CHECK(!Decode(Encode(rb), back)); // a save record is exactly kSaveRecordSize bytes
    rb.block = BlockId{BlockKind::Room, 0, 500};
    CHECK(!Decode(Encode(rb), back));

    // The host asked for a room past the table: refused as malformed, nothing read or sent.
    SyncSession h(Peer::Config(Player::Host));
    SyncApply apply;
    Outbox out;
    std::vector<uint8_t> arrange(kArrangeSize);
    ArrangeView view(arrange.data(), arrange.size());
    h.SetArrange(&view);
    CHECK(!h.OnMessage(static_cast<uint16_t>(SyncMessage::ResyncRequest), requestOf(BlockId{BlockKind::Room, 0, 0x7FFF}), 0, apply, out));
    CHECK(OnlyRestartMarker(out) && h.Stats().malformed == 1);
    CHECK(view.Slots(0x7FFF).empty()); // and the view itself won't index past its table

    // Blocks: the guest takes the host's flags and the host's bag; not a block about its own bag or HP.
    SyncSession g(Peer::Config(Player::Guest));
    auto hpBlock = [](uint8_t character, int32_t hp) {
        ResyncBlock b;
        b.block = BlockId{BlockKind::Hp, character, 0};
        b.payload.assign(4, 0);
        net::Writer w(b.payload.data(), 4);
        w.U32(static_cast<uint32_t>(hp));
        return Encode(b);
    };
    uint8_t own = static_cast<uint8_t>(Peer::Config(Player::Guest).local);
    SyncApply a1;
    CHECK(g.OnMessage(static_cast<uint16_t>(SyncMessage::ResyncBlock), hpBlock(own, 1), 0, a1, out));
    CHECK(a1.hp.empty() && g.Stats().blocksRefused == 1);
    SyncApply a2;
    CHECK(g.OnMessage(static_cast<uint16_t>(SyncMessage::ResyncBlock), hpBlock(static_cast<uint8_t>(own ^ 1), 77), 0, a2, out));
    CHECK(a2.hp.size() == 1 && a2.hp[0].second == 77);
    // The host never takes a save record or the flags from the guest.
    ResyncBlock save;
    save.block = BlockId{BlockKind::Save, 0, 0};
    save.payload.assign(kSaveRecordSize, 1);
    EmptyRecordBags(save.payload);
    SyncApply a3;
    CHECK(h.OnMessage(static_cast<uint16_t>(SyncMessage::ResyncBlock), Encode(save), 0, a3, out));
    CHECK(!a3.saveRecord && h.Stats().blocksRefused == 1);
    SyncApply a4;
    CHECK(g.OnMessage(static_cast<uint16_t>(SyncMessage::ResyncBlock), Encode(save), 0, a4, out));
    CHECK(a4.saveRecord && a4.saveRecord->size() == kSaveRecordSize);
    // Review finding 3: a record whose bags aren't bags (Billy's equipped index 7) is refused whole.
    CHECK(SaveRecordValid(save.payload.data(), save.payload.size()));
    save.payload[kSaveItemBlock + 0x3C + 14 * 4] = 7;
    CHECK(!SaveRecordValid(save.payload.data(), save.payload.size()));
    SyncApply a5;
    CHECK(!g.OnMessage(static_cast<uint16_t>(SyncMessage::ResyncBlock), Encode(save), 0, a5, out) || !a5.saveRecord);
    save.payload[kSaveItemBlock + 0x3C + 14 * 4] = 0;
    save.payload[kSaveItemBlock + 0] = 200; // Rebecca's items[0]: no such item
    CHECK(!SaveRecordValid(save.payload.data(), save.payload.size()));
}

// M14: one game after another, the guest following the host's New Game, the opening's skip vote.
template <class T>
bool TakeOne(Outbox& out, SyncMessage type, T& m)
{
    for (size_t i = 0; i < out.size(); i++)
        if (out[i].type == static_cast<uint16_t>(type))
        {
            bool ok = Decode(out[i].payload, m);
            out.erase(out.begin() + static_cast<std::ptrdiff_t>(i));
            return ok;
        }
    return false;
}

// The pause menu and the death reload in a session (pause_death.h).
void TestPauseDeath()
{
    using namespace enhanced::coop::death;
    // Esc: only the co-op code's own presses and a coming game over hold it back, and only in a session.
    EscState e;
    CHECK(EscBlockedBy(e) == nullptr);
    e.injecting = true;
    CHECK(EscBlockedBy(e) == nullptr); // no session: single-player
    e.session = true;
    CHECK(EscBlockedBy(e) != nullptr);
    e.injecting = false;
    CHECK(EscBlockedBy(e) == nullptr);
    e.remoteGameOver = true;
    CHECK(EscBlockedBy(e) != nullptr);

    // The reload: single-player as before; in a session the host's alone (followed), never the guest's, never a
    // game loaded from a record.
    ReloadState r;
    CHECK(ReloadBlockedBy(r) == nullptr);
    r.session = true;
    CHECK(ReloadBlockedBy(r) != nullptr); // guest, connected or not
    r.connected = true;
    r.follows = true;
    CHECK(ReloadBlockedBy(r) != nullptr);
    r.host = true;
    CHECK(ReloadBlockedBy(r) == nullptr);
    r.follows = false;
    CHECK(ReloadBlockedBy(r) != nullptr); // the guest couldn't follow
    r.connected = false;
    CHECK(ReloadBlockedBy(r) == nullptr); // the host alone: its own game
    r.gameFromRecord = true;
    CHECK(ReloadBlockedBy(r) != nullptr);

    // The guest's hidden title.
    {
        TitleHold h;
        CHECK(!h.Update(true, true, 0) && h.TakeEnd() == TitleHold::End::None);
        h.OnHost(true, 100);
        CHECK(h.Update(true, false, 150)); // still in the game over: held once the title comes
        CHECK(h.Update(true, true, 2000));
        CHECK(h.Update(true, true, 5000));
        CHECK(!h.Update(true, false, 6000)); // left the title: the followed load
        CHECK(h.TakeEnd() == TitleHold::End::Loaded && h.TakeEnd() == TitleHold::End::None);
        CHECK(!h.Update(true, false, 7000));
    }
    {
        TitleHold h;
        h.OnHost(true, 0);
        CHECK(h.Update(true, true, 10));
        h.OnHost(false, 20);
        CHECK(!h.On() && !h.Update(true, true, 30) && h.TakeEnd() == TitleHold::End::HostNoReload);
        h.OnHost(false, 40); // a failure with no hold: nothing
        CHECK(h.TakeEnd() == TitleHold::End::None);
    }
    {
        TitleHold h;
        h.OnHost(true, 0);
        CHECK(h.Update(true, true, 10));
        CHECK(!h.Update(false, true, 20) && h.TakeEnd() == TitleHold::End::Disconnected);
        h.OnHost(true, 1000);
        CHECK(h.Update(true, true, 1000 + TitleHold::kHoldMs));
        CHECK(!h.Update(true, true, 1001 + TitleHold::kHoldMs) && h.TakeEnd() == TitleHold::End::TimedOut);
    }
    // From the guest's own game over: held on the title before the host's word; the host's "no reload" shows it,
    // its "reload" keeps it until the followed load leaves the title.
    {
        TitleHold h;
        h.OnGameOver(0);
        CHECK(h.Update(true, false, 5000)); // "You are dead"
        CHECK(h.Update(true, true, 9000));  // the title, before the host's exit
        h.OnHost(false, 16000);
        CHECK(!h.Update(true, true, 16010) && h.TakeEnd() == TitleHold::End::HostNoReload);
        h.OnGameOver(20000);
        CHECK(h.Update(true, true, 29000));
        h.OnHost(true, 36000);
        CHECK(h.Update(true, true, 20000 + TitleHold::kHoldMs + 1000)); // the host's word restarted the time
        CHECK(!h.Update(true, false, 37000) && h.TakeEnd() == TitleHold::End::Loaded);
    }
    // A slow host (~5 fps, second PC acceptance): its word comes 45 s after the game over; the title stays held.
    {
        TitleHold h;
        h.OnGameOver(0);
        CHECK(h.Update(true, true, 16000));
        CHECK(h.Update(true, true, 45000)); // past the 30 s the hold had
        h.OnHost(true, 45000);
        CHECK(h.Update(true, true, 46000));
        CHECK(!h.Update(true, false, 50000) && h.TakeEnd() == TitleHold::End::Loaded);
        h.OnGameOver(100000); // no word at all while connected: the title opens after kWordMs
        CHECK(h.Update(true, true, 100000 + TitleHold::kWordMs));
        CHECK(!h.Update(true, true, 100001 + TitleHold::kWordMs) && h.TakeEnd() == TitleHold::End::TimedOut);
    }
}

void TestBetweenGames()
{
    CHECK(BetweenGames(true, true, false));
    CHECK(!BetweenGames(true, true, true));   // the guest's own join load passes through the title
    CHECK(!BetweenGames(true, false, false)); // nothing running (or already reset)
    CHECK(!BetweenGames(false, true, false)); // still in the game (game over screen, a door)
}

// Review finding 2: the borrowed slot goes back once the join load is over, whatever the session did.
void TestBorrowedSlotReturns()
{
    CHECK(!BorrowedSlotReturns(false, true, true, true));  // nothing borrowed
    CHECK(BorrowedSlotReturns(true, false, false, true));  // a capture's borrow, back in the game
    CHECK(!BorrowedSlotReturns(true, true, false, true));  // the load hasn't left the game area yet
    CHECK(!BorrowedSlotReturns(true, true, true, false));  // still loading (title, aInGameStart)
    CHECK(BorrowedSlotReturns(true, true, true, true));    // loaded: back in the game area
    // The host quits while the guest loads: the session ends, the load goes on. Frame by frame as
    // SlotTick drives it, with no session: the slot returns on the first game-area frame.
    bool borrowed = true, pending = true, sawOther = false;
    const bool frames[] = {true, false, false, true};
    int returnedAt = -1;
    for (int i = 0; i < 4; i++)
    {
        if (pending && !frames[i])
            sawOther = true;
        if (BorrowedSlotReturns(borrowed, pending, sawOther, frames[i]))
        {
            borrowed = pending = false;
            returnedAt = i;
        }
    }
    CHECK(returnedAt == 3);
}

// The save guard (sync_glue.cpp's RefusedSaveOp) as a decision (open items day, 16 Dec 2026): what each PC may write.
void TestDecideSaveOp()
{
    auto q = [](SaveExec exec, int32_t op, int32_t slot) {
        SaveOpQuery s;
        s.exec = exec;
        s.op = op;
        s.slot = slot;
        s.session = true;
        return s;
    };
    // The host saves as in single player; later steps of any op run on any PC.
    CHECK(DecideSaveOp(q(SaveExec::Save, 3, 4)) == SaveVerdict::Run);
    CHECK(DecideSaveOp(q(SaveExec::Create, 1, 0x15)) == SaveVerdict::Run);
    CHECK(DecideSaveOp(q(SaveExec::Destroy, 2, 0x15)) == SaveVerdict::Run);
    auto g = q(SaveExec::Save, 3, 4);
    g.guest = true;
    CHECK(DecideSaveOp(g) == SaveVerdict::Refuse); // a slot without a typewriter (a debug save, the clear save's list)
    g.firstStep = false;
    CHECK(DecideSaveOp(g) == SaveVerdict::Run);
    // The guest: never a new or deleted file, never all slots, unless as below.
    auto c = q(SaveExec::Create, 1, 0x15);
    c.guest = true;
    CHECK(DecideSaveOp(c) == SaveVerdict::Refuse);
    auto d = q(SaveExec::Destroy, 2, 0x15);
    d.guest = true;
    CHECK(DecideSaveOp(d) == SaveVerdict::Refuse);
    auto all = q(SaveExec::Save, 3, 0x18);
    all.guest = true;
    CHECK(DecideSaveOp(all) == SaveVerdict::Refuse);
    // A typewriter's save screen (after its read): the slot on both PCs, the system data kept as the file has it.
    auto tw = q(SaveExec::Save, 3, 18);
    tw.typewriter = true;
    CHECK(DecideSaveOp(tw) == SaveVerdict::Run);
    tw.guest = true;
    CHECK(DecideSaveOp(tw) == SaveVerdict::GuestTypewriter);
    auto sys = q(SaveExec::Save, 3, 0x15);
    sys.typewriter = true;
    CHECK(DecideSaveOp(sys) == SaveVerdict::SkipSystemData);
    sys.guest = true;
    CHECK(DecideSaveOp(sys) == SaveVerdict::SkipSystemData);
    // The typewriter found no file: the guest makes its own, unless it is the host's too (one PC).
    c.typewriterCreate = true;
    CHECK(DecideSaveOp(c) == SaveVerdict::GuestCreate);
    c.fileShared = true;
    CHECK(DecideSaveOp(c) == SaveVerdict::Refuse);
    // The Options: into the guest's own file; with no file yet, the new file holds them; never the host's file.
    auto opt = q(SaveExec::Save, 3, 0x15);
    opt.guest = true;
    CHECK(DecideSaveOp(opt) == SaveVerdict::GuestOptions);
    opt.fileMissing = true;
    CHECK(DecideSaveOp(opt) == SaveVerdict::GuestOptionsCreate);
    opt.fileShared = true;
    CHECK(DecideSaveOp(opt) == SaveVerdict::Refuse);
    opt.fileShared = false;
    opt.slotBorrowed = true;
    CHECK(DecideSaveOp(opt) == SaveVerdict::Refuse);
    auto copy = q(SaveExec::Save, 4, 0x15); // op 4 (a copy) writes slots
    copy.guest = true;
    copy.fileMissing = true;
    CHECK(DecideSaveOp(copy) == SaveVerdict::Refuse);
    // The test switch: only its slot, no new or deleted file, on either PC (before anything else).
    auto t = q(SaveExec::Save, 3, 5);
    t.saveSlotOnly = 17;
    CHECK(DecideSaveOp(t) == SaveVerdict::RefuseTestSlot);
    t.slot = 17;
    CHECK(DecideSaveOp(t) == SaveVerdict::Run);
    t.slot = 0x15; // the system data isn't a slot
    CHECK(DecideSaveOp(t) == SaveVerdict::Run);
    auto tc = q(SaveExec::Create, 1, 0x15);
    tc.saveSlotOnly = 17;
    CHECK(DecideSaveOp(tc) == SaveVerdict::RefuseTestSlot);
    // Without a session the guard lets everything through.
    SaveOpQuery solo;
    solo.exec = SaveExec::Create;
    CHECK(DecideSaveOp(solo) == SaveVerdict::Run);
    // A typewriter's read: no file (3) -> a new one, where the file is this PC's.
    CHECK(TypewriterCreatesFile(3, false, true));
    CHECK(TypewriterCreatesFile(3, true, false));
    CHECK(!TypewriterCreatesFile(3, true, true));
    CHECK(!TypewriterCreatesFile(5, false, false) && !TypewriterCreatesFile(0, true, false));
}

// team_stats.h: the results' counts are the team's.
// One item box for both players (box_sync.h) and its message (BoxItems 0x197).
void TestBoxSync()
{
    namespace bx = enhanced::coop::box;
    using I = bx::Item;
    const I herb{40, 1}, ammo{30, 15}, gun{5, 6}, filler{180, 0};

    // A diff ignores order and fillers; a stack with another count is a removal and an addition.
    std::vector<I> before{herb, gun, filler, ammo};
    std::vector<I> after{ammo, herb, I{30, 7}};
    auto d = bx::Diff(before, after);
    CHECK((d.removed == std::vector<I>{gun}));
    CHECK((d.added == std::vector<I>{I{30, 7}}));
    CHECK(bx::Diff(before, std::vector<I>{ammo, gun, herb}).Empty());

    // Applied to the other box: exact match first, else the same id; nothing to remove counts as missing.
    std::vector<I> other{gun, filler, herb};
    CHECK(bx::Apply(other, d) == 0);
    CHECK((other == std::vector<I>{herb, I{30, 7}}));
    std::vector<I> empty;
    CHECK(bx::Apply(empty, bx::BoxChange{{herb}, {ammo}}) == 1);
    CHECK((empty == std::vector<I>{ammo}));
    std::vector<I> stack{I{30, 3}};
    CHECK(bx::Apply(stack, bx::BoxChange{{ammo}, {}}) == 0 && stack.empty());

    // Both boxes open at once: the other player's change waits and merges with this player's at the close.
    bx::BoxSync s;
    std::vector<I> start{herb, ammo};
    auto r = s.OnRemoteChange(bx::BoxChange{{herb}, {}}, true, start); // the other player took the herb
    CHECK(!r.replace && s.Waiting());
    bx::BoxChange mine;
    r = s.OnLocalClose(start, std::vector<I>{herb, ammo, gun, filler}, mine); // this player put the gun in
    CHECK((mine.added == std::vector<I>{gun}) && mine.removed.empty());
    CHECK(r.replace && r.missing == 0 && !s.Waiting());
    CHECK((r.contents == std::vector<I>{ammo, gun}));
    // Both took the herb: one removal finds nothing.
    s.OnRemoteChange(bx::BoxChange{{herb}, {}}, true, start);
    r = s.OnLocalClose(start, std::vector<I>{ammo}, mine);
    CHECK(r.replace && r.missing == 1 && (r.contents == std::vector<I>{ammo}));
    // Closed here: applied at once. Nothing waiting: the close changes nothing here.
    r = s.OnRemoteChange(bx::BoxChange{{}, {herb}}, false, start);
    CHECK(r.replace && (r.contents == std::vector<I>{herb, ammo, herb}));
    r = s.OnLocalClose(start, start, mine);
    CHECK(!r.replace && mine.Empty());
    // The host's whole box replaces the guest's, now or at the close (the changes before it are in it).
    r = s.OnRemoteFull(std::vector<I>{gun, filler}, false);
    CHECK(r.replace && (r.contents == std::vector<I>{gun}));
    s.OnRemoteChange(bx::BoxChange{{}, {herb}}, true, start);
    s.OnRemoteFull(std::vector<I>{gun, filler}, true);
    r = s.OnLocalClose(start, std::vector<I>{herb}, mine); // this player took the ammo
    CHECK(r.replace && r.missing == 1 && (r.contents == std::vector<I>{gun}));

    // The message.
    BoxItems m{BoxItemsKind::Change, {BoxItem{40, 1}}, {BoxItem{5, 6}, BoxItem{30, 15}}};
    auto bytes = Encode(m);
    CHECK(bytes.size() == 8 + 3 * 8 && bytes[0] == 0 && bytes[2] == 1 && bytes[4] == 2);
    BoxItems back;
    CHECK(Decode(bytes, back) && back == m);
    auto bad = bytes;
    bad[8] = 180; // the filler never goes over the wire
    CHECK(!Decode(bad, back));
    bad = bytes;
    bad[0] = 3;
    CHECK(!Decode(bad, back));
    BoxItems full{BoxItemsKind::Full, {BoxItem{40, 1}}, {}};
    CHECK(!Decode(Encode(full), back)); // a Full has no removals
    BoxItems req{BoxItemsKind::Request, {}, {}};
    CHECK(Decode(Encode(req), back) && back.kind == BoxItemsKind::Request);
    bad = Encode(req);
    bad[2] = 1;
    CHECK(!Decode(bad, back)); // a Request has no items (and the count is short as well)
    // The lock kinds (protocol 21): a seq, no items; other kinds have seq 0.
    BoxItems lock{BoxItemsKind::LockGrant, {}, {}, 0x1234};
    bytes = Encode(lock);
    CHECK(bytes.size() == 8 && bytes[0] == 5 && bytes[6] == 0x34 && bytes[7] == 0x12);
    CHECK(Decode(bytes, back) && back == lock && IsLockKind(back.kind));
    bad = bytes;
    bad[0] = 7;
    CHECK(!Decode(bad, back));
    bad = Encode(req);
    bad[6] = 1;
    CHECK(!Decode(bad, back)); // a seq only on a lock kind

    // Changes sent while the box was open: the close sends only what is left; the merge uses the whole change.
    bx::BoxSync s2;
    std::vector<I> open{herb, ammo};
    std::vector<I> sentSoFar{ammo}; // the herb's removal went already
    s2.OnRemoteChange(bx::BoxChange{{}, {gun}}, true, open);
    r = s2.OnLocalClose(open, std::vector<I>{ammo, I{30, 3}}, mine, &sentSoFar);
    CHECK((mine.added == std::vector<I>{I{30, 3}}) && mine.removed.empty());
    CHECK(r.replace && r.missing == 0 && (r.contents == std::vector<I>{ammo, gun, I{30, 3}}));
    CHECK(!r.full);

    // BOX-1 (16 Dec 2026): the host's box open, the host took the herb (its change posted at once), and the guest
    // joined: the Full after it is the box as the host's changes left it (BoxTick's s_boxSent). The box at the open
    // (ItemBoxContents while open) gave the guest the herb back.
    bx::BoxSync g;
    std::vector<I> guestBox{herb, ammo};
    std::vector<I> hostSent{ammo}; // the host's box as its last change left it
    r = g.OnRemoteChange(bx::Diff(guestBox, hostSent), false, guestBox);
    CHECK(r.replace && (r.contents == std::vector<I>{ammo}));
    r = g.OnRemoteFull(hostSent, false);
    CHECK(r.replace && (r.contents == std::vector<I>{ammo}));
    r = g.OnRemoteFull(guestBox, false); // what the Full built from the box at the open gave
    CHECK((r.contents == std::vector<I>{herb, ammo}));

    // BOX-1b: a Full that comes while this player's box is open has this player's changes sent before it: the close
    // puts on it only what came after. The guest put the gun in (sent), the host's Full had it, then the guest took
    // the herb (not sent yet): the gun once, not twice; the close asks for the host's box again.
    bx::BoxSync s3;
    std::vector<I> sentNow{herb, ammo, gun};
    s3.OnRemoteFull(std::vector<I>{herb, ammo, gun}, true, &sentNow);
    r = s3.OnLocalClose(open, std::vector<I>{ammo, gun}, mine, &sentNow);
    CHECK((mine.removed == std::vector<I>{herb}) && mine.added.empty());
    CHECK(r.replace && r.full && r.missing == 0 && (r.contents == std::vector<I>{ammo, gun}));
    CHECK(!s3.Waiting());
    // A change sent after the Full came isn't in it: it goes on it at the close.
    std::vector<I> sentAtFull{herb, ammo};
    s3.OnRemoteFull(std::vector<I>{herb, ammo, filler}, true, &sentAtFull);
    std::vector<I> later{herb, ammo, gun};
    r = s3.OnLocalClose(open, later, mine, &later);
    CHECK(mine.Empty());
    CHECK(r.replace && r.full && (r.contents == std::vector<I>{herb, ammo, gun}));
    // Without a sent box (nothing sent while open), the close's whole change goes on the Full, as before.
    s3.OnRemoteFull(std::vector<I>{ammo}, true);
    r = s3.OnLocalClose(open, std::vector<I>{herb, ammo, gun}, mine);
    CHECK(r.replace && r.full && (r.contents == std::vector<I>{ammo, gun}));
}

void TestBoxLock()
{
    namespace bx = enhanced::coop::box;
    using S = bx::BoxLock::Send;
    using M = bx::LockMsg;
    bx::BoxLock host(true), guest(false);
    std::vector<S> toHost, toGuest;
    auto deliver = [&] {
        // Ordered, as the reliable stream delivers them.
        for (size_t guard = 0; guard < 8 && (!toHost.empty() || !toGuest.empty()); guard++)
        {
            auto h = std::move(toHost);
            toHost.clear();
            for (const S& m : h)
                host.OnMessage(m.msg, m.seq, toGuest);
            auto g = std::move(toGuest);
            toGuest.clear();
            for (const S& m : g)
                guest.OnMessage(m.msg, m.seq, toHost);
        }
    };

    // The host takes it at once; the guest asks and is told the host has it.
    CHECK(host.Try(0, toGuest) == bx::Acquire::Held && toGuest.empty() && host.HeldHere());
    CHECK(guest.Try(0, toHost) == bx::Acquire::Waiting && (toHost == std::vector<S>{{M::Request, 1}}));
    CHECK(guest.Try(10, toHost) == bx::Acquire::Waiting && toHost.size() == 1); // no second request
    deliver();
    CHECK(guest.Try(20, toHost) == bx::Acquire::Busy && !guest.TimedOut() && !guest.HeldHere());
    host.Release(toGuest);
    CHECK(!host.HeldHere() && toGuest.empty());

    // The guest gets it; the host is refused until the guest gives it back.
    CHECK(guest.Try(30, toHost) == bx::Acquire::Waiting);
    deliver();
    CHECK(guest.Try(40, toHost) == bx::Acquire::Held && guest.HeldHere() && host.HeldByOther());
    CHECK(host.Try(40, toGuest) == bx::Acquire::Busy);
    guest.Release(toHost);
    CHECK((toHost == std::vector<S>{{M::Release, 2}}));
    deliver();
    CHECK(!host.HeldByOther() && host.Try(50, toGuest) == bx::Acquire::Held);
    host.Release(toGuest);

    // Both at once: the host's own Try comes before the guest's request reaches it: the guest is refused.
    CHECK(guest.Try(60, toHost) == bx::Acquire::Waiting);
    CHECK(host.Try(60, toGuest) == bx::Acquire::Held);
    deliver();
    CHECK(guest.Try(70, toHost) == bx::Acquire::Busy);
    host.Release(toGuest);
    // ... and the other order: the request first, the host refused.
    CHECK(guest.Try(80, toHost) == bx::Acquire::Waiting);
    deliver();
    CHECK(host.Try(80, toGuest) == bx::Acquire::Busy);
    CHECK(guest.Try(90, toHost) == bx::Acquire::Held);
    guest.Release(toHost);
    deliver();

    // No answer (the link is down): Busy after the timeout, and a release follows the request, so a late grant is
    // given back.
    CHECK(guest.Try(1000, toHost) == bx::Acquire::Waiting);
    auto lost = std::move(toHost);
    toHost.clear();
    CHECK(guest.Try(1000 + bx::BoxLock::kAskTimeoutMs, toHost) == bx::Acquire::Busy && guest.TimedOut());
    CHECK((toHost == std::vector<S>{{M::Release, 5}}));
    auto release = std::move(toHost);
    toHost = lost;
    toHost.insert(toHost.end(), release.begin(), release.end());
    deliver(); // the late request is granted, then given back; the guest ignores the old grant
    CHECK(!host.HeldByOther() && !guest.HeldHere());
    CHECK(host.Try(5000, toGuest) == bx::Acquire::Held);
    host.Release(toGuest);

    // An answer to an older request is ignored; a release with an old seq doesn't free a newer grant.
    CHECK(guest.Try(6000, toHost) == bx::Acquire::Waiting);
    guest.OnMessage(M::Grant, 5, toHost);
    CHECK(!guest.HeldHere());
    deliver();
    CHECK(guest.HeldHere());
    host.OnMessage(M::Release, 5, toGuest);
    CHECK(host.HeldByOther());

    // A reset (the session isn't live) forgets it on both sides.
    host.Reset();
    guest.Reset();
    CHECK(!host.HeldByOther() && !guest.HeldHere() && host.Try(7000, toGuest) == bx::Acquire::Held);
    // A role change resets too.
    bx::BoxLock flip(true);
    flip.Try(0, toGuest);
    flip.SetRole(false);
    CHECK(!flip.HeldHere());
}
void TestTeamStats()
{
    TeamStats m;
    m.kind = TeamStatsKind::Add;
    m.kills = 3;
    m.shots = 200;
    m.recoveries = 1;
    auto bytes = Encode(m);
    CHECK(bytes.size() == 12 && bytes[0] == 0 && bytes[1] == 3 && bytes[2] == 200 && bytes[3] == 1);
    TeamStats back;
    CHECK(Decode(bytes, back) && back == m);
    bytes[0] = 2;
    CHECK(!Decode(bytes, back));
    auto h = TeamStatsSync::HostTotals(7, 0x4A000000);
    auto hb = Encode(h);
    CHECK(Decode(hb, back) && back.kind == TeamStatsKind::HostTotals && back.saves == 7 && back.playTimeBits == 0x4A000000);

    // The other player's Add with the game's caps; a HostTotals adds nothing.
    StatCounts c{10, 100, 2};
    CHECK((AddRemote(c, m) == StatCounts{13, 300, 3}));
    CHECK((AddRemote(StatCounts{998, 9990, 999}, m) == StatCounts{999, 9999, 999}));
    CHECK(AddRemote(c, h) == c);

    // Batching: one Add a frame with what is pending, nothing when nothing is.
    TeamStatsSync s;
    Outbox out;
    CHECK(!s.Flush(out) && out.empty());
    s.OnLocal(Stat::Kill);
    s.OnLocal(Stat::Shot);
    s.OnLocal(Stat::Shot);
    s.OnLocal(Stat::Recovery);
    CHECK(s.Flush(out) && out.size() == 1 && out[0].type == static_cast<uint16_t>(SyncMessage::TeamStats) && !out[0].unreliable);
    CHECK(Decode(out[0].payload, back) && back.kills == 1 && back.shots == 2 && back.recoveries == 1);
    CHECK(!s.Pending() && !s.Flush(out) && out.size() == 1);
    // More than 255 of one in a frame: the rest in the next one; none lost.
    for (int i = 0; i < 300; i++)
        s.OnLocal(Stat::Shot);
    out.clear();
    CHECK(s.Flush(out) && s.Flush(out) && !s.Flush(out) && out.size() == 2);
    uint32_t total = 0;
    for (auto& o : out)
        if (Decode(o.payload, back))
            total += back.shots;
    CHECK(total == 300);
    // A session's end drops what wasn't sent.
    s.OnLocal(Stat::Kill);
    s.Reset();
    CHECK(!s.Pending());

    // The host's totals at the staff roll and again at the results, once each.
    CHECK(HostTotalsDue(1, kPhaseStaffRoll) && HostTotalsDue(kPhaseStaffRoll, kPhaseResults));
    CHECK(!HostTotalsDue(kPhaseStaffRoll, kPhaseStaffRoll) && !HostTotalsDue(16, 1) && !HostTotalsDue(-1, 1));
}
// Failed-to-save on the guest's Options: only the options save (op 3, slot 0x15) goes through, and only from its own file.
void TestGuestMayWriteSave()
{
    CHECK(GuestMayWriteSave(3, 0x15, false, false));
    CHECK(!GuestMayWriteSave(3, 0, false, false));    // a slot save: only the host saves the game
    CHECK(!GuestMayWriteSave(3, 0x18, false, false)); // all slots (the clear save)
    CHECK(!GuestMayWriteSave(4, 0x15, false, false)); // op 4 (a copy) writes slots too
    CHECK(!GuestMayWriteSave(1, 0x15, false, false)); // create a blank file
    CHECK(!GuestMayWriteSave(3, 0x15, true, false));  // the host's record is in the borrowed slot's mirror
    CHECK(!GuestMayWriteSave(3, 0x15, false, true));  // one PC, one data0.bin: the mirror may be stale
    CHECK(IsLoopbackPeer("127.0.0.1"));
    CHECK(IsLoopbackPeer("127.0.0.1:27350"));
    CHECK(IsLoopbackPeer("LocalHost"));
    CHECK(IsLoopbackPeer("localhost:27350"));
    CHECK(IsLoopbackPeer("::1"));
    CHECK(!IsLoopbackPeer("192.168.1.20"));
    CHECK(!IsLoopbackPeer("localhost.example"));
    CHECK(!IsLoopbackPeer("12.7.0.1"));
    CHECK(!IsLoopbackPeer(""));
    CHECK(!IsLoopbackPeer(nullptr));
}

void TestNewGameFollow()
{
    NewGameFollow host(Player::Host), guest(Player::Guest);
    Outbox h, g;
    // The guest on its title follows: both start without a save record.
    host.OnHostNewGame(2, h);
    CHECK(host.Stage() == FollowStage::Offered && host.InOpening());
    NewGame ng;
    CHECK(TakeOne(h, SyncMessage::NewGame, ng) && ng.serial == 1 && ng.difficulty == 2);
    CHECK(guest.OnNewGame(ng, true, g));
    CHECK(guest.InOpening());
    NewGameAck ack;
    CHECK(TakeOne(g, SyncMessage::NewGameAck, ack) && ack.serial == 1 && ack.following == 1);
    host.OnAck(ack);
    CHECK(host.Stage() == FollowStage::Following);
    CHECK(host.HostStartsWithoutRecord() && host.Stage() == FollowStage::Started && !host.InOpening());
    CHECK(guest.GuestStartsWithoutRecord() && !guest.GuestStartsWithoutRecord());

    // A guest that can't follow (in a game): the host sends its record.
    host.Reset();
    guest.Reset();
    host.OnHostNewGame(1, h);
    CHECK(TakeOne(h, SyncMessage::NewGame, ng) && ng.serial == 2);
    CHECK(!guest.OnNewGame(ng, false, g));
    CHECK(TakeOne(g, SyncMessage::NewGameAck, ack) && ack.following == 0);
    host.OnAck(ack);
    CHECK(host.Stage() == FollowStage::Refused);
    CHECK(!host.HostStartsWithoutRecord());
    CHECK(!guest.GuestStartsWithoutRecord());

    // No answer by the first playable frame counts as a refusal; a late or stale answer changes nothing.
    host.OnHostNewGame(1, h);
    CHECK(TakeOne(h, SyncMessage::NewGame, ng) && ng.serial == 3);
    CHECK(!host.HostStartsWithoutRecord());
    host.OnAck(NewGameAck{3, 1});
    CHECK(host.Stage() == FollowStage::None);
    host.OnHostNewGame(1, h);
    host.OnAck(NewGameAck{3, 1}); // the answer to the game before
    CHECK(host.Stage() == FollowStage::Offered);
    host.OnAck(NewGameAck{4, 1});
    CHECK(host.Stage() == FollowStage::Following);
    // Back on the title before the first playable frame: nothing carries over to a loaded game.
    host.Reset();
    CHECK(!host.HostStartsWithoutRecord());
    // A host never follows.
    h.clear();
    CHECK(!host.OnNewGame(ng, true, h) && h.empty());
}

// Review O1: the guest's game didn't take the skip (the movie's fade-in): Esc again once a second while
// it still plays the opening, at most kPresses times; nothing once the opening is over.
void TestOpeningSkipRetry()
{
    OpeningSkipRetry r;
    CHECK(!r.Active() && !r.Due(5000, true)); // no skip decided: nothing
    r.OnSkip(1000);
    CHECK(r.Active());
    CHECK(!r.Due(1999, true) && r.Due(2000, true) && !r.Due(2001, true));
    int presses = 1;
    for (uint32_t t = 3000; t < 60000; t += 100)
        presses += r.Due(t, true) ? 1 : 0;
    CHECK(presses == OpeningSkipRetry::kPresses && !r.Active());
    // It took: the opening is over, no more presses.
    r.OnSkip(100000);
    CHECK(!r.Due(101000, false) && !r.Active() && !r.Due(102000, true));
    // Across the clock's wrap.
    r.OnSkip(0xFFFFFF00u);
    CHECK(!r.Due(0xFFFFFFF0u, true) && r.Due(0x000002E8u, true));
    r.Reset();
    CHECK(!r.Active());
}

void TestOpeningSkipVote()
{
    OpeningSkipVote host(Player::Host), guest(Player::Guest);
    host.Reset(7);
    guest.Reset(7);
    Outbox h, g;
    OpeningSkip k;
    // Both vote (the guest first): the host decides at its own vote and both press Esc.
    CHECK(guest.OnLocalVote(1000, g) == OpeningSkipAction::None);
    CHECK(TakeOne(g, SyncMessage::OpeningSkip, k) && k.kind == OpeningSkipKind::Vote && k.round == 0);
    CHECK(host.OnRemote(k, h) == OpeningSkipAction::None && host.Voted(Player::Guest));
    CHECK(host.OnLocalVote(1200, h) == OpeningSkipAction::PressEsc);
    CHECK(TakeOne(h, SyncMessage::OpeningSkip, k) && k.kind == OpeningSkipKind::Skip && k.round == 0);
    CHECK(guest.OnRemote(k, g) == OpeningSkipAction::PressEsc);
    CHECK(host.Round() == 1 && guest.Round() == 1 && !host.Voted(Player::Host) && !guest.Voted(Player::Guest));
    // Round 1: the host alone, then 5 s.
    CHECK(host.OnLocalVote(5000, h) == OpeningSkipAction::None);
    CHECK(TakeOne(h, SyncMessage::OpeningSkip, k) && k.kind == OpeningSkipKind::Vote && k.round == 1);
    CHECK(guest.OnRemote(k, g) == OpeningSkipAction::None && guest.Voted(Player::Host));
    CHECK(host.Update(9999, h) == OpeningSkipAction::None);
    CHECK(host.OnLocalVote(6000, h) == OpeningSkipAction::None && h.empty()); // a second press isn't a second vote
    CHECK(host.Update(10000, h) == OpeningSkipAction::PressEsc);
    CHECK(TakeOne(h, SyncMessage::OpeningSkip, k) && k.kind == OpeningSkipKind::Skip && k.round == 1);
    CHECK(guest.OnRemote(k, g) == OpeningSkipAction::PressEsc && guest.Round() == 2);
    // The guest alone never skips; a stale round or another opening's serial is ignored.
    CHECK(guest.OnLocalVote(20000, g) == OpeningSkipAction::None);
    CHECK(TakeOne(g, SyncMessage::OpeningSkip, k));
    CHECK(guest.OnRemote(OpeningSkip{7, OpeningSkipKind::Skip, 1}, g) == OpeningSkipAction::None);
    CHECK(guest.OnRemote(OpeningSkip{8, OpeningSkipKind::Skip, 2}, g) == OpeningSkipAction::None);
    CHECK(host.OnRemote(OpeningSkip{7, OpeningSkipKind::Skip, 2}, h) == OpeningSkipAction::None); // only the host decides
    // Encoding round trips; bad values are malformed.
    NewGame ng;
    CHECK(Decode(Encode(NewGame{9, 2}), ng) && ng.serial == 9 && ng.difficulty == 2);
    std::vector<uint8_t> bad = Encode(NewGame{9, 2});
    bad[4] = 3;
    CHECK(!Decode(bad, ng));
    bad = Encode(OpeningSkip{1, OpeningSkipKind::Skip, 0});
    bad[4] = 2;
    CHECK(!Decode(bad, k));
}

// M19: the host's Load Game, offered to the guest; the session starts without a second record.
void TestLoadFollow()
{
    LoadFollow host(Player::Host), guest(Player::Guest);
    Outbox h, g;
    NewGame m;
    NewGameAck a;
    host.OnHostLoad(4, h);
    CHECK(host.Stage() == LoadStage::Offered);
    CHECK(TakeOne(h, SyncMessage::LoadGame, m) && m.serial == 4);
    CHECK(guest.OnLoadGame(m, true, g) && guest.Stage() == LoadStage::Following);
    CHECK(TakeOne(g, SyncMessage::LoadGameAck, a) && a.serial == 4 && a.following == 1);
    host.OnAck(NewGameAck{3, 0}); // another start's answer
    CHECK(host.Stage() == LoadStage::Offered);
    host.OnAck(a);
    CHECK(host.Stage() == LoadStage::Following);
    // No record sent at the caption (e.g. the capture failed): the old join at the first playable frame.
    CHECK(!LoadFollow(host).HostStartsWithoutRecord());
    host.OnGuestCaptionReady(4); // before the record went out: not proof of the load
    host.OnRecordSent();
    // Review S4: sent, but the guest never reached its caption with it (its load failed, or the caption
    // timed out alone): the join freeze, not a session on two different games.
    CHECK(!LoadFollow(host).HostStartsWithoutRecord());
    host.OnGuestCaptionReady(3); // another start's
    CHECK(!LoadFollow(host).HostStartsWithoutRecord());
    host.OnGuestCaptionReady(4);
    CHECK(host.HostStartsWithoutRecord() && host.Stage() == LoadStage::None);
    CHECK(!host.HostStartsWithoutRecord()); // once
    // A new load forgets the last one's readiness.
    host.OnHostLoad(9, h);
    CHECK(TakeOne(h, SyncMessage::LoadGame, m));
    host.OnAck(NewGameAck{9, 1});
    host.OnRecordSent();
    CHECK(!LoadFollow(host).HostStartsWithoutRecord());
    host.Reset();
    // The guest can't follow: refused, the record joins it as before.
    host.OnHostLoad(5, h);
    CHECK(TakeOne(h, SyncMessage::LoadGame, m));
    CHECK(!guest.OnLoadGame(m, false, g) && guest.Stage() == LoadStage::None);
    CHECK(TakeOne(g, SyncMessage::LoadGameAck, a) && a.following == 0);
    host.OnAck(a);
    CHECK(host.Stage() == LoadStage::Refused);
    host.OnRecordSent();
    CHECK(!host.HostStartsWithoutRecord());
    // Roles: a guest never offers, a host never answers.
    guest.OnHostLoad(6, g);
    CHECK(g.empty() && !host.OnLoadGame(m, true, h) && h.empty());
}

// M19: the start caption, held on both and opened together, then the skip vote (both players).
void TestCaptionSync()
{
    JoinSignal s;
    // The host first (a load: it waits for the guest's load), RTT 40 ms, the guest's take-in 8 ms.
    {
        CaptionSync host(Player::Host), guest(Player::Guest);
        host.Expect(4);
        guest.Expect(4);
        CHECK(!host.OwnsEsc());
        auto o = host.OnLocalReached(1000, 0);
        CHECK(host.Holding() && !o.release && !o.send && host.OwnsEsc());
        CHECK(!host.Update(30000).release);
        o = guest.OnLocalReached(9000, 8);
        CHECK(guest.Holding() && o.send && o.type == SyncMessage::CaptionReady && o.message.serial == 4 && o.message.delayMs == 8);
        o = host.OnRemote(SyncMessage::CaptionReady, o.message, 40.0f, 9020);
        CHECK(o.send && o.type == SyncMessage::CaptionGo && o.message.delayMs == 28 && !o.release && host.Holding());
        auto go = guest.OnRemote(SyncMessage::CaptionGo, o.message, 40.0f, 9040);
        CHECK(go.release && guest.Showing());
        CHECK(!host.Update(9047).release && host.Update(9048).release && host.Showing());
        // Votes: the guest alone never skips; the host's vote then skips both.
        CHECK(guest.OnLocalVote().send && guest.Voted(Player::Guest));
        CHECK(!guest.OnLocalVote().send); // one vote per player
        s = JoinSignal{4, 0};
        o = host.OnRemote(SyncMessage::CaptionVote, s, 40.0f, 9500);
        CHECK(!o.skip && host.Voted(Player::Guest) && host.Showing());
        CHECK(host.Update(99999).release == false); // no host-alone timeout for the caption
        o = host.OnLocalVote();
        CHECK(o.skip && o.send && o.type == SyncMessage::CaptionSkip && host.Stage() == CaptionStage::Done);
        CHECK(guest.OnRemote(SyncMessage::CaptionSkip, o.message, 40.0f, 9600).skip && guest.Stage() == CaptionStage::Done);
        CHECK(!guest.OwnsEsc() && !host.OwnsEsc());
    }
    // Review S9: the guest's vote arrives while the host still waits out its delay (the guest opened as
    // the go arrived). It counts; the host's own vote then skips both.
    {
        CaptionSync host(Player::Host), guest(Player::Guest);
        host.Expect(6);
        guest.Expect(6);
        host.OnLocalReached(1000, 0);
        auto r = guest.OnLocalReached(1010, 8);
        auto o = host.OnRemote(SyncMessage::CaptionReady, r.message, 40.0f, 1020); // release at 1048
        CHECK(o.type == SyncMessage::CaptionGo && host.Holding());
        CHECK(guest.OnRemote(SyncMessage::CaptionGo, o.message, 40.0f, 1040).release);
        auto v = guest.OnLocalVote();
        CHECK(v.send && v.type == SyncMessage::CaptionVote);
        o = host.OnRemote(SyncMessage::CaptionVote, v.message, 40.0f, 1045);
        CHECK(!o.skip && host.Voted(Player::Guest) && host.Holding()); // not shown here yet: no skip
        CHECK(!host.OnLocalVote().send);                                // nor a vote before it shows
        CHECK(host.Update(1048).release && host.Showing() && host.Voted(Player::Guest));
        o = host.OnLocalVote();
        CHECK(o.skip && o.type == SyncMessage::CaptionSkip);
        // Before the go (the host still waits for the guest): a vote can't exist yet, and is ignored.
        CaptionSync h2(Player::Host);
        h2.Expect(7);
        h2.OnLocalReached(0, 0);
        h2.OnRemote(SyncMessage::CaptionVote, JoinSignal{7, 0}, 0.0f, 10);
        CHECK(!h2.Voted(Player::Guest));
    }
    // The guest first (a new game: its opening ended first): the host's go goes out at its own arrival.
    {
        CaptionSync host(Player::Host), guest(Player::Guest);
        host.Expect(2);
        guest.Expect(2);
        auto r = guest.OnLocalReached(100, 600); // a slow frame: capped
        CHECK(r.message.delayMs == CaptionSync::kMaxDelayMs);
        CHECK(!host.OnRemote(SyncMessage::CaptionReady, r.message, 0.0f, 120).send); // not there yet
        auto o = host.OnLocalReached(300, 0);
        CHECK(o.send && o.type == SyncMessage::CaptionGo && o.message.delayMs == 500 && !o.release);
        CHECK(host.Update(800).release);
        CHECK(guest.OnRemote(SyncMessage::CaptionGo, o.message, 0.0f, 790).release && guest.Showing());
        // The host votes first; the guest's vote reaches the host, which skips.
        CHECK(host.OnLocalVote().type == SyncMessage::CaptionVote);
        CHECK(guest.OnRemote(SyncMessage::CaptionVote, JoinSignal{2, 0}, 0.0f, 900).skip == false);
        CHECK(guest.Voted(Player::Host));
        auto v = guest.OnLocalVote();
        CHECK(v.send && v.type == SyncMessage::CaptionVote && !v.skip); // the guest never decides
        CHECK(host.OnRemote(SyncMessage::CaptionVote, v.message, 0.0f, 950).skip);
        // RTT 0 and no take-in: the host opens at once.
        CaptionSync h2(Player::Host);
        h2.Expect(3);
        h2.OnRemote(SyncMessage::CaptionReady, JoinSignal{3, 0}, 0.0f, 0);
        CHECK(h2.OnLocalReached(10, 0).release && h2.Showing());
    }
    // Stale serials, nothing expected, timeouts, a reset while held, a natural close.
    {
        CaptionSync host(Player::Host), guest(Player::Guest);
        CHECK(!host.OnLocalReached(0, 0).send && host.Stage() == CaptionStage::Idle); // solo: the game's own caption
        host.Expect(5);
        host.OnLocalReached(0, 0);
        CHECK(!host.OnRemote(SyncMessage::CaptionReady, JoinSignal{4, 0}, 0.0f, 10).send);
        CHECK(!host.Update(CaptionSync::kHostTimeoutMs).release);
        auto o = host.Update(CaptionSync::kHostTimeoutMs + 1);
        CHECK(o.release && host.Stage() == CaptionStage::Done && !host.OwnsEsc());
        CHECK(!host.OnLocalVote().send); // released alone: no vote
        guest.Expect(5);
        guest.OnLocalReached(1000, 0);
        CHECK(!guest.OnRemote(SyncMessage::CaptionGo, JoinSignal{6, 0}, 0.0f, 1100).release);
        CHECK(guest.Update(1000 + CaptionSync::kGuestTimeoutMs + 1).release && guest.Stage() == CaptionStage::Done);
        guest.Expect(7);
        guest.OnLocalReached(0, 0);
        o = guest.Reset("disconnected");
        CHECK(o.release && guest.Stage() == CaptionStage::Idle);
        CHECK(!guest.Reset("again").release);
        host.Expect(8);
        host.OnRemote(SyncMessage::CaptionReady, JoinSignal{8, 0}, 0.0f, 0);
        host.OnLocalReached(0, 0);
        CHECK(host.Showing());
        host.OnClosed();
        CHECK(host.Stage() == CaptionStage::Done && !host.OnRemote(SyncMessage::CaptionVote, JoinSignal{8, 0}, 0.0f, 0).skip);
        CHECK(!guest.OnRemote(SyncMessage::CaptionSkip, JoinSignal{8, 0}, 0.0f, 0).skip); // not showing
    }
}

void TestSkipJoinCaption()
{
    // The mid-game join: the guest loads the host's record while the host is frozen for it.
    CHECK(SkipJoinCaption(Player::Guest, true, true, CaptionStage::Idle));
    CHECK(SkipJoinCaption(Player::Guest, true, true, CaptionStage::Done)); // a previous caption's vote is over
    // A followed New Game or Load Game: the caption together (no JoinHold either), skipped only by vote.
    for (auto st : {CaptionStage::Expected, CaptionStage::Holding, CaptionStage::Showing})
    {
        CHECK(!SkipJoinCaption(Player::Guest, true, false, st));
        CHECK(!SkipJoinCaption(Player::Guest, true, true, st));
    }
    // A followed load whose handshake timed out (opened alone): no host frozen for it, the caption plays.
    CHECK(!SkipJoinCaption(Player::Guest, true, false, CaptionStage::Done));
    // Solo play, or a guest's own start with no record coming: no change.
    CHECK(!SkipJoinCaption(Player::Guest, false, false, CaptionStage::Idle));
    CHECK(!SkipJoinCaption(Player::Guest, false, true, CaptionStage::Idle)); // the hold came, the load hasn't started
    // The host never skips its caption this way (it's the one frozen, at its first playable frame).
    CHECK(!SkipJoinCaption(Player::Host, true, true, CaptionStage::Idle));
    // A disconnect drops the hold: the caption plays.
    CHECK(!SkipJoinCaption(Player::Guest, true, false, CaptionStage::Idle));
}

// A player's arrange node moved into the room its unit is in (FixPlayerNodes before a capture): the
// tr1e case, Billy's node 46 still in tr21's list (15) with Rebecca's in tr1e's (6).
void TestMoveToRoom()
{
    std::vector<uint8_t> arrange(kArrangeSize);
    ArrangeView view(arrange.data(), arrange.size());
    for (uint16_t r = 0; r < kRoomCount; r++)
        view.SetHead(r, -1);
    for (uint16_t slot = 0; slot < kArrangeNodes; slot++)
    {
        StoreI32(view.NodePtr(slot) + kNodeNext, -1);
        StoreI32(view.NodePtr(slot) + kNodeRoom, -1);
    }
    FreeList none;
    auto node = [](uint32_t type) {
        Node n;
        StoreI32(n.bytes.data() + kNodeRecordType, static_cast<int32_t>(type));
        return n;
    };
    view.WriteNode(15, 43, node(1), none);
    view.WriteNode(15, 46, node(5), none);
    view.WriteNode(15, 84, node(0x70), none);
    view.WriteNode(6, 24, node(0x51), none);
    view.WriteNode(6, 60, node(0x51), none);
    StoreI32(view.NodePtr(46) + 0x40, 250); // contents stay

    CHECK(view.MoveToRoom(43, 6)); // Rebecca first (a head of its list), into the middle of room 6's
    CHECK(view.MoveToRoom(46, 6));
    CHECK((view.Slots(15) == std::vector<uint16_t>{84}));
    CHECK((view.Slots(6) == std::vector<uint16_t>{24, 43, 46, 60}));
    CHECK(view.NodeRoom(46) == 6 && LoadI32(view.NodePtr(46) + kNodeRecordType) == 5 && LoadI32(view.NodePtr(46) + 0x40) == 250);
    CHECK(!view.MoveToRoom(46, 6));          // already there
    CHECK(!view.MoveToRoom(500, 6));         // a free node
    CHECK(!view.MoveToRoom(46, kRoomCount)); // past the room table
    CHECK(!view.MoveToRoom(kArrangeNodes, 6));
    CHECK(view.MoveToRoom(84, 7));           // the last node of a list: the list empties
    CHECK(view.Slots(15).empty() && (view.Slots(7) == std::vector<uint16_t>{84}));
    CHECK((view.Slots(6) == std::vector<uint16_t>{24, 43, 46, 60}));
}

// The players in a captured record (15 Dec 2026): Rebecca (host) in tr1e (list 6, node 43), the
// puppet Billy parked there while the guest's Billy is in tr21 (list 15, node 46). The host puts the
// partner's node where the guest is, then swaps the players so the guest's load builds tr21.
void TestRecordPlayers()
{
    std::vector<uint8_t> record(0x1C850);
    uint8_t* fields = record.data() + kRecordArrange + kRecordPlayerRooms;
    StoreI32(fields, 6);
    StoreI32(fields + 4, 6);
    StoreI32(fields + 8, 43);
    StoreI32(fields + 12, 46);
    CHECK(!SwapRecordPlayers(record.data(), record.size())); // one room: nothing to swap
    const float pos[3] = {297.0f, 250.0f, 180.0f};
    CHECK(PlaceRecordPartner(record.data(), record.size(), 15, pos, -2.32f));
    RecordPlayers r;
    CHECK(ReadRecordPlayers(record.data(), record.size(), r));
    CHECK(r.controlledRoom == 6 && r.partnerRoom == 15 && r.controlledSlot == 43 && r.partnerSlot == 46);
    // Node 46's record: pos at node +0x28 (record +0x20), rot[1] at node +0x38. The record's node 0
    // is at +0x154 (0x4115D0 writes next and room at +0/+4 of each node, the record from +8); the
    // scale and removed bytes at node +0x40 stay (a yaw written there 8 bytes late hid Billy).
    uint8_t* nodeW = record.data() + 0x154 + 46 * 0x5C;
    nodeW[0x40] = 100;
    nodeW[0x41] = 0;
    CHECK(PlaceRecordPartner(record.data(), record.size(), 15, pos, -2.32f));
    CHECK(nodeW[0x40] == 100 && nodeW[0x41] == 0);
    const uint8_t* node = nodeW;
    float x, z, yaw;
    std::memcpy(&x, node + 0x28, 4);
    std::memcpy(&z, node + 0x30, 4);
    std::memcpy(&yaw, node + 0x38, 4);
    CHECK(x == 297.0f && z == 180.0f && yaw == -2.32f);
    CHECK(LoadI32(record.data() + 0x154 + 0x1C628) == 15);

    CHECK(SwapRecordPlayers(record.data(), record.size()));
    CHECK(ReadRecordPlayers(record.data(), record.size(), r));
    CHECK(r.controlledRoom == 15 && r.partnerRoom == 6 && r.controlledSlot == 46 && r.partnerSlot == 43);
    // Load Game in step (16 Dec 2026): a save's controlled node is the saving player's character. The
    // guest's record is swapped only when that isn't the guest's character (node type at node +0xC:
    // 5 and up Billy, 0x60F0C5).
    {
        std::vector<uint8_t> save(0x1C850, 0);
        uint8_t* f = save.data() + 0x154 + 0x1C624;
        StoreI32(f, 97);      // Rebecca in dm0b (controlled: the host saved)
        StoreI32(f + 4, 33);  // Billy in tr21
        StoreI32(f + 8, 43);
        StoreI32(f + 12, 46);
        StoreI32(save.data() + 0x154 + 43 * 0x5C + 0x0C, 2);
        StoreI32(save.data() + 0x154 + 46 * 0x5C + 0x0C, 5);
        CHECK(RecordControlledCharacter(save.data(), save.size()) == 1);
        std::vector<uint8_t> forRebecca = save;
        CHECK(!SwapRecordPlayersFor(forRebecca.data(), forRebecca.size(), false)); // the guest plays Rebecca: as saved
        CHECK(forRebecca == save);
        CHECK(SwapRecordPlayersFor(save.data(), save.size(), true)); // the guest plays Billy: his room, him controlled
        CHECK(ReadRecordPlayers(save.data(), save.size(), r));
        CHECK(r.controlledRoom == 33 && r.partnerRoom == 97 && r.controlledSlot == 46 && r.partnerSlot == 43);
        CHECK(RecordControlledCharacter(save.data(), save.size()) == 2);
        CHECK(!SwapRecordPlayersFor(save.data(), save.size(), true)); // already Billy's: unchanged
        StoreI32(save.data() + 0x154 + 0x1C628, 33); // one room: nothing to swap
        CHECK(!SwapRecordPlayersFor(save.data(), save.size(), false));
        StoreI32(save.data() + 0x154 + 0x1C62C, -1); // no controlled node
        CHECK(RecordControlledCharacter(save.data(), save.size()) == 0);
    }

    // No partner node (-1), or one past the record's 1000 nodes: nothing placed.
    StoreI32(fields + 12, -1);
    CHECK(!PlaceRecordPartner(record.data(), record.size(), 15, pos, 0.0f));
    StoreI32(fields + 12, 1000);
    CHECK(!PlaceRecordPartner(record.data(), record.size(), 15, pos, 0.0f));
    StoreI32(fields + 4, -1);
    CHECK(!SwapRecordPlayers(record.data(), record.size()));
    CHECK(!ReadRecordPlayers(record.data(), 0x1C700, r)); // too short
}

// The players' own nodes stay out of a room as sent (Snapshot, its hash) and as taken (ApplyRoom): the
// host's tr00 list had Billy's node 46, the guest's didn't (its Billy's node was in another list), and the
// guest's hand-off snapshot of tr00 freed the host's node 46; the next capture had no Billy.
// A variant room's nodes are in its base room's list (tr1f = 31 in tr07's list 7): a pickup claim names the variant
// (the room the player stands in). Before SetListRoom the host found no item there and refused every guest pickup.
void TestVariantRoomItems()
{
    std::vector<uint8_t> mem(kArrangeSize);
    ArrangeView v(mem.data(), mem.size());
    for (uint16_t r = 0; r < kRoomCount; r++)
        v.SetHead(r, -1);
    for (uint16_t slot = 0; slot < kArrangeNodes; slot++)
    {
        StoreI32(v.NodePtr(slot) + kNodeNext, -1);
        StoreI32(v.NodePtr(slot) + kNodeRoom, -1);
    }
    Node bottle;
    StoreI32(bottle.bytes.data() + kNodeRecordType, 0x71);
    FreeList none;
    v.WriteNode(7, 589, bottle, none);
    CHECK(v.HasItem(7, 589) && !v.HasItem(31, 589));
    v.SetListRoom([](uint16_t room) { return room == 31 ? uint16_t{7} : room; });
    CHECK(v.HasItem(7, 589) && v.HasItem(31, 589) && v.InRoom(589, 31));
    CHECK(!v.HasItem(30, 589) && !v.InRoom(589, 6));
    v.RemovePickup(7, 589, none);
    CHECK(!v.HasItem(31, 589));
}

// The other player took the item while this PC's take screen was open: the screen's late confirm is taken back out,
// once the game is back in normal play and kSettleMs after the rise; this PC's own pickups of the item are not.
void TestPickupGuard()
{
    constexpr uint64_t kSettle = PickupGuard::kSettleMs;
    PickupGuard g;
    CHECK(g.Check(5, true, 0) == 0); // not armed
    g.Arm(38, 1, 0, 1000);
    CHECK(g.Armed() && g.Item() == 38);
    CHECK(g.Check(0, false, 1500) == 0 && g.Armed()); // the screen still open
    CHECK(g.Check(1, false, 2000) == 0 && g.Armed()); // the late confirm: waits for normal play
    CHECK(g.Check(1, true, 2100) == 0 && g.Armed());  // in play, not settled
    CHECK(g.Check(1, true, 2000 + kSettle) == 1 && !g.Armed()); // one back out, then disarmed
    CHECK(g.Check(2, true, 9000) == 0);
    // A pickup of the item here (another unit of it: this player's own fresh drop) is no late confirm, whether its
    // pickup event comes before the bag's rise or (as in the game, ~1.5 s after the confirm) after it.
    g.Arm(38, 1, 1, 10000);
    g.OnLocalPickup(9, 1);
    CHECK(g.Check(2, false, 10100) == 0); // its confirm
    g.OnLocalPickup(38, 1);               // its pickup event
    CHECK(g.Check(2, true, 10100 + kSettle + 1000) == 0 && g.Armed());
    // ...and the late confirm of the taken one on top of it: one back out.
    CHECK(g.Check(3, true, 14000) == 0);
    CHECK(g.Check(3, true, 14000 + kSettle) == 1 && !g.Armed());
    // Expired with no rise: disarmed. A rise only after the window: not the confirm.
    g.Arm(38, 1, 0, 20000);
    CHECK(g.Check(0, true, 20000 + PickupGuard::kWindowMs + 1) == 0 && !g.Armed());
    g.Arm(38, 1, 0, 30000);
    CHECK(g.Check(1, true, 30000 + PickupGuard::kWindowMs + 1) == 0 && !g.Armed());
    // A rise inside the window is judged after it too.
    g.Arm(38, 1, 0, 35000);
    CHECK(g.Check(1, false, 35000 + PickupGuard::kWindowMs - 10) == 0);
    CHECK(g.Check(1, true, 35000 + PickupGuard::kWindowMs - 10 + kSettle) == 1);
    // Used meanwhile, then the confirm: counts from the lower base; at most the item's amount.
    g.Arm(38, 1, 2, 40000);
    CHECK(g.Check(1, true, 40100) == 0);
    CHECK(g.Check(3, true, 40200) == 0);
    CHECK(g.Check(3, true, 40200 + kSettle) == 1);
    g.Arm(15, 0, 0, 50000);
    CHECK(g.Check(4, true, 50100) == 0 && g.Check(4, true, 50100 + kSettle) == 1);
    // An exchange that gives this player the same item must not be mistaken for the late pickup.
    g.Arm(99, 1, 0, 60000);
    g.OnBagTransfer(1);
    CHECK(g.Check(1, true, 60100) == 0);
    CHECK(g.Check(1, true, 60100 + kSettle) == 0);
    CHECK(g.Check(2, true, 61000) == 0);
    CHECK(g.Check(2, true, 61000 + kSettle) == 1);
}

// The guest drops an item in the host's room and takes it back before the host's answer (its slot) arrives, with the
// host's answer on another slot: the pickup goes out for the host's slot. Claimed by the guest's temp slot, the host
// refused it (nothing there) and the guest's bag gave it back: the item was in neither bag.
void TestOwnDropTakenBeforeAnswer()
{
    World w(21);
    w.latencyMs = 300;
    w.Start();
    w.host.MoveTo(1);
    w.guest.MoveTo(1);
    w.Run(1000);
    // The host's game holds dynamic slot 1000 for something of its own: it puts the guest's drop at 1001.
    w.host.freeDynamic.erase(1000);
    uint16_t temp = w.guest.Drop(1, 0x60);
    CHECK(temp == 1000);
    CHECK(!w.guest.Pickup(1, temp)); // waits for the owner's slot
    w.Run(2000);
    CHECK(w.guest.pickupsSent == 1 && w.guest.undoPickups == 0 && w.host.claimsKept == 0);
    CHECK(w.guest.s.Rooms().PendingDrops() == 0);
    bool onFloor = false;
    for (auto s : w.host.view.Slots(1))
        onFloor = onFloor || LoadI32(w.host.view.NodePtr(s) + kNodeRecordId) == 0x60;
    CHECK(!onFloor);
    w.host.freeDynamic.insert(1000);
    CHECK(w.RoomsEqual());
    // The answer first (the usual order): the pickup goes out at once for the slot it got.
    uint16_t again = w.guest.Drop(1, 0x61);
    w.Run(1000);
    CHECK(w.guest.Pickup(1, again));
    w.Run(1000);
    CHECK(w.guest.undoPickups == 0 && w.RoomsEqual());
}

// Open items day (16 Dec 2026): two guest drops in flight at once, each taken back before its answer, with both
// answers on other slots than the guest's temporary ones (the host's game holds 1000 and 1001). Then two more,
// of which only the first is taken back: the second stays on the floor on both PCs.
void TestTwoOwnDropsTakenBeforeAnswer()
{
    World w(23);
    w.latencyMs = 300;
    w.Start();
    w.host.MoveTo(1);
    w.guest.MoveTo(1);
    w.Run(1000);
    w.host.freeDynamic.erase(1000);
    w.host.freeDynamic.erase(1001);
    uint16_t t1 = w.guest.Drop(1, 0x62);
    uint16_t t2 = w.guest.Drop(1, 0x63);
    CHECK(t1 != t2);
    CHECK(w.guest.s.Rooms().PendingDrops() == 2);
    CHECK(!w.guest.Pickup(1, t1));
    CHECK(!w.guest.Pickup(1, t2));
    w.Run(2000);
    CHECK(w.guest.pickupsSent == 2 && w.guest.undoPickups == 0 && w.host.claimsKept == 0);
    CHECK(w.guest.s.Rooms().PendingDrops() == 0);
    auto onHostFloor = [&](int32_t id)
    {
        int n = 0;
        for (auto s : w.host.view.Slots(1))
            n += LoadI32(w.host.view.NodePtr(s) + kNodeRecordId) == id;
        return n;
    };
    CHECK(onHostFloor(0x62) == 0 && onHostFloor(0x63) == 0);
    w.host.freeDynamic.insert({1000, 1001}); // RoomsEqual compares the free lists too
    CHECK(w.RoomsEqual());
    w.host.freeDynamic.erase(1000);
    w.host.freeDynamic.erase(1001);

    uint16_t t3 = w.guest.Drop(1, 0x64);
    uint16_t t4 = w.guest.Drop(1, 0x65);
    CHECK(t3 != t4 && w.guest.s.Rooms().PendingDrops() == 2);
    CHECK(!w.guest.Pickup(1, t3));
    w.Run(2000);
    CHECK(w.guest.pickupsSent == 3 && w.guest.undoPickups == 0);
    CHECK(w.guest.s.Rooms().PendingDrops() == 0);
    CHECK(onHostFloor(0x64) == 0 && onHostFloor(0x65) == 1);
    w.host.freeDynamic.insert(1000);
    w.host.freeDynamic.insert(1001);
    CHECK(w.RoomsEqual());
}

// The owner refuses a claim only for an item in its own bag.
void TestPickupClaims()
{
    World w(22);
    w.latencyMs = 40;
    w.Start();
    w.host.MoveTo(1);
    w.guest.MoveTo(1);
    w.Run(500);
    // The host took it first: refused, the guest takes it back out.
    w.host.Pickup(1, 5);
    w.guest.Pickup(1, 5);
    w.Run(500);
    CHECK(w.guest.undoPickups == 1 && w.host.claimsKept == 0);
    // The same pickup claimed twice: accepted once, the second changes nothing.
    w.guest.Pickup(1, 6);
    w.guest.s.LocalEvent(w.guest.out, [&](RoomSync& rs, Outbox& o) { rs.SendPickup(1, 6, 11, 1, o); });
    w.Run(500);
    CHECK(w.guest.undoPickups == 1 && w.host.claimsRepeated == 1 && !w.host.view.HasItem(1, 6));
    // A claim for an item the host doesn't have at that slot (another item there, nobody took it here): not
    // refused, and the host's own item there stays.
    StoreI32(w.guest.view.NodePtr(7) + kNodeRecordId, 0x77);
    w.guest.Pickup(1, 7);
    w.Run(500);
    CHECK(w.guest.undoPickups == 1 && w.host.claimsKept == 1 && w.host.view.HasItem(1, 7, 12));
    CHECK(!w.host.view.HasItem(1, 7, 0x77) && w.host.view.HasItem(1, 7));
}
// Room hashes take the record's position and rotation with a tolerance: the store round trip's ulps and -0.0 don't
// make two PCs' rooms differ; a real move does.
void TestRoomHashTolerance()
{
    auto room = [](uint32_t yawBits, float x, float y) {
        RoomNodes r;
        r.room = 7;
        RoomNodeEntry e;
        e.slot = 590;
        StoreI32(e.node.bytes.data() + kNodeRoom, 7);
        StoreI32(e.node.bytes.data() + kNodeRecordType, 0x71);
        StoreI32(e.node.bytes.data() + kNodeRecordId, 38);
        uint32_t xb, yb;
        std::memcpy(&xb, &x, 4);
        std::memcpy(&yb, &y, 4);
        StoreI32(e.node.bytes.data() + 0x28, static_cast<int32_t>(xb));
        StoreI32(e.node.bytes.data() + 0x2C, static_cast<int32_t>(yb));
        StoreI32(e.node.bytes.data() + 0x38, static_cast<int32_t>(yawBits));
        r.nodes.push_back(e);
        return r;
    };
    uint64_t base = HashRoom(room(0xBFC90FDA, 810.24f, 2.86e-6f));
    CHECK(HashRoom(room(0xBFC90FD9, 810.24f, 2.86e-6f)) == base);           // the yaw one ulp off
    CHECK(HashRoom(room(0xBFC90FDA, 810.24f, 0.0f)) == base);               // y: 2.9e-6 against 0
    CHECK(HashRoom(room(0xBFC90FDA, 810.24f, -0.0f)) == base);              // -0.0
    CHECK(HashRoom(room(0x80000000, 810.24f, 0.0f)) == HashRoom(room(0, 810.24f, 0.0f)));
    float x1 = 810.24f;
    uint32_t xb;
    std::memcpy(&xb, &x1, 4);
    xb += 3; // three ulps
    float x3;
    std::memcpy(&x3, &xb, 4);
    CHECK(HashRoom(room(0xBFC90FDA, x3, 0.0f)) == base);
    CHECK(HashRoom(room(0xBFC90FDA, 811.24f, 0.0f)) != base);               // moved one unit
    CHECK(HashRoom(room(0x3FC90FDA, 810.24f, 0.0f)) != base);               // turned around
    // Other bytes stay exact.
    RoomNodes other = room(0xBFC90FDA, 810.24f, 0.0f);
    StoreI32(other.nodes[0].node.bytes.data() + kNodeRecordId, 39);
    CHECK(HashRoom(other) != base);
}
// Open items day (16 Dec 2026): the rooms a join sends after the record: a fixed object (slot from 1000, type 0x70)
// with its store word (+0x48) set. Not: a fixed object never stored, an item, a slot below 1000.
void TestStoredFixedRooms()
{
    std::vector<uint8_t> mem(kArrangeSize);
    ArrangeView v(mem.data(), mem.size());
    for (uint16_t r = 0; r < kRoomCount; r++)
        v.SetHead(r, -1);
    for (uint16_t slot = 0; slot < kArrangeNodes; slot++)
    {
        StoreI32(v.NodePtr(slot) + kNodeNext, -1);
        StoreI32(v.NodePtr(slot) + kNodeRoom, -1);
    }
    FreeList none;
    auto node = [](int32_t type, int32_t stored) {
        Node n;
        StoreI32(n.bytes.data() + kNodeRecordType, type);
        StoreI32(n.bytes.data() + kNodeFixedStored, stored);
        return n;
    };
    v.WriteNode(8, 1004, node(kFixedRecordType, 0x100), none);  // tr08, stored
    v.WriteNode(8, 1005, node(kFixedRecordType, 0x100), none);
    v.WriteNode(24, 1087, node(kFixedRecordType, 0), none);     // pl18, never stored here
    v.WriteNode(7, 1010, node(kItemRecordType, 0x100), none);   // a dropped item
    v.WriteNode(6, 200, node(kFixedRecordType, 0x100), none);   // below the first dynamic slot
    CHECK((v.RoomsWithStoredFixed() == std::vector<uint16_t>{8}));
    v.WriteNode(24, 1087, node(kFixedRecordType, 0x100), none);
    CHECK((v.RoomsWithStoredFixed() == std::vector<uint16_t>{8, 24}));
}

void TestPlayerNodesStayOut()
{
    auto fresh = [](std::vector<uint8_t>& a) {
        ArrangeView v(a.data(), a.size());
        for (uint16_t r = 0; r < kRoomCount; r++)
            v.SetHead(r, -1);
        for (uint16_t slot = 0; slot < kArrangeNodes; slot++)
        {
            StoreI32(v.NodePtr(slot) + kNodeNext, -1);
            StoreI32(v.NodePtr(slot) + kNodeRoom, -1);
        }
    };
    auto node = [](uint32_t type, int32_t extra) {
        Node n;
        StoreI32(n.bytes.data() + kNodeRecordType, static_cast<int32_t>(type));
        StoreI32(n.bytes.data() + 0x40, extra);
        return n;
    };
    FreeList none;
    std::vector<uint8_t> hostMem(kArrangeSize), guestMem(kArrangeSize);
    fresh(hostMem);
    fresh(guestMem);
    ArrangeView host(hostMem.data(), hostMem.size()), guest(guestMem.data(), guestMem.size());
    host.SetPlayerSlots(43, 46);
    guest.SetPlayerSlots(46, 43); // the guest controls Billy
    host.WriteNode(0, 10, node(0x71, 1), none);
    host.WriteNode(0, 43, node(2, 150), none);
    host.WriteNode(0, 46, node(5, 250), none);
    guest.WriteNode(0, 10, node(0x71, 1), none);
    guest.WriteNode(0, 43, node(2, 113), none); // Rebecca's node with other contents
    guest.WriteNode(15, 46, node(5, 250), none); // the guest's Billy node in another room's list
    // Sent without the players' nodes: the same room hashes the same on both PCs.
    auto snap = guest.Snapshot(0);
    CHECK(snap.nodes.size() == 1 && snap.nodes[0].slot == 10);
    CHECK(host.HashOf(0) == guest.HashOf(0));
    // Taken: a changed item and a new one; the host's players' nodes stay where they are.
    guest.WriteNode(0, 10, node(0x71, 2), none);
    guest.WriteNode(0, 77, node(0x71, 3), none);
    host.ApplyRoom(guest.Snapshot(0), none);
    CHECK((host.Slots(0) == std::vector<uint16_t>{10, 43, 46, 77}));
    CHECK(host.NodeRoom(46) == 0 && LoadI32(host.NodePtr(46) + 0x40) == 250 && LoadI32(host.NodePtr(43) + 0x40) == 150);
    CHECK(LoadI32(host.NodePtr(10) + 0x40) == 2);
    // A room from an older build that still has a player's node: that entry isn't written.
    RoomNodes old = guest.Snapshot(0);
    RoomNodeEntry e;
    e.slot = 46;
    e.node = node(5, 1);
    old.nodes.push_back(e);
    host.ApplyRoom(old, none);
    CHECK(LoadI32(host.NodePtr(46) + 0x40) == 250 && host.NodeRoom(46) == 0);
    // Without player slots (before SetPlayerSlots) the old rule: the node missing from the room is freed.
    std::vector<uint8_t> plainMem(kArrangeSize);
    fresh(plainMem);
    ArrangeView plain(plainMem.data(), plainMem.size());
    plain.WriteNode(0, 10, node(0x71, 1), none);
    plain.WriteNode(0, 46, node(5, 250), none);
    plain.ApplyRoom(snap, none);
    CHECK(plain.NodeRoom(46) == -1 && (plain.Slots(0) == std::vector<uint16_t>{10}));
    // FixPlayerNodes takes a freed player node back (off the free list) into its unit's room.
    std::vector<uint16_t> taken;
    FreeList track;
    track.take = [&](uint16_t slot) { taken.push_back(slot); };
    CHECK(!plain.MoveToRoom(46, 6));         // free, no free list: nothing
    CHECK(plain.MoveToRoom(46, 6, &track));  // taken back
    CHECK((taken == std::vector<uint16_t>{46}) && plain.NodeRoom(46) == 6 && (plain.Slots(6) == std::vector<uint16_t>{46}));
    CHECK(LoadI32(plain.NodePtr(46) + kNodeRecordType) == 5 && LoadI32(plain.NodePtr(46) + 0x40) == 250);
    CHECK(!plain.MoveToRoom(46, 6, &track)); // already there
}

// Resync audit (16 Dec 2026): no state hashes in the frame this PC's room changes (the glue passes false). Its own
// room is updated after OnLocalFrame, so the room just entered would be hashed as one nobody is in.
void TestNoHashesOnRoomChange()
{
    Peer p{Player::Host};
    p.s.Start(p.Frame(), p.out);
    p.out.clear();
    auto hashes = [&] {
        int n = 0;
        for (const auto& m : p.out)
            n += m.type == static_cast<uint16_t>(SyncMessage::StateHashes) ? 1 : 0;
        p.out.clear();
        return n;
    };
    uint64_t now = 100000;
    p.s.OnLocalFrame(p.Frame(), now, p.out, false);
    CHECK(hashes() == 0);
    p.s.OnLocalFrame(p.Frame(), now + 16, p.out); // due still: sent on the next frame
    CHECK(hashes() == 1);
    p.s.OnLocalFrame(p.Frame(), now + 32, p.out); // the interval
    CHECK(hashes() == 0);
}

int main()
{    TestFormat();
    TestMoveToRoom();
    TestRecordPlayers();
    TestPlayerNodesStayOut();
    TestVariantRoomItems();
    TestPickupGuard();
    TestOwnDropTakenBeforeAnswer();
    TestTwoOwnDropsTakenBeforeAnswer();
    TestPickupClaims();
    TestRoomHashTolerance();
    TestNoHashesOnRoomChange();
    TestStoredFixedRooms();
    TestFlagsNoEcho();
    TestPerPcFlags();
    TestFlagConflict();
    TestBagProposals();
    TestBagMoves();
    TestPlaceMovesSlots();
    TestBagSessionExchange();
    TestBagStaleSelection(false);
    TestBagStaleSelection(true);
    TestBagResyncHolds();
    for (double loss : {0.0, 0.2})
    {
        TestBagGiveVsPickup(loss);
        TestBagOwnerFull(loss, false);
        TestBagOwnerFull(loss, true);
        for (int variant = 0; variant < 3; variant++)
            TestBagSwap(loss, variant);
        TestBagResyncInFlight(loss, false);
        TestBagResyncInFlight(loss, true);
    }
    TestOwnership();
    TestRooms();
    TestDetectorRules();
    TestRandomConvergence(11, 0.0, "random clean");
    TestRandomConvergence(12, 0.2, "random lossy");
    TestDesyncHeal();
    for (int who = 0; who < 4; who++)
        TestSessionRestart(who);
    TestFlagPeerRestart();
    TestLargeResyncBlock();
    TestMalformed();
    TestResyncAuthority();
    TestBagRanges();
    TestNodeRanges();
    TestTwoDropsInFlight();
    TestBetweenGames();
    TestPauseDeath();
    TestBorrowedSlotReturns();
    TestGuestMayWriteSave();
    TestDecideSaveOp();
    TestTeamStats();
    TestBoxSync();
    TestBoxLock();
    TestNewGameFollow();
    TestOpeningSkipVote();
    TestOpeningSkipRetry();
    TestLoadFollow();
    TestCaptionSync();
    TestSkipJoinCaption();
    if (g_failures != 0)
    {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("coop_sync_test: all tests passed\n");
    return 0;
}
