// Co-op network layer, pure parts: the wire format (net_format.h), the reliable/unreliable
// connection (reliable.h) over a simulated lossy link, and the co-op settings: the command line and
// enhanced-debug.ini's [coop] section (config.h).

#include "enhanced/coop/config.h"
#include "enhanced/coop/inbox.h"
#include "enhanced/coop/net_format.h"
#include "enhanced/coop/reliable.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <random>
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
using namespace enhanced::coop::net;

namespace
{
    std::vector<uint8_t> Pattern(size_t size, uint32_t seed)
    {
        std::vector<uint8_t> v(size);
        uint32_t x = seed * 2654435761u + 1;
        for (auto& b : v)
        {
            x = x * 1664525u + 1013904223u;
            b = static_cast<uint8_t>(x >> 24);
        }
        return v;
    }

    // Two connections joined by a simulated link: loss, duplication and random delay (which
    // reorders), seeded so every run is the same.
    struct Sim
    {
        struct InFlight
        {
            uint64_t at;
            int to;
            std::vector<uint8_t> data;
        };

        Connection a;
        Connection b;
        std::mt19937 rng;
        double loss = 0;
        double duplicate = 0;
        uint32_t latencyMs = 1;
        uint32_t jitterMs = 0;
        bool cut = false; // drop everything
        uint64_t now = 1000;
        std::vector<InFlight> wire;
        std::vector<Message> gotA;
        std::vector<Message> gotB;

        Sim(uint32_t seed, const ConnectionConfig& cfg = {}) : a(0x1234, 1000, cfg), b(0x1234, 1000, cfg), rng(seed) {}

        double Uniform() { return std::uniform_real_distribution<double>(0, 1)(rng); }

        void Send(int to, std::vector<uint8_t>&& p)
        {
            if (cut || Uniform() < loss)
                return;
            auto delay = [&] { return now + latencyMs + (jitterMs ? rng() % (jitterMs + 1) : 0); };
            if (Uniform() < duplicate)
                wire.push_back(InFlight{delay(), to, p});
            wire.push_back(InFlight{delay(), to, std::move(p)});
        }

        void Step(uint32_t ms = 1)
        {
            now += ms;
            // Deliver everything due, in arrival-time order (ties: insertion order).
            std::vector<InFlight> due, later;
            for (auto& f : wire)
                (f.at <= now ? due : later).push_back(std::move(f));
            wire = std::move(later);
            std::stable_sort(due.begin(), due.end(), [](const InFlight& x, const InFlight& y) { return x.at < y.at; });
            for (auto& f : due)
                (f.to == 0 ? a : b).OnPacket(f.data.data(), f.data.size(), now);
            Message m;
            while (a.Receive(m))
                gotA.push_back(std::move(m));
            while (b.Receive(m))
                gotB.push_back(std::move(m));
            std::vector<std::vector<uint8_t>> out;
            a.Update(now, out);
            for (auto& p : out)
                Send(1, std::move(p));
            out.clear();
            b.Update(now, out);
            for (auto& p : out)
                Send(0, std::move(p));
        }

        // Steps until both sides have no unacked reliable messages (or the limit).
        bool RunUntilIdle(uint64_t limitMs)
        {
            uint64_t end = now + limitMs;
            while (now < end)
            {
                Step();
                if (a.PendingReliable() == 0 && b.PendingReliable() == 0 && wire.empty())
                    return true;
            }
            return false;
        }
    };

    std::vector<uint8_t> MakePacket(uint32_t session, uint16_t seq, uint8_t flags,
                                    const std::vector<std::vector<uint8_t>>& chunks)
    {
        std::vector<uint8_t> buf(kMaxPacketSize);
        Writer w(buf.data(), buf.size());
        PacketHeader h;
        h.session = session;
        h.sequence = seq;
        h.flags = flags;
        WriteHeader(w, h);
        for (const auto& c : chunks)
            w.Bytes(c.data(), c.size());
        buf.resize(w.Size());
        return buf;
    }

    std::vector<uint8_t> UnreliableChunk(uint16_t type, uint16_t seq, const std::vector<uint8_t>& payload)
    {
        std::vector<uint8_t> buf(kMaxPacketSize);
        Writer w(buf.data(), buf.size());
        WriteUnreliableHeader(w, UnreliableHeader{type, seq, static_cast<uint16_t>(payload.size())});
        w.Bytes(payload.data(), payload.size());
        buf.resize(w.Size());
        return buf;
    }

    std::vector<uint8_t> ReliableChunk(uint16_t type, uint16_t msg, uint16_t index, uint16_t count,
                                       const std::vector<uint8_t>& payload)
    {
        std::vector<uint8_t> buf(kMaxPacketSize);
        Writer w(buf.data(), buf.size());
        WriteFragmentHeader(w, FragmentHeader{type, msg, index, count, static_cast<uint16_t>(payload.size())});
        w.Bytes(payload.data(), payload.size());
        buf.resize(w.Size());
        return buf;
    }
}

void TestSequenceNumbers()
{
    CHECK(SeqGreater(1, 0));
    CHECK(!SeqGreater(0, 1));
    CHECK(!SeqGreater(5, 5));
    CHECK(SeqGreater(0, 0xFFFF));
    CHECK(SeqGreater(10, 0xFFF0));
    CHECK(!SeqGreater(0xFFF0, 10));
    CHECK(SeqGreater(0x7FFF, 0));
    CHECK(!SeqGreater(0x8000, 0)); // exactly half way: neither is newer than the other in one direction
    CHECK(SeqGreaterOrEqual(3, 3));
}

void TestPacking()
{
    uint8_t buf[32] = {};
    Writer w(buf, sizeof(buf));
    w.U8(0x11);
    w.U16(0x2233);
    w.U32(0x44556677);
    w.U64(0x8899AABBCCDDEEFFull);
    w.FixedString("hello world", 6);
    CHECK(w.Ok());
    CHECK(w.Size() == 1 + 2 + 4 + 8 + 6);
    CHECK(buf[1] == 0x33 && buf[2] == 0x22); // little-endian
    CHECK(buf[3] == 0x77 && buf[6] == 0x44);
    CHECK(buf[7] == 0xFF && buf[14] == 0x88);
    CHECK(std::memcmp(buf + 15, "hello\0", 6) == 0);

    Reader r(buf, w.Size());
    CHECK(r.U8() == 0x11);
    CHECK(r.U16() == 0x2233);
    CHECK(r.U32() == 0x44556677);
    CHECK(r.U64() == 0x8899AABBCCDDEEFFull);
    char s[6];
    r.FixedString(s, sizeof(s));
    CHECK(std::strcmp(s, "hello") == 0);
    CHECK(r.Ok() && r.Remaining() == 0);
    r.U8();
    CHECK(!r.Ok());

    Writer small(buf, 3);
    small.U32(1);
    CHECK(!small.Ok());
}

void TestHeaderLayout()
{
    uint8_t buf[64] = {};
    Writer w(buf, sizeof(buf));
    PacketHeader h;
    h.kind = PacketKind::Data;
    h.flags = 3;
    h.session = 0xA1B2C3D4;
    h.sequence = 0x1122;
    h.ack = 0x3344;
    h.ackBits = 0x55667788;
    h.epoch = 0x99AABBCC;
    WriteHeader(w, h);
    CHECK(w.Size() == kPacketHeaderSize);
    CHECK(std::memcmp(buf, "BRCO", 4) == 0);
    CHECK(buf[4] == kProtocolVersion && buf[5] == 0);
    CHECK(buf[6] == static_cast<uint8_t>(PacketKind::Data) && buf[7] == 3);
    CHECK(buf[8] == 0xD4 && buf[11] == 0xA1);
    CHECK(buf[12] == 0x22 && buf[14] == 0x44 && buf[16] == 0x88 && buf[19] == 0x55);
    CHECK(kPacketHeaderSize == 24 && buf[20] == 0xCC && buf[23] == 0x99);
    CHECK(kProtocolVersion == 25);

    Reader r(buf, w.Size());
    PacketHeader g;
    CHECK(ReadHeader(r, g));
    CHECK(g.session == h.session && g.sequence == h.sequence && g.ack == h.ack && g.ackBits == h.ackBits);
    CHECK(g.kind == PacketKind::Data && g.flags == 3 && g.epoch == h.epoch);

    // A protocol 1 header (20 bytes, no epoch) still reads, so its sender can be told why it is
    // refused.
    uint8_t v1[20];
    std::memcpy(v1, buf, sizeof(v1));
    v1[4] = 1;
    Reader r1(v1, sizeof(v1));
    CHECK(ReadHeader(r1, g) && g.protocol == 1 && g.epoch == 0 && g.session == h.session);

    buf[0] = 'X';
    Reader bad(buf, kPacketHeaderSize);
    CHECK(!ReadHeader(bad, g));
    Reader shortr(buf, 10);
    CHECK(!ReadHeader(shortr, g));

    // Chunk headers.
    Writer fw(buf, sizeof(buf));
    WriteFragmentHeader(fw, FragmentHeader{0x123, 7, 2, 5, 1024});
    CHECK(fw.Size() == kFragmentHeaderSize);
    CHECK(buf[0] == static_cast<uint8_t>(ChunkKind::Reliable) && buf[2] == 0x23 && buf[3] == 0x01);
    CHECK(buf[4] == 7 && buf[6] == 2 && buf[8] == 5 && buf[10] == 0x00 && buf[11] == 0x04);
    Writer uw(buf, sizeof(buf));
    WriteUnreliableHeader(uw, UnreliableHeader{0x101, 9, 33});
    CHECK(uw.Size() == kUnreliableHeaderSize);
    CHECK(buf[0] == static_cast<uint8_t>(ChunkKind::Unreliable) && buf[2] == 0x01 && buf[4] == 9 && buf[6] == 33);

    CHECK(FragmentValid(FragmentHeader{0, 0, 0, 1, 0}));
    CHECK(FragmentValid(FragmentHeader{0, 0, 0, 1, 1024}));
    CHECK(!FragmentValid(FragmentHeader{0, 0, 0, 1, 1025}));
    CHECK(!FragmentValid(FragmentHeader{0, 0, 0, 2, 1000})); // not the last: must be full
    CHECK(!FragmentValid(FragmentHeader{0, 0, 1, 2, 0}));    // last of several: not empty
    CHECK(!FragmentValid(FragmentHeader{0, 0, 2, 2, 10}));
    CHECK(!FragmentValid(FragmentHeader{0, 0, 0, 0, 10}));
    CHECK(!FragmentValid(FragmentHeader{0, 0, 0, 513, 1024}));
}

void TestHandshake()
{
    Hello host;
    host.role = Role::Host;
    JoinText(host.exeBuild, sizeof(host.exeBuild), "MasterRelease Jan 28 2025 12:00:00");
    JoinText(host.loaderVersion, sizeof(host.loaderVersion), "dll-12345678");
    host.modsHash = 0x1122334455667788ull;
    JoinText(host.playerName, sizeof(host.playerName), "Rebecca player");

    Hello guest = host;
    guest.role = Role::Guest;
    JoinText(guest.playerName, sizeof(guest.playerName), "Billy player");

    uint8_t buf[256] = {};
    Writer w(buf, sizeof(buf));
    WriteHello(w, guest);
    CHECK(w.Ok() && w.Size() == kHelloSize);
    CHECK(buf[2] == static_cast<uint8_t>(Role::Guest));
    CHECK(std::memcmp(buf + 0x04, "MasterRelease", 13) == 0);
    CHECK(std::memcmp(buf + 0x44, "dll-12345678", 12) == 0);
    CHECK(buf[0x54] == 0x88 && buf[0x5B] == 0x11);
    CHECK(std::memcmp(buf + 0x5C, "Billy player", 12) == 0);
    Hello g2;
    Reader r(buf, w.Size());
    CHECK(ReadHello(r, g2));
    CHECK(std::strcmp(g2.exeBuild, guest.exeBuild) == 0 && g2.modsHash == guest.modsHash);
    CHECK(std::strcmp(g2.playerName, "Billy player") == 0 && g2.role == Role::Guest);
    Reader shortr(buf, kHelloSize - 1);
    CHECK(!ReadHello(shortr, g2));

    HelloReply ok = EvaluateHello(host, guest, false);
    CHECK(ok.accepted && ok.reason == RejectReason::None);
    CHECK(ok.character == Character::Billy && ok.role == Role::Guest);
    // Protocol 13: the host gives the guest the character it doesn't control.
    CHECK(EvaluateHello(host, guest, false, Character::Rebecca).character == Character::Rebecca);
    CHECK(EvaluateHello(host, guest, false, Character::Billy).character == Character::Billy);
    CHECK(std::strcmp(ok.hostName, "Rebecca player") == 0);

    Writer rw(buf, sizeof(buf));
    WriteHelloReply(rw, ok);
    CHECK(rw.Size() == kHelloReplySize);
    CHECK(buf[0] == 1 && buf[3] == static_cast<uint8_t>(Character::Billy));
    CHECK(std::memcmp(buf + 0x68, "Rebecca player", 14) == 0);
    HelloReply ok2;
    Reader rr(buf, rw.Size());
    CHECK(ReadHelloReply(rr, ok2) && ok2.accepted && std::strcmp(ok2.hostName, "Rebecca player") == 0);

    Hello bad = guest;
    bad.protocolVersion = kProtocolVersion + 1;
    CHECK(EvaluateHello(host, bad, false).reason == RejectReason::ProtocolVersion);
    bad = guest;
    JoinText(bad.exeBuild, sizeof(bad.exeBuild), "MasterRelease Feb 01 2024");
    HelloReply r1 = EvaluateHello(host, bad, false);
    CHECK(!r1.accepted && r1.reason == RejectReason::ExeBuild);
    CHECK(std::strstr(r1.reasonText, "Jan 28 2025") != nullptr); // says what the host has
    bad = guest;
    JoinText(bad.loaderVersion, sizeof(bad.loaderVersion), "dll-87654321");
    HelloReply r2 = EvaluateHello(host, bad, false);
    CHECK(r2.reason == RejectReason::LoaderVersion);
    CHECK(std::strstr(r2.reasonText, "dll-87654321") != nullptr);
    bad = guest;
    bad.modsHash ^= 1;
    CHECK(EvaluateHello(host, bad, false).reason == RejectReason::ModsHash);
    bad = guest;
    bad.role = Role::Host;
    CHECK(EvaluateHello(host, bad, false).reason == RejectReason::RoleConflict);
    CHECK(EvaluateHello(host, guest, true).reason == RejectReason::Full);
    CHECK(std::strcmp(RejectReasonName(RejectReason::ModsHash), "mods") == 0);
}

// Reliable messages over a perfect link arrive in order and intact, and unreliable ones arrive.
void TestPerfectLink()
{
    Sim sim(1);
    for (uint32_t i = 0; i < 100; i++)
    {
        auto p = Pattern(i * 37 % 3000, i);
        CHECK(sim.a.QueueReliable(static_cast<uint16_t>(0x100 + i % 3), p.data(), p.size()));
    }
    CHECK(sim.a.QueueReliable(0x150, nullptr, 0)); // empty message
    auto u = Pattern(100, 99);
    CHECK(sim.a.QueueUnreliable(0x200, u.data(), u.size()));
    CHECK(sim.RunUntilIdle(5000));
    size_t reliable = 0, unreliable = 0;
    for (const auto& m : sim.gotB)
    {
        if (m.reliable)
        {
            if (reliable < 100)
            {
                CHECK(m.type == 0x100 + reliable % 3);
                CHECK(m.payload == Pattern(reliable * 37 % 3000, static_cast<uint32_t>(reliable)));
            }
            else
            {
                CHECK(m.type == 0x150 && m.payload.empty());
            }
            reliable++;
        }
        else
        {
            CHECK(m.type == 0x200 && m.payload == u);
            unreliable++;
        }
    }
    CHECK(reliable == 101);
    CHECK(unreliable == 1);
    CHECK(sim.a.Stats().fragmentsResent == 0);
    CHECK(sim.a.Stats().packetsLost == 0);
    CHECK(!sim.a.Failed() && !sim.b.Failed());
}

// Both directions over a bad link (25% loss, 10% duplicates, reordering): every reliable message
// arrives exactly once, in order; unreliable messages never go backwards.
void RunLossy(uint32_t seed, const ConnectionConfig& cfg, int messages, const char* name)
{
    Sim sim(seed, cfg);
    sim.loss = 0.25;
    sim.duplicate = 0.10;
    sim.latencyMs = 20;
    sim.jitterMs = 30;
    const size_t snapshotSize = 0x1C850;
    auto snapshot = Pattern(snapshotSize, 777);

    int sentA = 0, sentB = 0;
    uint16_t unreliableSeq = 0;
    for (int frame = 0; frame < 4000; frame++)
    {
        // ~30 Hz state from both sides, a stream of small reliable events, and one snapshot.
        if (frame % 33 == 0)
        {
            auto s = Pattern(64, unreliableSeq);
            std::memcpy(s.data(), &unreliableSeq, sizeof(unreliableSeq)); // the send order
            unreliableSeq++;
            sim.a.QueueUnreliable(0x110, s.data(), s.size());
            sim.b.QueueUnreliable(0x110, s.data(), s.size());
        }
        if (frame % 7 == 0 && sentA < messages)
        {
            auto p = Pattern(16 + sentA % 200, static_cast<uint32_t>(sentA));
            CHECK(sim.a.QueueReliable(0x120, p.data(), p.size()));
            sentA++;
        }
        if (frame % 11 == 0 && sentB < messages)
        {
            auto p = Pattern(8 + sentB % 1500, 100000u + static_cast<uint32_t>(sentB));
            CHECK(sim.b.QueueReliable(0x121, p.data(), p.size()));
            sentB++;
        }
        if (frame == 500)
            CHECK(sim.a.QueueReliable(0x130, snapshot.data(), snapshot.size()));
        sim.Step();
    }
    bool idle = sim.RunUntilIdle(60000);
    if (!idle)
        std::fprintf(stderr, "%s: not idle (pending a %zu b %zu)\n", name, sim.a.PendingReliable(),
                     sim.b.PendingReliable());
    CHECK(idle);

    int gotA = 0, gotSnapshot = 0;
    int lastU = -1;
    for (const auto& m : sim.gotB)
    {
        if (m.type == 0x120)
        {
            CHECK(m.payload == Pattern(16 + gotA % 200, static_cast<uint32_t>(gotA)));
            gotA++;
        }
        else if (m.type == 0x130)
        {
            CHECK(m.payload == snapshot);
            gotSnapshot++;
        }
        else if (m.type == 0x110)
        {
            CHECK(!m.reliable);
            CHECK(m.payload.size() == 64);
            // The send order must only go up.
            uint16_t seq = 0;
            std::memcpy(&seq, m.payload.data(), sizeof(seq));
            auto expect = Pattern(64, seq);
            std::memcpy(expect.data(), &seq, sizeof(seq));
            CHECK(m.payload == expect);
            CHECK(seq > lastU);
            lastU = seq;
        }
    }
    int gotB = 0;
    for (const auto& m : sim.gotA)
        if (m.type == 0x121)
        {
            CHECK(m.payload == Pattern(8 + gotB % 1500, 100000u + static_cast<uint32_t>(gotB)));
            gotB++;
        }
    CHECK(gotA == messages);
    CHECK(gotB == messages);
    CHECK(gotSnapshot == 1);
    CHECK(lastU > 0);
    CHECK(sim.a.Stats().packetsLost > 0);
    CHECK(sim.a.Stats().fragmentsResent > 0);
    CHECK(sim.b.Stats().duplicatePackets > 0);
    CHECK(sim.b.Stats().staleUnreliable + sim.b.Stats().duplicatePackets > 0);
    CHECK(!sim.a.Failed() && !sim.b.Failed());
    std::printf("%s: %u packets sent, %u lost, %u fragments resent, %u duplicate packets, rtt %.1f ms\n", name,
                sim.a.Stats().packetsSent, sim.a.Stats().packetsLost, sim.a.Stats().fragmentsResent,
                sim.b.Stats().duplicatePackets, static_cast<double>(sim.a.RttMs()));
}

void TestLossyLink()
{
    RunLossy(42, ConnectionConfig{}, 300, "lossy");
}

// Packet and message numbers start just below 0xFFFF and wrap during the run.
void TestWraparound()
{
    ConnectionConfig cfg;
    cfg.firstPacketSeq = 0xFF00;
    cfg.firstMessageSeq = 0xFFC0;
    RunLossy(7, cfg, 300, "wraparound");

    // Many more messages than the 16-bit range on a clean link with a small window.
    Sim sim(3);
    uint32_t sent = 0;
    uint32_t got = 0;
    bool ordered = true;
    while (got < 70000 && sim.now < 2000000)
    {
        while (sent < 70000 && sim.a.PendingReliable() < 200)
        {
            uint32_t v = sent++;
            sim.a.QueueReliable(0x100, &v, sizeof(v));
        }
        sim.Step();
        for (const auto& m : sim.gotB)
        {
            uint32_t v = 0;
            std::memcpy(&v, m.payload.data(), sizeof(v));
            ordered = ordered && v == got;
            got++;
        }
        sim.gotB.clear();
    }
    CHECK(got == 70000);
    CHECK(ordered);
}

// A 0x1C850-byte snapshot is fragmented, survives loss, and is reassembled intact; the largest
// allowed message works and a larger one is refused.
void TestFragmentation()
{
    Sim sim(11);
    sim.loss = 0.3;
    sim.latencyMs = 5;
    sim.jitterMs = 10;
    auto snapshot = Pattern(0x1C850, 5);
    CHECK(sim.a.QueueReliable(0x140, snapshot.data(), snapshot.size()));
    auto big = Pattern(kMaxReliableSize, 6);
    CHECK(sim.a.QueueReliable(0x141, big.data(), big.size()));
    std::vector<uint8_t> tooBig(kMaxReliableSize + 1);
    CHECK(!sim.a.QueueReliable(0x142, tooBig.data(), tooBig.size()));
    std::vector<uint8_t> tooBigU(kMaxUnreliableSize + 1);
    CHECK(!sim.a.QueueUnreliable(0x143, tooBigU.data(), tooBigU.size()));
    std::vector<uint8_t> maxU(kMaxUnreliableSize, 0xAB);
    CHECK(sim.a.QueueUnreliable(0x143, maxU.data(), maxU.size()));
    CHECK(sim.RunUntilIdle(120000));
    int reliable = 0;
    for (const auto& m : sim.gotB)
    {
        if (!m.reliable)
            continue;
        if (reliable == 0)
            CHECK(m.type == 0x140 && m.payload == snapshot);
        else
            CHECK(m.type == 0x141 && m.payload == big);
        reliable++;
    }
    CHECK(reliable == 2);
}

// No more than maxInFlightBytes of fragment data goes out before acks come back.
void TestInFlightLimit()
{
    ConnectionConfig cfg;
    cfg.maxInFlightBytes = 8 * 1024;
    Connection c(1, 0, cfg);
    auto data = Pattern(200 * 1024, 1);
    CHECK(c.QueueReliable(0x100, data.data(), data.size()));
    std::vector<std::vector<uint8_t>> out;
    c.Update(1, out);
    CHECK(c.Stats().fragmentsSent == 8);
    out.clear();
    c.Update(2, out); // nothing acked, nothing timed out: nothing more
    CHECK(c.Stats().fragmentsSent == 8);
    CHECK(out.empty());
    // After the RTO the same 8 are sent again, not new ones.
    out.clear();
    c.Update(1 + cfg.initialRtoMs, out);
    CHECK(c.Stats().fragmentsSent == 16);
    CHECK(c.Stats().fragmentsResent == 8);
}

// Review S8: unreliable messages can't take every packet of an update. With more unreliable data
// queued than an update can send, due reliable fragments still get reliablePacketsPerUpdate packets,
// and the unreliable messages the rest.
void TestReliableShare()
{
    ConnectionConfig cfg;
    Connection c(1, 0, cfg);
    auto big = Pattern(20 * 1024, 2); // 20 fragments, one per packet
    CHECK(c.QueueReliable(0x100, big.data(), big.size()));
    auto state = Pattern(kMaxUnreliableSize, 3); // a whole packet each
    for (int i = 0; i < 64; i++)
        CHECK(c.QueueUnreliable(0x200, state.data(), state.size()));
    std::vector<std::vector<uint8_t>> out;
    c.Update(1, out);
    CHECK(out.size() == cfg.maxPacketsPerUpdate);
    CHECK(c.Stats().fragmentsSent == cfg.reliablePacketsPerUpdate);
    CHECK(c.Stats().droppedUnreliable == 64 - (cfg.maxPacketsPerUpdate - cfg.reliablePacketsPerUpdate));
    for (const auto& p : out)
        CHECK(p.size() <= kMaxPacketSize);

    // Light unreliable traffic leaves the rest of the update to the reliable channel.
    Connection d(2, 0, cfg);
    CHECK(d.QueueReliable(0x100, big.data(), big.size()));
    CHECK(d.QueueUnreliable(0x200, state.data(), 64));
    out.clear();
    d.Update(1, out);
    CHECK(d.Stats().fragmentsSent == 20 && d.Stats().droppedUnreliable == 0);
    CHECK(out.size() == 20); // the small unreliable message shares a packet with a fragment
}

// Review S8: sustained load on both channels both ways (more unreliable state every millisecond than
// an update can send) over a lossy link: every reliable message still arrives, in order, within a
// bound, and unreliable messages keep arriving too.
void TestReliableUnderUnreliableLoad()
{
    Sim sim(61);
    sim.loss = 0.05;
    sim.latencyMs = 5;
    auto state = Pattern(kMaxUnreliableSize, 4);
    std::vector<uint64_t> queuedAt;
    uint32_t delivered = 0;
    uint64_t worst = 0;
    bool inOrder = true;
    size_t unreliableSeen = 0;
    size_t seenB = 0;
    for (int ms = 0; ms < 3000; ms++)
    {
        for (int i = 0; i < 40; i++)
        {
            sim.a.QueueUnreliable(0x200, state.data(), state.size());
            sim.b.QueueUnreliable(0x200, state.data(), state.size());
        }
        if (ms % 20 == 0 && ms < 2500)
        {
            auto index = static_cast<uint32_t>(queuedAt.size());
            auto p = Pattern(3000, index);
            std::memcpy(p.data(), &index, sizeof(index));
            CHECK(sim.a.QueueReliable(0x100, p.data(), p.size()));
            CHECK(sim.b.QueueReliable(0x101, p.data(), p.size()));
            queuedAt.push_back(sim.now);
        }
        sim.Step();
        for (; seenB < sim.gotB.size(); seenB++)
        {
            const auto& m = sim.gotB[seenB];
            if (!m.reliable)
            {
                unreliableSeen++;
                continue;
            }
            uint32_t index = 0;
            std::memcpy(&index, m.payload.data(), sizeof(index));
            inOrder = inOrder && index == delivered && m.type == 0x100 && m.payload.size() == 3000;
            if (index < queuedAt.size())
                worst = std::max(worst, sim.now - queuedAt[index]);
            delivered++;
        }
    }
    auto reliableAtA = static_cast<size_t>(std::count_if(sim.gotA.begin(), sim.gotA.end(), [](const Message& m) { return m.reliable; }));
    CHECK(delivered == queuedAt.size());
    CHECK(reliableAtA == queuedAt.size());
    CHECK(inOrder);
    CHECK(worst <= 500);
    CHECK(unreliableSeen > 3000 * 10);
    CHECK(!sim.a.Failed() && !sim.b.Failed());
    std::printf("reliable under unreliable load: %u messages, worst %llu ms, %zu unreliable\n", delivered,
                static_cast<unsigned long long>(worst), unreliableSeen);
}

// RTT converges on the link's round trip.
void TestRtt()
{
    Sim sim(5);
    sim.latencyMs = 40;
    for (int i = 0; i < 3000; i++)
    {
        if (i % 33 == 0)
        {
            uint8_t x = 1;
            sim.a.QueueUnreliable(0x100, &x, 1);
        }
        sim.Step();
    }
    float rtt = sim.a.RttMs();
    CHECK(rtt >= 78 && rtt <= 90);
    CHECK(sim.a.RtoMs() >= 80 && sim.a.RtoMs() <= 200);
    std::printf("rtt: %.1f ms, rto %u ms\n", static_cast<double>(rtt), sim.a.RtoMs());
}

// Keepalives keep an idle connection alive; silence times it out.
void TestTimeout()
{
    ConnectionConfig cfg;
    cfg.timeoutMs = 3000;
    Sim sim(9, cfg);
    for (int i = 0; i < 10000; i++)
        sim.Step();
    CHECK(!sim.a.TimedOut(sim.now) && !sim.b.TimedOut(sim.now));
    sim.cut = true;
    for (int i = 0; i < 2800; i++)
        sim.Step();
    CHECK(!sim.a.TimedOut(sim.now));
    for (int i = 0; i < 300; i++)
        sim.Step();
    CHECK(sim.a.TimedOut(sim.now) && sim.b.TimedOut(sim.now));
}

// A repeated packet is dropped; an older unreliable message of a type is dropped.
void TestDuplicatesAndStale()
{
    Connection c(77, 0);
    auto p1 = MakePacket(77, 5, 0, {ReliableChunk(0x100, 0, 0, 1, Pattern(10, 1))});
    CHECK(c.OnPacket(p1.data(), p1.size(), 1));
    CHECK(c.OnPacket(p1.data(), p1.size(), 2));
    CHECK(c.Stats().duplicatePackets == 1);
    // The same fragment again in another packet: a duplicate fragment.
    auto p2 = MakePacket(77, 6, 0, {ReliableChunk(0x100, 0, 0, 1, Pattern(10, 1))});
    CHECK(c.OnPacket(p2.data(), p2.size(), 3));
    CHECK(c.Stats().duplicateFragments == 1);
    Message m;
    CHECK(c.Receive(m) && m.reliable && m.payload == Pattern(10, 1));
    CHECK(!c.Receive(m));

    auto newer = MakePacket(77, 8, 0, {UnreliableChunk(0x200, 11, Pattern(4, 11))});
    auto older = MakePacket(77, 7, 0, {UnreliableChunk(0x200, 10, Pattern(4, 10))});
    auto other = MakePacket(77, 9, 0, {UnreliableChunk(0x201, 3, Pattern(4, 3))});
    CHECK(c.OnPacket(newer.data(), newer.size(), 4));
    CHECK(c.OnPacket(older.data(), older.size(), 5));
    CHECK(c.OnPacket(other.data(), other.size(), 6));
    CHECK(c.Stats().staleUnreliable == 1);
    CHECK(c.Receive(m) && m.type == 0x200 && m.payload == Pattern(4, 11));
    CHECK(c.Receive(m) && m.type == 0x201); // another type has its own sequence
    CHECK(!c.Receive(m));

    // Out-of-order reliable messages are held until the gap is filled.
    auto m2 = MakePacket(77, 11, 0, {ReliableChunk(0x100, 2, 0, 1, Pattern(3, 2))});
    auto m1 = MakePacket(77, 10, 0, {ReliableChunk(0x100, 1, 0, 1, Pattern(3, 1))});
    CHECK(c.OnPacket(m2.data(), m2.size(), 7));
    CHECK(!c.Receive(m));
    CHECK(c.OnPacket(m1.data(), m1.size(), 8));
    CHECK(c.Receive(m) && m.payload == Pattern(3, 1));
    CHECK(c.Receive(m) && m.payload == Pattern(3, 2));

    // Another session or kind is not for this connection.
    auto wrong = MakePacket(78, 12, 0, {});
    CHECK(!c.OnPacket(wrong.data(), wrong.size(), 9));
}

// Packets of an earlier connection with the same session (the guest picked it again) are not for
// a later one: the host's epoch differs. Both connections run over 20% loss, and the old one's
// packets still in flight are fed to the new one, mixed with its own traffic.
void TestEpochReconnect()
{
    ConnectionConfig first;
    first.epoch = 0x1001;
    Sim old(11, first);
    old.loss = 0.2;
    old.latencyMs = 20;
    old.jitterMs = 40;
    for (uint32_t i = 0; i < 40; i++)
    {
        auto p = Pattern(100 + i * 50, 1000 + i);
        p[0] = 1; // generation 1
        CHECK(old.a.QueueReliable(0x140, p.data(), p.size()));
        old.a.QueueUnreliable(0x141, p.data(), std::min<size_t>(p.size(), 200));
        old.b.QueueReliable(0x142, p.data(), p.size());
        old.Step(3);
    }
    // The connection ends with packets of both sides still on the wire.
    std::vector<Sim::InFlight> stale = old.wire;
    CHECK(stale.size() > 5);

    // The same session again, but the host's new epoch; the stale packets arrive during its run.
    ConnectionConfig second;
    second.epoch = 0x1002;
    Sim sim(12, second);
    sim.loss = 0.2;
    sim.latencyMs = 20;
    sim.jitterMs = 40;
    for (auto& f : stale)
        f.at = sim.now + 30 + (f.at % 50);
    for (uint32_t i = 0; i < 40; i++)
    {
        auto p = Pattern(100 + i * 50, 2000 + i);
        p[0] = 2; // generation 2
        CHECK(sim.a.QueueReliable(0x140, p.data(), p.size()));
        sim.a.QueueUnreliable(0x141, p.data(), std::min<size_t>(p.size(), 200));
        if (i == 5)
            for (auto& f : stale)
                sim.wire.push_back(f);
        sim.Step(3);
    }
    CHECK(sim.RunUntilIdle(30000));
    int reliable = 0;
    bool onlyNew = true, inOrder = true;
    for (const auto& m : sim.gotB)
    {
        onlyNew = onlyNew && !m.payload.empty() && m.payload[0] == 2 && m.type != 0x142;
        if (m.type == 0x140)
        {
            auto expect = Pattern(100 + reliable * 50, 2000 + reliable);
            expect[0] = 2;
            inOrder = inOrder && m.payload == expect;
            reliable++;
        }
    }
    for (const auto& m : sim.gotA)
        onlyNew = onlyNew && m.type != 0x142; // a's peer never sent 0x142 on this connection
    CHECK(onlyNew);
    CHECK(inOrder);
    CHECK(reliable == 40);
    CHECK(!sim.a.Failed() && !sim.b.Failed());

    // The stale packets are refused outright; with the old epoch they would have been taken.
    Connection fresh(0x1234, 0, second);
    Connection sameEpoch(0x1234, 0, first);
    int refused = 0, taken = 0;
    for (const auto& f : stale)
    {
        refused += fresh.OnPacket(f.data.data(), f.data.size(), 1) ? 0 : 1;
        taken += sameEpoch.OnPacket(f.data.data(), f.data.size(), 1) ? 1 : 0;
    }
    CHECK(refused == static_cast<int>(stale.size()));
    CHECK(taken > 0);
    Message m;
    CHECK(!fresh.Receive(m));
}

// The send queue is bounded in messages too: empty messages cost no bytes, and past 32768 queued
// messages the 16-bit message numbers would alias (a late ack of a finished message would ack a
// queued one that was never sent).
void TestQueueLimits()
{
    ConnectionConfig cfg;
    Connection c(3, 0, cfg);
    size_t queued = 0;
    while (queued < 70000 && c.QueueReliable(0x100, nullptr, 0))
        queued++;
    CHECK(queued == cfg.maxQueuedMessages);
    CHECK(cfg.maxQueuedMessages < 0x8000);
    CHECK(c.PendingReliable() == cfg.maxQueuedMessages);
    // Every one of them still arrives, in order, over a lossy link.
    ConnectionConfig small;
    small.maxQueuedMessages = 600;
    Sim sim(5, small);
    sim.loss = 0.2;
    sim.latencyMs = 10;
    int n = 0;
    while (sim.a.QueueReliable(0x100, &n, sizeof(n)))
        n++;
    CHECK(n == 600);
    CHECK(sim.RunUntilIdle(60000));
    bool inOrder = sim.gotB.size() == 600;
    for (size_t i = 0; inOrder && i < sim.gotB.size(); i++)
    {
        int v = -1;
        std::memcpy(&v, sim.gotB[i].payload.data(), sizeof(v));
        inOrder = v == static_cast<int>(i);
    }
    CHECK(inOrder);
}

Message Msg(uint32_t epoch, bool reliable, uint16_t type, size_t size, uint8_t fill = 0)
{
    Message m;
    m.epoch = epoch;
    m.reliable = reliable;
    m.type = type;
    m.payload.assign(size, fill);
    return m;
}

// The received-message queue: bounded, drops unreliable messages first, refuses a connection
// whose reliable stream would get a hole, and never hands out an earlier connection's messages.
void TestInbox()
{
    Inbox in(8, 1000);
    for (uint8_t i = 0; i < 4; i++)
        CHECK(in.Push(Msg(1, true, 0x100, 10, i)) == InboxPush::Queued);
    for (uint8_t i = 0; i < 4; i++)
        CHECK(in.Push(Msg(1, false, 0x110, 10, i)) == InboxPush::Queued);
    CHECK(in.Count() == 8 && in.Bytes() == 80);
    // Full: a new unreliable message drops the oldest unreliable one.
    CHECK(in.Push(Msg(1, false, 0x110, 10, 4)) == InboxPush::DroppedUnreliable);
    // A reliable one too.
    CHECK(in.Push(Msg(1, true, 0x100, 10, 4)) == InboxPush::DroppedUnreliable);
    CHECK(in.Stats().droppedUnreliable == 2);
    Message m;
    std::vector<uint8_t> reliableOrder, unreliableOrder;
    while (in.Pop(1, m))
        (m.reliable ? reliableOrder : unreliableOrder).push_back(m.payload[0]);
    CHECK((reliableOrder == std::vector<uint8_t>{0, 1, 2, 3, 4}));
    CHECK((unreliableOrder == std::vector<uint8_t>{2, 3, 4}));
    CHECK(in.Count() == 0 && in.Bytes() == 0);

    // Only reliable messages queued: a new unreliable one is dropped, a new reliable one overflows.
    Inbox full(4, 1 << 20);
    for (int i = 0; i < 4; i++)
        CHECK(full.Push(Msg(3, true, 0x100, 1)) == InboxPush::Queued);
    CHECK(full.Push(Msg(3, false, 0x110, 1)) == InboxPush::DroppedUnreliable);
    CHECK(full.Count() == 4);
    CHECK(full.Push(Msg(3, true, 0x100, 1)) == InboxPush::Overflow);
    CHECK(full.Stats().overflows == 1);
    CHECK(full.Count() == 0); // the broken stream is not handed out
    CHECK(full.Push(Msg(3, true, 0x100, 1)) == InboxPush::Overflow); // nor anything more of it
    CHECK(full.Stats().overflows == 1);
    CHECK(!full.Pop(3, m));
    // The next connection is fine again.
    CHECK(full.Push(Msg(4, true, 0x100, 1)) == InboxPush::Queued);
    CHECK(full.Pop(4, m) && m.epoch == 4);

    // The byte limit: a large reliable message makes room by dropping unreliable ones.
    Inbox bytes(100, 1000);
    for (int i = 0; i < 5; i++)
        bytes.Push(Msg(1, false, 0x110, 150));
    CHECK(bytes.Push(Msg(1, true, 0x100, 600)) == InboxPush::DroppedUnreliable);
    CHECK(bytes.Bytes() <= 1000 && bytes.Count() == 3);
    CHECK(bytes.Push(Msg(1, true, 0x100, 1001)) == InboxPush::Overflow);

    // Epochs: Pop drops earlier connections' messages and leaves later ones queued.
    Inbox ep;
    ep.Push(Msg(1, true, 0x100, 1, 1));
    ep.Push(Msg(1, false, 0x110, 1, 1));
    ep.Push(Msg(2, true, 0x100, 1, 2));
    CHECK(ep.Push(Msg(1, true, 0x100, 1, 1)) == InboxPush::Stale); // connection 2 has begun
    CHECK(!ep.Pop(0, m));
    CHECK(ep.Count() == 3);
    CHECK(ep.Pop(2, m) && m.epoch == 2 && m.payload[0] == 2);
    CHECK(ep.Stats().droppedStale == 3);
    CHECK(ep.Count() == 0);
    // When full, an earlier connection's messages go before this one's unreliable ones.
    Inbox mixed(3, 1000);
    mixed.Push(Msg(5, false, 0x110, 1, 50));
    mixed.Push(Msg(5, true, 0x100, 1, 51));
    mixed.Push(Msg(6, false, 0x110, 1, 60));
    CHECK(mixed.Push(Msg(6, true, 0x100, 1, 61)) == InboxPush::DroppedUnreliable);
    CHECK(mixed.Pop(6, m) && m.payload[0] == 60);
    CHECK(mixed.Pop(6, m) && m.payload[0] == 61);
    CHECK(!mixed.Pop(6, m));
    mixed.Clear();
    CHECK(mixed.Count() == 0 && mixed.Bytes() == 0);
}

// The game's view of the connection changes only at the end of a frame, and a new connection's
// messages are handed out from the second frame that sees it.
void TestGameView()
{
    GameView v;
    CHECK(!v.Connected() && !v.CanReceive() && v.Epoch() == 0);
    v.EndFrame(true, 1); // frame 1 sees connection 1: its glue resets
    CHECK(v.Connected() && v.Epoch() == 1 && !v.CanReceive());
    v.EndFrame(true, 1); // frame 2: messages flow
    CHECK(v.CanReceive());
    v.EndFrame(true, 2); // the guest reconnected between two frames (no disconnected frame)
    CHECK(v.Epoch() == 2 && !v.CanReceive());
    v.EndFrame(true, 2);
    CHECK(v.CanReceive());
    v.EndFrame(false, 2);
    CHECK(!v.Connected() && !v.CanReceive());
    v.EndFrame(true, 3);
    CHECK(!v.CanReceive());
    v.EndFrame(true, 3);
    CHECK(v.CanReceive() && v.Epoch() == 3);
}

// Garbage never crashes and a malformed packet marks the connection failed.
void TestMalformed()
{
    Connection c(5, 0);
    auto p = MakePacket(5, 1, 0, {ReliableChunk(0x100, 0, 0, 1, Pattern(10, 1))});
    p.resize(p.size() - 3); // truncated fragment
    CHECK(!c.OnPacket(p.data(), p.size(), 1));
    CHECK(c.Failed());

    Connection d(5, 0);
    auto beyond = MakePacket(5, 1, 0, {ReliableChunk(0x100, 1000, 0, 1, Pattern(10, 1))});
    d.OnPacket(beyond.data(), beyond.size(), 1);
    CHECK(d.Failed());

    // Random mutations of a valid packet: never a crash.
    std::mt19937 rng(1234);
    auto good = MakePacket(9, 1, kFlagHasAck,
                           {ReliableChunk(0x100, 0, 0, 2, Pattern(1024, 1)), UnreliableChunk(0x101, 0, Pattern(20, 2))});
    for (int i = 0; i < 20000; i++)
    {
        Connection e(9, 0);
        auto bad = good;
        int flips = 1 + static_cast<int>(rng() % 4);
        for (int f = 0; f < flips; f++)
            bad[rng() % bad.size()] = static_cast<uint8_t>(rng());
        if (rng() % 4 == 0)
            bad.resize(rng() % bad.size());
        e.OnPacket(bad.data(), bad.size(), 1);
        Message m;
        while (e.Receive(m))
        {
        }
        std::vector<std::vector<uint8_t>> out;
        e.Update(2, out);
    }
}

void TestCommandLine()
{
    auto args = SplitCommandLine("\"C:\\Program Files\\re0\\re0hd.exe\"  --join 192.168.0.4:27350 --name \"Ted J\"");
    CHECK(args.size() == 5);
    CHECK(args[0] == "C:\\Program Files\\re0\\re0hd.exe");
    CHECK(args[4] == "Ted J");

    std::vector<std::string> warnings;
    auto ini = CoopArgsToSettings(args, &warnings);
    CHECK(warnings.empty());
    auto guest = ParseCoopSettings(ini);
    CHECK(guest.session && guest.role == Role::Guest);
    CHECK(guest.peer == "192.168.0.4" && guest.port == 27350 && guest.bindAddress == "0.0.0.0" && guest.name == "Ted J");

    auto host = ParseCoopSettings(CoopArgsToSettings(SplitCommandLine("re0hd.exe --host 0.0.0.0:27400")));
    CHECK(host.session && host.role == Role::Host && host.bindAddress == "0.0.0.0" && host.port == 27400);
    auto bare = ParseCoopSettings(CoopArgsToSettings(SplitCommandLine("re0hd.exe --host")));
    CHECK(bare.session && bare.role == Role::Host && bare.bindAddress == "0.0.0.0" && bare.port == kDefaultPort);
    auto portOnly = ParseCoopSettings(CoopArgsToSettings(SplitCommandLine("re0hd.exe --HOST=:27401")));
    CHECK(portOnly.role == Role::Host && portOnly.bindAddress == "0.0.0.0" && portOnly.port == 27401);
    auto justPort = ParseCoopSettings(CoopArgsToSettings(SplitCommandLine("re0hd.exe --host 27402")));
    CHECK(justPort.bindAddress == "0.0.0.0" && justPort.port == 27402);
    // Review S12: a leading zero is still decimal (was octal: 01234 bound to 668).
    auto zero = ParseCoopSettings(CoopArgsToSettings(SplitCommandLine("re0hd.exe --host 01234")));
    CHECK(zero.port == 1234);
    auto zeroJoin = ParseCoopSettings(CoopArgsToSettings(SplitCommandLine("re0hd.exe --join 127.0.0.1:01234")));
    CHECK(zeroJoin.port == 1234);
    // A host on this PC: the guest binds 127.0.0.1 too (the tests stay off the network).
    CHECK(zeroJoin.bindAddress == "127.0.0.1");
    CHECK(ParseCoopSettings(CoopArgsToSettings(SplitCommandLine("re0hd.exe --join LocalHost"))).bindAddress == "127.0.0.1");
    CHECK(ParseCoopSettings("[coop]\nport=027350\nlocal_port=0100\n").port == 27350 && ParseCoopSettings("[coop]\nlocal_port=0100\n").localPort == 100);
    auto named = ParseCoopSettings(CoopArgsToSettings(SplitCommandLine("re0hd.exe --join=host.lan")));
    CHECK(named.role == Role::Guest && named.peer == "host.lan" && named.port == kDefaultPort);
    auto v6 = ParseCoopSettings(CoopArgsToSettings(SplitCommandLine("re0hd.exe --join [fe80::1]:27350")));
    CHECK(v6.peer == "fe80::1" && v6.port == 27350);

    // No switch: nothing (the game's own arguments are left alone).
    CHECK(CoopArgsToSettings(SplitCommandLine("re0hd.exe -windowed")).empty());
    CHECK(CoopArgsToSettings({}).empty());
    // --join without an address: off, with a warning.
    warnings.clear();
    CHECK(CoopArgsToSettings(SplitCommandLine("re0hd.exe --join"), &warnings).empty());
    CHECK(warnings.size() == 1);
    // A bad port: the default, with a warning.
    warnings.clear();
    auto badPort = ParseCoopSettings(CoopArgsToSettings(SplitCommandLine("re0hd.exe --join 10.0.0.2:99999"), &warnings));
    CHECK(warnings.size() == 1 && badPort.peer == "10.0.0.2" && badPort.port == kDefaultPort);

    // --steam: the Steam link. The guest needs the host's SteamID64 (and then no address); the host's is optional.
    warnings.clear();
    auto steamGuest = ParseCoopSettings(CoopArgsToSettings(SplitCommandLine("re0hd.exe --join --steam 76561190000000002"), &warnings));
    CHECK(warnings.empty() && steamGuest.session && steamGuest.role == Role::Guest && steamGuest.steam &&
          steamGuest.peerSteamId == 76561190000000002ull);
    auto steamHost = ParseCoopSettings(CoopArgsToSettings(SplitCommandLine("re0hd.exe --steam --host --name Ted")));
    CHECK(steamHost.session && steamHost.role == Role::Host && steamHost.steam && steamHost.peerSteamId == 0 && steamHost.name == "Ted");
    warnings.clear();
    CHECK(CoopArgsToSettings(SplitCommandLine("re0hd.exe --join --steam"), &warnings).empty());
    CHECK(warnings.size() == 1);
    CHECK(!ParseCoopSettings(CoopArgsToSettings(SplitCommandLine("re0hd.exe --host 0.0.0.0"))).steam);

    // After enhanced-debug.ini's [coop]: the switches win, its other keys stay.
    auto debug = DebugIniCoopSection("bot=1\r\n[coop]\r\nname=Rebecca\r\nleech_sync=0\r\nnet_delay=10\r\n");
    auto merged = ParseCoopSettings(debug.text + CoopArgsToSettings(SplitCommandLine("re0hd.exe --join 192.168.0.4 --name B")));
    CHECK(merged.role == Role::Guest && merged.peer == "192.168.0.4" && merged.bindAddress == "0.0.0.0");
    CHECK(merged.name == "B" && !merged.game.leechSync && merged.impair.delayMs == 10);
}

// enhanced-debug.ini's [coop] section: the developer and test switches, never a session.
void TestDebugIniSection()
{
    // No [coop] section (the bot's file): nothing, and not several instances.
    auto none = DebugIniCoopSection("bot=1\r\nbot_pipe=re0-enhanced-bot-A\r\n");
    CHECK(!none.present && none.text.empty());
    CHECK(!DebugIniCoopSection("").present);
    // An empty [coop] section: several instances, nothing else.
    auto empty = DebugIniCoopSection("bot=1\r\n[Coop]\r\n");
    CHECK(empty.present);
    auto emptyCfg = ParseCoopSettings(empty.text);
    CHECK(!emptyCfg.session && !emptyCfg.coopKeys && emptyCfg.invites);

    // The session keys are dropped with a warning each; the lines before [coop] and in other sections are not co-op's.
    std::vector<std::string> warnings;
    auto s = DebugIniCoopSection("bot=1\nnet_delay=99\n[coop]\nrole=host\npeer=10.0.0.2\nport=1\nlocal_port=2\nbind=0.0.0.0\n"
                                 "transport=steam\npeer_steamid=76561190000000002\nlobby=local\nname=A ; test\n[other]\nsync=0\n",
                                 &warnings);
    CHECK(s.present && warnings.size() == 7);
    auto cfg = ParseCoopSettings(s.text);
    CHECK(!cfg.session && !cfg.steam && cfg.port == kDefaultPort && cfg.bindAddress == "127.0.0.1" && cfg.peerSteamId == 0);
    CHECK(cfg.localLobby && cfg.name == "A" && !cfg.coopKeys && !cfg.impair.Active() && !cfg.game.sync);

    // The dormant invite tests: invite keys only, co-op stays off until someone joins.
    auto dormant = ParseCoopSettings(DebugIniCoopSection("bot=1\r\n[coop]\r\nlobby=local\r\nlobby_port=27360\r\ninvite_presence=0\r\n").text);
    CHECK(!dormant.session && !dormant.coopKeys && dormant.localLobby && dormant.lobbyPort == 27360 && !dormant.invitePresence);
    // The simulated network with a session from the command line: it doesn't turn co-op on by itself.
    auto sim = ParseCoopSettings(DebugIniCoopSection("[coop]\nnet_delay=20\nnet_jitter=5\n").text);
    CHECK(!sim.session && !sim.coopKeys && sim.impair.delayMs == 20 && sim.impair.jitterMs == 5);
    // An in-game key does (an experiment without a session).
    CHECK(ParseCoopSettings(DebugIniCoopSection("[coop]\npartner=puppet\n").text).coopKeys);
}

void TestConfig()
{
    std::vector<std::string> warnings;
    auto cfg = ParseCoopSettings("\xEF\xBB\xBF; co-op\r\n"
                            "[other]\r\n"
                            "role=guest\r\n"
                            "[Coop]\r\n"
                            "Role = Guest\r\n"
                            "peer=192.168.1.20   ; the host\r\n"
                            "port=27400\r\n"
                            "name=Ted\r\n"
                            "bind=0.0.0.0\r\n"
                            "character=billy\r\n"
                            "send_hz=0x1E\r\n",
                            &warnings);
    CHECK(warnings.empty());
    CHECK(cfg.role == Role::Guest);
    CHECK(cfg.peer == "192.168.1.20");
    CHECK(cfg.port == 27400);
    CHECK(cfg.localPort == 0);
    CHECK(cfg.name == "Ted");
    CHECK(cfg.bindAddress == "0.0.0.0");
    CHECK(cfg.GetString("CHARACTER") == "billy");
    CHECK(cfg.GetInt("send_hz", 0) == 30);
    CHECK(cfg.game.sendHz == 30);
    CHECK(cfg.GetInt("missing", 7) == 7);
    CHECK(cfg.GetString("missing", "x") == "x");

    auto defaults = ParseCoopSettings("");
    CHECK(defaults.role == Role::Host);
    CHECK(defaults.port == kDefaultPort);
    CHECK(defaults.name == "Player");
    CHECK(defaults.bindAddress == "127.0.0.1");

    warnings.clear();
    auto bad = ParseCoopSettings("[coop]\nrole=spectator\nport=99999\nlocal_port=-1\nnoequals\n", &warnings);
    CHECK(bad.role == Role::Host);
    CHECK(bad.port == kDefaultPort);
    CHECK(bad.localPort == 0);
    CHECK(warnings.size() == 4);

    // Steam transport keys.
    auto udp = ParseCoopSettings("[coop]\nrole=guest\n");
    CHECK(!udp.steam && udp.peerSteamId == 0 && udp.steamApi == "auto" && udp.steamChannel == 0);
    warnings.clear();
    auto steam = ParseCoopSettings("[coop]\nrole=guest\ntransport=Steam\npeer_steamid=76561190000000002 ; host\n"
                              "steam_api=P2P\nsteam_channel=3\n",
                              &warnings);
    CHECK(steam.steam);
    CHECK(steam.peerSteamId == 76561190000000002ull);
    CHECK(steam.steamApi == "p2p");
    CHECK(steam.steamChannel == 3);
    CHECK(warnings.empty());
    warnings.clear();
    auto badSteam = ParseCoopSettings("[coop]\ntransport=tcp\npeer_steamid=ted\nsteam_api=sockets\nsteam_channel=-1\n", &warnings);
    CHECK(!badSteam.steam && badSteam.peerSteamId == 0 && badSteam.steamApi == "auto" && badSteam.steamChannel == 0);
    CHECK(warnings.size() == 4);

    // net_*: the simulated network, off unless set; only in [coop] (the old [debug] section is not read).
    CHECK(!cfg.impair.Active() && !defaults.impair.Active());
    warnings.clear();
    auto sim = ParseCoopSettings("[coop]\nrole=host\nnet_delay=75\nnet_jitter=25 ; +-\nnet_loss=2.5\nnet_reorder=1\nnet_bogus=1\n", &warnings);
    CHECK(sim.role == Role::Host);
    CHECK(sim.impair.delayMs == 75 && sim.impair.jitterMs == 25 && sim.impair.lossPermyriad == 250 && sim.impair.reorder);
    CHECK(warnings.size() == 1); // net_bogus
    CHECK(!ParseCoopSettings("[debug]\nnet_delay=75\n").impair.Active());
    warnings.clear();
    auto badSim = ParseCoopSettings("[coop]\nnet_delay=-1\nnet_loss=101\nnet_jitter=x\n", &warnings);
    CHECK(!badSim.impair.Active());
    CHECK(warnings.size() == 3);
}

int main()
{
    TestSequenceNumbers();
    TestPacking();
    TestHeaderLayout();
    TestHandshake();
    TestPerfectLink();
    TestLossyLink();
    TestWraparound();
    TestFragmentation();
    TestInFlightLimit();
    TestReliableShare();
    TestReliableUnderUnreliableLoad();
    TestRtt();
    TestTimeout();
    TestDuplicatesAndStale();
    TestEpochReconnect();
    TestQueueLimits();
    TestInbox();
    TestGameView();
    TestMalformed();
    TestConfig();
    TestCommandLine();
    TestDebugIniSection();
    if (g_failures != 0)
    {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("coop_net_test: all passed\n");
    return 0;
}
