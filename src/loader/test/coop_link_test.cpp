// Co-op connection over the link abstraction (link.h, endpoint.h), pure: hosts and guests run over
// an in-memory datagram network with loss, duplicates, reordering and outages, on simulated time.
// The UDP link is covered by coop_transport_test, the Steam link by tools/coop_steam_probe.

#include "enhanced/coop/endpoint.h"
#include "enhanced/coop/impair.h"
#include "enhanced/coop/invite.h"
#include "enhanced/coop/link.h"
#include "enhanced/coop/net_format.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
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

    // Datagrams between addressed links, delivered after a delay, with optional loss, duplicates
    // and jitter (which reorders). Deterministic: one seeded generator.
    class MemoryNetwork
    {
    public:
        struct Datagram
        {
            uint64_t due;
            uint64_t order;
            LinkAddress from;
            LinkAddress to;
            std::vector<uint8_t> data;
        };

        double loss = 0.0;
        double duplicate = 0.0;
        uint64_t delayMs = 20;
        uint64_t jitterMs = 0;
        bool down = false; // drop everything (an outage)
        bool muteOn = false; // drop everything `muted` sends (a one-way outage)
        LinkAddress muted{};
        int dropDisconnects = 0; // drop the next this many Disconnect datagrams
        uint64_t sent = 0;
        uint64_t dropped = 0;

        explicit MemoryNetwork(uint32_t seed = 1) : m_rng(seed) {}

        void Send(const LinkAddress& from, const LinkAddress& to, const uint8_t* data, size_t size, uint64_t now)
        {
            CHECK(size <= kMaxPacketSize);
            sent++;
            if (dropDisconnects > 0 && size > 6 && data[6] == static_cast<uint8_t>(PacketKind::Disconnect))
            {
                dropDisconnects--;
                dropped++;
                return;
            }
            int copies = 1 + (Chance(duplicate) ? 1 : 0);
            for (int i = 0; i < copies; i++)
            {
                if (down || (muteOn && from == muted) || Chance(loss))
                {
                    dropped++;
                    continue;
                }
                uint64_t jitter = jitterMs != 0 ? m_rng() % (jitterMs + 1) : 0;
                m_queue.push_back(Datagram{now + delayMs + jitter, m_order++, from, to,
                                           std::vector<uint8_t>(data, data + size)});
            }
        }

        // The next datagram for `to` that is due, in due-time order.
        bool Take(const LinkAddress& to, uint64_t now, Datagram& out)
        {
            auto best = m_queue.end();
            for (auto it = m_queue.begin(); it != m_queue.end(); ++it)
                if (it->to == to && it->due <= now &&
                    (best == m_queue.end() || it->due < best->due || (it->due == best->due && it->order < best->order)))
                    best = it;
            if (best == m_queue.end())
                return false;
            out = std::move(*best);
            m_queue.erase(best);
            return true;
        }

    private:
        std::mt19937 m_rng;
        std::deque<Datagram> m_queue;
        uint64_t m_order = 0;

        bool Chance(double p) { return p > 0.0 && std::uniform_real_distribution<double>(0.0, 1.0)(m_rng) < p; }
    };

    class MemoryLink : public IDatagramLink
    {
    public:
        MemoryLink(MemoryNetwork& net, LinkAddress self, LinkAddress peer = {}) : m_net(net), m_self(self), m_peer(peer) {}

        uint64_t now = 0;
        bool peerKnown = true; // false: ResolvePeer fails (like Steam before the game initialised it)
        int connects = 0;
        int disconnects = 0;
        int resolveCalls = 0;

        void Update(uint64_t nowMs) override { now = nowMs; }
        bool Receive(LinkAddress& from, uint8_t* buffer, size_t capacity, size_t& size) override
        {
            MemoryNetwork::Datagram d;
            while (m_net.Take(m_self, now, d))
            {
                if (d.data.size() > capacity)
                    continue;
                from = d.from;
                size = d.data.size();
                std::memcpy(buffer, d.data.data(), size);
                return true;
            }
            return false;
        }
        void Send(const LinkAddress& to, const uint8_t* data, size_t size) override { m_net.Send(m_self, to, data, size, now); }
        bool ResolvePeer(uint64_t, LinkAddress& out) override
        {
            resolveCalls++;
            if (!peerKnown)
                return false;
            out = m_peer;
            return true;
        }
        void Format(const LinkAddress& a, char* out, size_t size) const override
        {
            std::snprintf(out, size, "mem:%llu:%u", static_cast<unsigned long long>(a.host), static_cast<unsigned>(a.port));
        }
        void OnConnected(const LinkAddress&) override { connects++; }
        void OnDisconnected(const LinkAddress&) override { disconnects++; }

        const LinkAddress& Self() const { return m_self; }

    private:
        MemoryNetwork& m_net;
        LinkAddress m_self;
        LinkAddress m_peer;
    };

    constexpr bool kLogToStdout = false;

    EndpointConfig MakeConfig(bool host, const char* name, uint64_t mods = 0xABCDEF)
    {
        EndpointConfig c;
        c.host = host;
        c.timeoutMs = 2000;
        JoinText(c.hello.exeBuild, sizeof(c.hello.exeBuild), "MasterRelease Jan 28 2025");
        JoinText(c.hello.loaderVersion, sizeof(c.hello.loaderVersion), "test");
        JoinText(c.hello.playerName, sizeof(c.hello.playerName), name);
        c.hello.modsHash = mods;
        return c;
    }

    struct Side
    {
        MemoryLink link;
        Endpoint endpoint;
        std::vector<std::string> log;

        // sessionSeed 0: the session generator returns the same id every time.
        Side(MemoryNetwork& net, LinkAddress self, LinkAddress peer, const EndpointConfig& config, uint32_t sessionSeed)
            : link(net, self, peer), endpoint(link, config, MakeLog(), MakeSessions(sessionSeed))
        {
        }

        bool Logged(const char* text) const
        {
            return std::any_of(log.begin(), log.end(), [&](const std::string& l) { return l.find(text) != std::string::npos; });
        }

    private:
        Endpoint::LogFn MakeLog()
        {
            return [this](const char* line) {
                log.emplace_back(line);
                if (kLogToStdout)
                    std::printf("  %s\n", line);
            };
        }
        static Endpoint::SessionFn MakeSessions(uint32_t seed)
        {
            auto counter = std::make_shared<uint32_t>(seed);
            if (seed == 0)
                return [] { return 0x5E55u; };
            return [counter] { return (*counter)++ * 2654435761u + 7; };
        }
    };

    const LinkAddress kHostAddr{76561190000000001ull, 0};
    const LinkAddress kGuestAddr{76561190000000002ull, 0};
    const LinkAddress kGuest2Addr{76561190000000003ull, 0};

    template <typename Pred>
    bool RunUntil(uint64_t& now, uint64_t limitMs, std::initializer_list<Side*> sides, Pred done, uint64_t stepMs = 5)
    {
        uint64_t end = now + limitMs;
        while (now < end)
        {
            for (Side* s : sides)
                s->endpoint.Poll(now);
            if (done())
                return true;
            now += stepMs;
        }
        return done();
    }

    // Protocol 13: a host that keeps Billy (a session re-formed from a game that goes on) gives the guest Rebecca.
    void TestAssignedCharacter()
    {
        MemoryNetwork net(11);
        EndpointConfig hc = MakeConfig(true, "Host");
        hc.guestCharacter = Character::Rebecca;
        Side host(net, kHostAddr, {}, hc, 100);
        Side guest(net, kGuestAddr, kHostAddr, MakeConfig(false, "Guest"), 200);
        uint64_t now = 1000;
        host.endpoint.Start(now);
        guest.endpoint.Start(now);
        CHECK(guest.endpoint.AssignedCharacter() == Character::Billy); // before any reply
        bool connected = RunUntil(now, 10000, {&host, &guest}, [&] {
            return host.endpoint.GetState() == State::Connected && guest.endpoint.GetState() == State::Connected;
        });
        CHECK(connected);
        CHECK(guest.endpoint.AssignedCharacter() == Character::Rebecca);
    }

    void TestHandshakeAndMessages()
    {
        MemoryNetwork net(7);
        net.loss = 0.2;
        net.duplicate = 0.05;
        net.jitterMs = 30;
        Side host(net, kHostAddr, {}, MakeConfig(true, "Rebecca player"), 100);
        Side guest(net, kGuestAddr, kHostAddr, MakeConfig(false, "Billy player"), 200);
        uint64_t now = 1000;
        host.endpoint.Start(now);
        guest.endpoint.Start(now);
        CHECK(host.endpoint.GetState() == State::Listening);
        CHECK(guest.endpoint.GetState() == State::Connecting);

        bool connected = RunUntil(now, 10000, {&host, &guest}, [&] {
            return host.endpoint.GetState() == State::Connected && guest.endpoint.GetState() == State::Connected;
        });
        CHECK(connected);
        CHECK(host.endpoint.PeerName() == "Billy player");
        CHECK(guest.endpoint.PeerName() == "Rebecca player");
        CHECK(guest.endpoint.AssignedCharacter() == Character::Billy); // the host's default (it plays Rebecca)
        CHECK(host.endpoint.ConnectionCount() == 1 && guest.endpoint.ConnectionCount() == 1);
        CHECK(host.endpoint.Peer() == kGuestAddr);
        CHECK(guest.endpoint.Peer() == kHostAddr);
        CHECK(host.link.connects == 1 && guest.link.connects == 1);

        // A save-sized reliable message and 50 small ones each way, plus unreliable state.
        auto big = Pattern(0x1C850, 1);
        CHECK(host.endpoint.Queue(0x100, true, big.data(), big.size()));
        for (uint32_t i = 0; i < 50; i++)
        {
            auto small = Pattern(10 + i, 100 + i);
            CHECK(host.endpoint.Queue(0x101, true, small.data(), small.size()));
            auto back = Pattern(20 + i, 300 + i);
            CHECK(guest.endpoint.Queue(0x102, true, back.data(), back.size()));
        }
        std::vector<Message> atGuest, atHost;
        int unreliableSeq = 0;
        RunUntil(now, 30000, {&host, &guest}, [&] {
            uint8_t state[64] = {};
            state[0] = static_cast<uint8_t>(unreliableSeq++);
            guest.endpoint.Queue(0x110, false, state, sizeof(state));
            Message m;
            while (guest.endpoint.Receive(m))
                atGuest.push_back(std::move(m));
            while (host.endpoint.Receive(m))
                if (m.reliable)
                    atHost.push_back(std::move(m));
            return atGuest.size() >= 51 && atHost.size() >= 50;
        });
        CHECK(atGuest.size() == 51);
        CHECK(atHost.size() == 50);
        if (atGuest.size() == 51)
        {
            CHECK(atGuest[0].type == 0x100 && atGuest[0].payload == big);
            bool inOrder = true;
            for (uint32_t i = 0; i < 50; i++)
                inOrder = inOrder && atGuest[1 + i].type == 0x101 && atGuest[1 + i].payload == Pattern(10 + i, 100 + i);
            CHECK(inOrder);
        }
        if (atHost.size() == 50)
        {
            bool inOrder = true;
            for (uint32_t i = 0; i < 50; i++)
                inOrder = inOrder && atHost[i].type == 0x102 && atHost[i].payload == Pattern(20 + i, 300 + i);
            CHECK(inOrder);
        }
        CHECK(net.dropped > 0);
        CHECK(host.endpoint.GetState() == State::Connected && guest.endpoint.GetState() == State::Connected);

        // Leaving: the other side sees the Disconnect, lingers, then listens / reconnects.
        guest.endpoint.Close();
        CHECK(guest.endpoint.GetState() == State::Off);
        CHECK(guest.link.disconnects == 1);
        net.loss = 0.0; // the three Disconnects are already sent; make sure one arrives
        bool hostSaw = RunUntil(now, 1000, {&host}, [&] { return host.endpoint.GetState() != State::Connected; });
        CHECK(hostSaw);
        // (with 20% loss on the Disconnects already in flight the host may also time out)
        CHECK(host.endpoint.GetState() == State::Disconnected || host.endpoint.GetState() == State::TimedOut ||
              host.endpoint.GetState() == State::Listening);
        RunUntil(now, 5000, {&host}, [&] { return host.endpoint.GetState() == State::Listening; });
        CHECK(host.endpoint.GetState() == State::Listening);
    }

    // M19: a player that leaves (Close) says so in its Disconnect; a reset's Disconnect doesn't. The other side
    // can then end the session at once instead of waiting for a reconnect.
    void TestPeerLeftVersusReset()
    {
        MemoryNetwork net(11);
        Side host(net, kHostAddr, {}, MakeConfig(true, "Host"), 300);
        Side guest(net, kGuestAddr, kHostAddr, MakeConfig(false, "Guest"), 400);
        uint64_t now = 1000;
        host.endpoint.Start(now);
        guest.endpoint.Start(now);
        auto bothConnected = [&] { return host.endpoint.GetState() == State::Connected && guest.endpoint.GetState() == State::Connected; };
        CHECK(RunUntil(now, 5000, {&host, &guest}, bothConnected));
        CHECK(!host.endpoint.PeerLeft() && !guest.endpoint.PeerLeft());

        // A reset (a queue overflow, a protocol error): both reconnect; not a leave.
        guest.endpoint.Reset("test reset", now);
        CHECK(RunUntil(now, 1000, {&host}, [&] { return host.endpoint.GetState() == State::Disconnected; }));
        CHECK(!host.endpoint.PeerLeft());
        CHECK(RunUntil(now, 10000, {&host, &guest}, bothConnected));
        CHECK(!host.endpoint.PeerLeft());

        // The host leaves: the guest sees it as a leave; the flag clears on the next connection.
        host.endpoint.Close();
        CHECK(host.Logged("we leave"));
        CHECK(RunUntil(now, 1000, {&guest}, [&] { return guest.endpoint.GetState() == State::Disconnected; }));
        CHECK(guest.endpoint.PeerLeft());
        CHECK(guest.Logged("the other player left"));
        host.endpoint.Start(now);
        CHECK(RunUntil(now, 10000, {&host, &guest}, bothConnected));
        CHECK(!guest.endpoint.PeerLeft());
    }

    void TestRejectAndHostFull()
    {
        MemoryNetwork net(3);
        Side host(net, kHostAddr, {}, MakeConfig(true, "Host"), 1);
        Side wrongMods(net, kGuestAddr, kHostAddr, MakeConfig(false, "Wrong mods", 0x1234), 2);
        uint64_t now = 0;
        host.endpoint.Start(now);
        wrongMods.endpoint.Start(now);
        bool rejected = RunUntil(now, 3000, {&host, &wrongMods}, [&] { return wrongMods.endpoint.GetState() == State::Rejected; });
        CHECK(rejected);
        CHECK(wrongMods.endpoint.RejectText().find("mods") != std::string::npos);
        CHECK(host.endpoint.GetState() == State::Listening);
        CHECK(host.Logged("refused guest \"Wrong mods\""));
        CHECK(wrongMods.Logged("the host refused us"));
        // A rejected guest stops sending Hellos.
        uint64_t sentBefore = net.sent;
        RunUntil(now, 2000, {&wrongMods}, [] { return false; });
        CHECK(net.sent == sentBefore);

        // One guest connects; a second guest from another account is refused while it is active.
        Side guest(net, kGuestAddr, kHostAddr, MakeConfig(false, "Guest"), 3);
        Side second(net, kGuest2Addr, kHostAddr, MakeConfig(false, "Second"), 4);
        guest.endpoint.Start(now);
        bool connected = RunUntil(now, 3000, {&host, &guest}, [&] { return guest.endpoint.GetState() == State::Connected; });
        CHECK(connected);
        second.endpoint.Start(now);
        bool full = RunUntil(now, 3000, {&host, &guest, &second}, [&] { return second.endpoint.GetState() == State::Rejected; });
        CHECK(full);
        CHECK(second.endpoint.RejectText().find("already") != std::string::npos || second.Logged("host full") ||
              second.Logged("full"));
        CHECK(guest.endpoint.GetState() == State::Connected);
        CHECK(host.endpoint.PeerName() == "Guest");
    }

    void TestRoleConflict()
    {
        MemoryNetwork net(4);
        Side a(net, kHostAddr, kGuestAddr, MakeConfig(false, "A"), 1);
        Side b(net, kGuestAddr, kHostAddr, MakeConfig(false, "B"), 2);
        uint64_t now = 0;
        a.endpoint.Start(now);
        b.endpoint.Start(now);
        bool rejected = RunUntil(now, 3000, {&a, &b}, [&] {
            return a.endpoint.GetState() == State::Rejected && b.endpoint.GetState() == State::Rejected;
        });
        CHECK(rejected);
        CHECK(a.endpoint.RejectText().find("role=guest") != std::string::npos);
    }

    void TestOutageAndReconnect()
    {
        MemoryNetwork net(5);
        Side host(net, kHostAddr, {}, MakeConfig(true, "Host"), 1);
        Side guest(net, kGuestAddr, kHostAddr, MakeConfig(false, "Guest"), 2);
        uint64_t now = 0;
        host.endpoint.Start(now);
        guest.endpoint.Start(now);
        CHECK(RunUntil(now, 3000, {&host, &guest}, [&] { return guest.endpoint.GetState() == State::Connected; }));
        net.down = true;
        bool timedOut = RunUntil(now, 5000, {&host, &guest}, [&] {
            return host.endpoint.GetState() == State::TimedOut && guest.endpoint.GetState() == State::TimedOut;
        });
        CHECK(timedOut);
        CHECK(host.Logged("timed out"));
        net.down = false;
        bool back = RunUntil(now, 10000, {&host, &guest}, [&] {
            return host.endpoint.GetState() == State::Connected && guest.endpoint.GetState() == State::Connected;
        });
        CHECK(back);
        CHECK(host.endpoint.ConnectionCount() == 2 && guest.endpoint.ConnectionCount() == 2);
        // Messages flow on the new connection.
        uint8_t hi[3] = {1, 2, 3};
        CHECK(guest.endpoint.Queue(0x120, true, hi, sizeof(hi)));
        Message m;
        bool got = RunUntil(now, 2000, {&host, &guest}, [&] { return host.endpoint.Receive(m); });
        CHECK(got && m.type == 0x120 && m.payload.size() == 3);
    }

    void TestRestartedGuestReplacesConnection()
    {
        // The guest's game restarts: same host (IP / SteamID), another port and a new session. Once
        // the old connection has been silent for kReplaceSilentMs, the new Hello replaces it.
        MemoryNetwork net(6);
        Side host(net, kHostAddr, {}, MakeConfig(true, "Host"), 1);
        auto guest = std::make_unique<Side>(net, LinkAddress{kGuestAddr.host, 1}, kHostAddr, MakeConfig(false, "Guest"), 2);
        uint64_t now = 0;
        host.endpoint.Start(now);
        guest->endpoint.Start(now);
        CHECK(RunUntil(now, 3000, {&host, guest.get()}, [&] { return host.endpoint.GetState() == State::Connected; }));
        guest.reset(); // crashed: no Disconnect

        // Review S6: the game is back at once, while the old connection is still active. Its Hello is
        // told to retry (not "host full"), and replaces the old connection once that has gone silent.
        auto fast = std::make_unique<Side>(net, LinkAddress{kGuestAddr.host, 3}, kHostAddr, MakeConfig(false, "Guest fast"), 9);
        fast->endpoint.Start(now);
        uint64_t restartAt = now;
        CHECK(RunUntil(now, 500, {&host, fast.get()}, [&] { return fast->Logged("still has our previous connection"); }));
        CHECK(fast->endpoint.GetState() == State::Connecting);
        CHECK(host.endpoint.GetState() == State::Connected && host.endpoint.PeerName() == "Guest");
        CHECK(host.Logged("still connected"));
        CHECK(RunUntil(now, 2500, {&host, fast.get()}, [&] { return fast->endpoint.GetState() == State::Connected; }));
        CHECK(now - restartAt < Endpoint::kReplaceSilentMs + 500);
        CHECK(!fast->Logged("the host refused us"));
        CHECK(host.endpoint.PeerName() == "Guest fast");
        CHECK(host.endpoint.ConnectionCount() == 2);
        CHECK(host.Logged("connected again"));
        CHECK(host.link.disconnects >= 1);
        fast.reset(); // crashed again

        // The game takes a while to start again: by then the old connection has been silent > 1.5 s,
        // and the first Hello replaces it.
        RunUntil(now, 1550, {&host}, [] { return false; });
        CHECK(host.endpoint.GetState() == State::Connected);
        Side restarted(net, LinkAddress{kGuestAddr.host, 2}, kHostAddr, MakeConfig(false, "Guest again"), 3);
        restarted.endpoint.Start(now);
        bool replaced = RunUntil(now, 300, {&host, &restarted}, [&] {
            return restarted.endpoint.GetState() == State::Connected;
        });
        CHECK(replaced);
        CHECK(!restarted.Logged("still has our previous connection"));
        CHECK(host.endpoint.PeerName() == "Guest again");
        CHECK(host.endpoint.ConnectionCount() == 3);
    }

    // Review S6: a second guest on the same host (IP / SteamID) as an active guest is told to retry, so
    // it isn't refused at once, but it gives up after kStillConnectedRetryMs while the first guest stays.
    void TestSameHostSecondGuestGivesUp()
    {
        MemoryNetwork net(16);
        Side host(net, kHostAddr, {}, MakeConfig(true, "Host"), 1);
        Side guest(net, LinkAddress{kGuestAddr.host, 1}, kHostAddr, MakeConfig(false, "Guest"), 2);
        uint64_t now = 0;
        host.endpoint.Start(now);
        guest.endpoint.Start(now);
        CHECK(RunUntil(now, 3000, {&host, &guest}, [&] { return host.endpoint.GetState() == State::Connected; }));
        Side second(net, LinkAddress{kGuestAddr.host, 2}, kHostAddr, MakeConfig(false, "Second"), 3);
        second.endpoint.Start(now);
        RunUntil(now, 3000, {&host, &guest, &second}, [] { return false; });
        CHECK(second.endpoint.GetState() == State::Connecting);
        CHECK(second.Logged("still has our previous connection"));
        CHECK(RunUntil(now, 4000, {&host, &guest, &second}, [&] { return second.endpoint.GetState() == State::Rejected; }));
        CHECK(second.endpoint.RejectText().find("active connection") != std::string::npos);
        CHECK(guest.endpoint.GetState() == State::Connected && host.endpoint.PeerName() == "Guest");
        CHECK(host.endpoint.ConnectionCount() == 1);
        // A rejected guest stops sending Hellos.
        uint64_t sentBefore = net.sent;
        RunUntil(now, 1000, {&second}, [] { return false; });
        CHECK(net.sent == sentBefore);
    }

    // Review S5: a reset whose Disconnects are all lost. The other side still sends on the old
    // connection and is answered with another Disconnect, so both reconnect well within an invite
    // session's reconnect grace (SessionEnd, 5 s) instead of the guest timing out (10 s), which
    // would end the session.
    void TestResetDisconnectLost()
    {
        using enhanced::coop::invite::DropKind;
        using enhanced::coop::invite::SessionEnd;
        for (bool hostResets : {true, false})
        {
            MemoryNetwork net(hostResets ? 51 : 52);
            EndpointConfig hc = MakeConfig(true, "Host"), gc = MakeConfig(false, "Guest");
            hc.timeoutMs = gc.timeoutMs = 10000; // the game's
            Side host(net, kHostAddr, {}, hc, 1);
            Side guest(net, kGuestAddr, kHostAddr, gc, 2);
            uint64_t now = 0;
            host.endpoint.Start(now);
            guest.endpoint.Start(now);
            auto bothConnected = [&] {
                return host.endpoint.GetState() == State::Connected && guest.endpoint.GetState() == State::Connected;
            };
            CHECK(RunUntil(now, 3000, {&host, &guest}, bothConnected));

            // invite_glue's SessionEndTick on both PCs.
            SessionEnd hostEnd, guestEnd;
            bool stopped = false;
            auto dropOf = [](const Endpoint& e) {
                State st = e.GetState();
                return st == State::Connected ? DropKind::None
                       : e.PeerLeft()         ? DropKind::Left
                       : st == State::TimedOut ? DropKind::TimedOut
                                               : DropKind::Other;
            };
            auto ends = [&] {
                stopped = hostEnd.Update(now, true, dropOf(host.endpoint), false).stopNetwork || stopped;
                stopped = guestEnd.Update(now, true, dropOf(guest.endpoint), false).stopNetwork || stopped;
            };

            Side& resetter = hostResets ? host : guest;
            Side& other = hostResets ? guest : host;
            net.dropDisconnects = Endpoint::kResetNotices;
            resetter.endpoint.Reset("test reset", now);
            uint64_t resetAt = now;
            bool back = RunUntil(now, 15000, {&host, &guest}, [&] {
                ends();
                return bothConnected() && host.endpoint.ConnectionCount() == 2 && guest.endpoint.ConnectionCount() == 2;
            });
            CHECK(back);
            CHECK(net.dropDisconnects == 0); // all three were lost
            CHECK(now - resetAt < SessionEnd::kReconnectGraceMs);
            CHECK(resetter.Logged("telling it again"));
            CHECK(other.Logged("the other player disconnected"));
            CHECK(!host.Logged("timed out") && !guest.Logged("timed out"));
            // The sessions go on.
            RunUntil(now, 6000, {&host, &guest}, [&] {
                ends();
                return false;
            });
            CHECK(!stopped);
            CHECK(hostEnd.GetStage() == SessionEnd::Stage::Idle && guestEnd.GetStage() == SessionEnd::Stage::Idle);
            CHECK(bothConnected());
        }
    }

    void TestPeerNotKnownYet()
    {
        // A link that can't resolve the peer yet (Steam before the game's SteamAPI_Init): the guest
        // stays Connecting, sends nothing, and connects once the link knows the peer.
        MemoryNetwork net(8);
        Side host(net, kHostAddr, {}, MakeConfig(true, "Host"), 1);
        Side guest(net, kGuestAddr, kHostAddr, MakeConfig(false, "Guest"), 2);
        guest.link.peerKnown = false;
        uint64_t now = 0;
        host.endpoint.Start(now);
        guest.endpoint.Start(now);
        RunUntil(now, 2000, {&host, &guest}, [] { return false; });
        CHECK(guest.endpoint.GetState() == State::Connecting);
        CHECK(net.sent == 0);
        CHECK(guest.link.resolveCalls > 0);
        guest.link.peerKnown = true;
        CHECK(RunUntil(now, 2000, {&host, &guest}, [&] { return guest.endpoint.GetState() == State::Connected; }));
        CHECK(guest.Logged("connecting to mem:"));
    }

    std::vector<uint8_t> Tagged(uint8_t generation, uint32_t index, size_t size)
    {
        auto p = Pattern(size, generation * 1000u + index);
        p[0] = generation;
        std::memcpy(p.data() + 1, &index, sizeof(index));
        return p;
    }

    // The guest reconnects while messages of the first connection are still on the wire (some
    // delayed past the reconnect) or not yet taken by the host, over 20% loss: the host gets
    // only the second connection's messages, all of them and in order.
    void TestReconnectWithPacketsInFlight()
    {
        MemoryNetwork net(21);
        net.loss = 0.2;
        net.duplicate = 0.05;
        net.jitterMs = 30;
        Side host(net, kHostAddr, {}, MakeConfig(true, "Host"), 1);
        Side guest(net, kGuestAddr, kHostAddr, MakeConfig(false, "Guest"), 2);
        uint64_t now = 0;
        host.endpoint.Start(now);
        guest.endpoint.Start(now);
        CHECK(RunUntil(now, 10000, {&host, &guest}, [&] {
            return host.endpoint.GetState() == State::Connected && guest.endpoint.GetState() == State::Connected;
        }));
        uint32_t firstSession = guest.endpoint.Session();
        uint32_t firstEpoch = host.endpoint.Epoch();
        CHECK(firstEpoch != 0 && guest.endpoint.Epoch() == firstEpoch);

        // Generation 1: the host doesn't take these yet. The second half is slow (3 s on the wire).
        for (uint32_t i = 0; i < 60; i++)
        {
            if (i == 30)
            {
                RunUntil(now, 200, {&host, &guest}, [] { return false; });
                net.delayMs = 3000;
            }
            auto p = Tagged(1, i, 40 + i * 30);
            CHECK(guest.endpoint.Queue(0x150, true, p.data(), p.size()));
            CHECK(guest.endpoint.Queue(0x151, false, p.data(), 64));
            CHECK(host.endpoint.Queue(0x152, true, p.data(), p.size()));
        }
        RunUntil(now, 100, {&host, &guest}, [] { return false; });
        uint64_t slowUntil = now + 3500;
        net.delayMs = 20;

        // The guest drops the connection (as on a protocol error) and connects again.
        guest.endpoint.Reset("test", now);
        CHECK(guest.endpoint.GetState() == State::Disconnected);
        CHECK(RunUntil(now, 15000, {&host, &guest}, [&] {
            return host.endpoint.GetState() == State::Connected && guest.endpoint.GetState() == State::Connected &&
                   host.endpoint.ConnectionCount() == 2 && guest.endpoint.ConnectionCount() == 2;
        }));
        CHECK(guest.endpoint.Session() != firstSession);
        CHECK(host.endpoint.Epoch() != firstEpoch && guest.endpoint.Epoch() == host.endpoint.Epoch());

        // Generation 2.
        for (uint32_t i = 0; i < 30; i++)
        {
            auto p = Tagged(2, i, 40 + i * 30);
            CHECK(guest.endpoint.Queue(0x150, true, p.data(), p.size()));
            CHECK(guest.endpoint.Queue(0x151, false, p.data(), 64));
        }
        std::vector<Message> got;
        int reliable = 0;
        RunUntil(now, 20000, {&host, &guest}, [&] {
            Message m;
            while (host.endpoint.Receive(m))
            {
                reliable += m.reliable ? 1 : 0;
                got.push_back(std::move(m));
            }
            Message g;
            while (guest.endpoint.Receive(g))
                got.push_back(std::move(g)); // nothing: the host's generation 1 went to the old connection
            return reliable >= 30 && now >= slowUntil;
        });
        CHECK(reliable == 30);
        bool onlyNew = true, inOrder = true;
        uint32_t next = 0;
        for (const auto& m : got)
        {
            onlyNew = onlyNew && m.payload[0] == 2 && m.type != 0x152 && m.epoch == 2;
            if (m.type == 0x150)
            {
                inOrder = inOrder && m.payload == Tagged(2, next, 40 + next * 30);
                next++;
            }
        }
        CHECK(onlyNew);
        CHECK(inOrder);
        CHECK(host.endpoint.InboxStatistics().droppedStale > 0); // generation 1, never taken
    }

    // A late copy of the guest's first Hello reaches the host after the guest has reconnected
    // with a new session, while that connection is quiet: it must not replace it.
    void TestStaleHelloIgnored()
    {
        MemoryNetwork net(22);
        Side host(net, kHostAddr, {}, MakeConfig(true, "Host"), 1);
        Side guest(net, kGuestAddr, kHostAddr, MakeConfig(false, "Guest"), 2);
        uint64_t now = 0;
        host.endpoint.Start(now);
        guest.endpoint.Start(now);
        CHECK(RunUntil(now, 3000, {&host, &guest}, [&] { return guest.endpoint.GetState() == State::Connected; }));
        uint32_t first = guest.endpoint.Session();
        guest.endpoint.Reset("test", now);
        CHECK(RunUntil(now, 8000, {&host, &guest}, [&] {
            return host.endpoint.ConnectionCount() == 2 && guest.endpoint.GetState() == State::Connected;
        }));
        uint32_t second = guest.endpoint.Session();
        CHECK(second != first && host.endpoint.Session() == second);

        // The guest's game is busy for 1.6 s (nothing sent), then the old Hello arrives.
        RunUntil(now, 1600, {&host}, [] { return false; });
        uint8_t buf[kMaxPacketSize];
        Writer w(buf, sizeof(buf));
        PacketHeader h;
        h.kind = PacketKind::Hello;
        h.session = first;
        WriteHeader(w, h);
        Hello hello = MakeConfig(false, "Guest").hello;
        hello.role = Role::Guest;
        WriteHello(w, hello);
        net.Send(kGuestAddr, kHostAddr, buf, w.Size(), now);
        RunUntil(now, 100, {&host}, [] { return false; });
        CHECK(host.endpoint.GetState() == State::Connected);
        CHECK(host.endpoint.ConnectionCount() == 2 && host.endpoint.Session() == second);
        CHECK(!host.Logged("connected again"));

        // The guest carries on with its connection.
        uint8_t hi[2] = {7, 8};
        CHECK(guest.endpoint.Queue(0x160, true, hi, sizeof(hi)));
        Message m;
        CHECK(RunUntil(now, 2000, {&host, &guest}, [&] { return host.endpoint.Receive(m); }));
        CHECK(m.type == 0x160 && m.epoch == 2);
        CHECK(guest.endpoint.GetState() == State::Connected && guest.endpoint.ConnectionCount() == 2);
    }

    // The host accepts the guest, but none of its replies arrive and that connection times out.
    // The guest, still sending Hellos of that session, is told the session is used and retries
    // with a new one.
    void TestStaleSessionRetry()
    {
        MemoryNetwork net(23);
        net.muted = kHostAddr;
        net.muteOn = true;
        Side host(net, kHostAddr, {}, MakeConfig(true, "Host"), 1);
        // A session generator that always returns the same id: the guest must still change it.
        Side guest(net, kGuestAddr, kHostAddr, MakeConfig(false, "Guest"), 0);
        uint64_t now = 0;
        host.endpoint.Start(now);
        guest.endpoint.Start(now);
        RunUntil(now, 2500, {&host, &guest}, [] { return false; });
        CHECK(host.Logged("timed out"));
        CHECK(guest.endpoint.GetState() == State::Connecting);
        net.muteOn = false;
        CHECK(RunUntil(now, 5000, {&host, &guest}, [&] {
            return host.endpoint.GetState() == State::Connected && guest.endpoint.GetState() == State::Connected;
        }));
        CHECK(guest.Logged("already used session"));
        CHECK(host.endpoint.ConnectionCount() == 2 && guest.endpoint.ConnectionCount() == 1);
        CHECK(host.endpoint.Session() == guest.endpoint.Session());
    }

    void TestQueueNeedsConnection()
    {
        MemoryNetwork net(9);
        Side host(net, kHostAddr, {}, MakeConfig(true, "Host"), 1);
        uint8_t b = 0;
        host.endpoint.Start(0);
        CHECK(!host.endpoint.Queue(0x100, true, &b, 1));
        CHECK(!host.endpoint.Queue(0x100, false, &b, 1));
        Message m;
        CHECK(!host.endpoint.Receive(m));
        CHECK(std::string(StateName(State::TimedOut)) == "timed out");
    }

    // ImpairedLink (impair.h, the debug [debug] net_* keys) on its own: delay, order, loss, cut.
    void TestImpairedLink()
    {
        MemoryNetwork net(31);
        net.delayMs = 0;
        MemoryLink a(net, kHostAddr, kGuestAddr), b(net, kGuestAddr, kHostAddr);
        ImpairmentControl control;
        ImpairedLink ia(a, control, 77);
        uint8_t buf[kMaxPacketSize];
        LinkAddress from;
        size_t size = 0;
        auto tick = [&](uint64_t now) {
            ia.Update(now);
            b.Update(now);
            a.Update(now);
        };

        // Nothing set: straight through.
        tick(0);
        uint8_t one = 1;
        ia.Send(kGuestAddr, &one, 1);
        CHECK(b.Receive(from, buf, sizeof(buf), size) && size == 1 && buf[0] == 1);

        // 100 ms delay.
        Impairment s;
        s.delayMs = 100;
        control.Set(s);
        uint8_t two = 2;
        ia.Send(kGuestAddr, &two, 1);
        tick(99);
        CHECK(!b.Receive(from, buf, sizeof(buf), size));
        tick(100);
        CHECK(b.Receive(from, buf, sizeof(buf), size) && buf[0] == 2);

        // Jitter keeps the order unless reorder is set; the delay stays within delay +- jitter.
        s.delayMs = 50;
        s.jitterMs = 40;
        control.Set(s);
        uint64_t now = 200;
        uint32_t next = 0, got = 0;
        bool inOrder = true;
        for (uint32_t i = 0; i < 1000; i++, now++)
        {
            tick(now);
            ia.Send(kGuestAddr, reinterpret_cast<const uint8_t*>(&i), sizeof(i));
            while (b.Receive(from, buf, sizeof(buf), size))
            {
                uint32_t v;
                std::memcpy(&v, buf, sizeof(v));
                inOrder = inOrder && v == next;
                next = v + 1;
                got++;
            }
        }
        for (int k = 0; k < 200; k++, now++)
        {
            tick(now);
            while (b.Receive(from, buf, sizeof(buf), size))
            {
                uint32_t v;
                std::memcpy(&v, buf, sizeof(v));
                inOrder = inOrder && v == next;
                next = v + 1;
                got++;
            }
        }
        CHECK(inOrder && got == 1000);
        CHECK(ia.Stats().queued == 0 && ia.Stats().queuedPeak >= 10 && ia.Stats().queuedPeak <= 95);

        // Reorder on: some datagrams overtake others.
        s.reorder = true;
        control.Set(s);
        next = 0;
        got = 0;
        uint32_t overtaken = 0;
        for (uint32_t i = 0; i < 1300; i++, now++)
        {
            tick(now);
            if (i < 1000)
                ia.Send(kGuestAddr, reinterpret_cast<const uint8_t*>(&i), sizeof(i));
            while (b.Receive(from, buf, sizeof(buf), size))
            {
                uint32_t v;
                std::memcpy(&v, buf, sizeof(v));
                overtaken += v < next ? 1 : 0;
                next = std::max(next, v + 1);
                got++;
            }
        }
        CHECK(got == 1000 && overtaken > 100);

        // 10% loss: about a tenth of 20000 datagrams.
        s = Impairment{};
        s.lossPermyriad = 1000;
        control.Set(s);
        got = 0;
        for (uint32_t i = 0; i < 20000; i++)
        {
            ia.Send(kGuestAddr, &one, 1);
            while (b.Receive(from, buf, sizeof(buf), size))
                got++;
        }
        CHECK(got > 17600 && got < 18400);
        CHECK(ia.Stats().dropped == 20000 - got);

        // A cut drops both ways until it ends; then everything flows again.
        control.Set(Impairment{});
        control.Blackhole(500);
        tick(now);
        CHECK(ia.Cutting());
        ia.Send(kGuestAddr, &one, 1);
        CHECK(!b.Receive(from, buf, sizeof(buf), size));
        b.Send(kHostAddr, &two, 1);
        tick(now + 1);
        CHECK(!ia.Receive(from, buf, sizeof(buf), size));
        tick(now + 500);
        CHECK(!ia.Cutting());
        ia.Send(kGuestAddr, &one, 1);
        CHECK(b.Receive(from, buf, sizeof(buf), size) && buf[0] == 1);
        b.Send(kHostAddr, &two, 1);
        CHECK(ia.Receive(from, buf, sizeof(buf), size) && buf[0] == 2);
        CHECK(ia.Stats().cut == 2);

        char text[48];
        Impairment f;
        f.delayMs = 75;
        f.jitterMs = 25;
        f.lossPermyriad = 200;
        FormatImpairment(f, text, sizeof(text));
        CHECK(std::string(text) == "75+-25ms 2.00%");
        FormatImpairment(Impairment{}, text, sizeof(text));
        CHECK(text[0] == '\0');
    }

    // Two endpoints, each sending through an ImpairedLink (200 ms +- 50, 10% loss each way, so a
    // round trip of about 400 ms): the reliable stream arrives whole and in order. Then the guest's
    // link is cut past the timeout: both sides time out, and reconnect once the cut ends.
    void TestEndpointsOverImpairedLinks()
    {
        MemoryNetwork net(41);
        net.delayMs = 0;
        MemoryLink hl(net, kHostAddr), gl(net, kGuestAddr, kHostAddr);
        ImpairmentControl hc, gc;
        Impairment s;
        s.delayMs = 200;
        s.jitterMs = 50;
        s.lossPermyriad = 1000;
        hc.Set(s);
        gc.Set(s);
        ImpairedLink hi(hl, hc, 5), gi(gl, gc, 6);
        std::vector<std::string> log;
        auto logFn = [&](const char* line) { log.emplace_back(line); };
        uint32_t sessions = 100;
        Endpoint host(hi, MakeConfig(true, "Host"), logFn, [&] { return sessions++; });
        Endpoint guest(gi, MakeConfig(false, "Guest"), logFn, [&] { return sessions++; });
        uint64_t now = 0;
        host.Start(now);
        guest.Start(now);
        auto run = [&](uint64_t ms, auto done) {
            for (uint64_t end = now + ms; now < end; now += 5)
            {
                host.Poll(now);
                guest.Poll(now);
                if (done())
                    return true;
            }
            return false;
        };
        CHECK(run(10000, [&] { return host.GetState() == State::Connected && guest.GetState() == State::Connected; }));
        for (uint32_t i = 0; i < 300; i++)
        {
            auto p = Pattern(100 + i * 7, i);
            CHECK(guest.Queue(0x150, true, p.data(), p.size()));
        }
        uint32_t got = 0;
        bool ok = true;
        CHECK(run(60000, [&] {
            Message m;
            while (host.Receive(m))
            {
                ok = ok && m.type == 0x150 && m.payload == Pattern(100 + got * 7, got);
                got++;
            }
            return got == 300;
        }));
        CHECK(ok && got == 300);
        run(3000, [] { return false; });
        CHECK(guest.RttMs() > 300.0f && guest.RttMs() < 600.0f);

        // A cut of 3 s against the 2 s timeout.
        gc.Blackhole(3000);
        CHECK(run(2600, [&] { return host.GetState() == State::TimedOut || host.GetState() == State::Listening; }));
        CHECK(run(10000, [&] {
            return host.GetState() == State::Connected && guest.GetState() == State::Connected && host.ConnectionCount() == 2;
        }));
        CHECK(guest.ConnectionCount() == 2);
    }

    // M13's open item, measured: the host's TimerState (20 bytes, every 200 ms while a timer runs) and
    // the story's messages (one a second here) share the reliable ordered stream. At 200 +- 20 ms and
    // 10% loss each way, a lost TimerState holds every story message behind it until its resend. The
    // same run with the periodic states unreliable (as story_sync.h sends them now) keeps the story's
    // delay down to its own losses. Prints both (ms over the one-way delay: mean, p95, max).
    struct DelayStats
    {
        double mean = 0, p95 = 0, max = 0;
        size_t n = 0;
    };
    DelayStats StoryDelays(bool timerReliable, uint32_t seed)
    {
        MemoryNetwork net(seed);
        net.delayMs = 0;
        MemoryLink hl(net, kHostAddr), gl(net, kGuestAddr, kHostAddr);
        ImpairmentControl hc, gc;
        Impairment s;
        s.delayMs = 200;
        s.jitterMs = 20;
        s.lossPermyriad = 1000;
        hc.Set(s);
        gc.Set(s);
        ImpairedLink hi(hl, hc, seed + 1), gi(gl, gc, seed + 2);
        uint32_t sessions = 500;
        Endpoint host(hi, MakeConfig(true, "Host"), [](const char*) {}, [&] { return sessions++; });
        Endpoint guest(gi, MakeConfig(false, "Guest"), [](const char*) {}, [&] { return sessions++; });
        uint64_t now = 0;
        host.Start(now);
        guest.Start(now);
        for (; now < 10000 && !(host.GetState() == State::Connected && guest.GetState() == State::Connected); now += 5)
        {
            host.Poll(now);
            guest.Poll(now);
        }
        CHECK(host.GetState() == State::Connected);
        std::vector<double> delays;
        uint64_t nextTimer = now, nextStory = now + 100;
        uint32_t storySeq = 0;
        uint64_t stopSending = now + 120000; // then 5 s more for the last ones in flight
        for (uint64_t end = stopSending + 5000; now < end; now += 5)
        {
            if (now >= nextTimer && now < stopSending)
            {
                std::vector<uint8_t> t(20, 0x5A);
                CHECK(host.Queue(0x209, timerReliable, t.data(), t.size()));
                nextTimer += 200;
            }
            if (now >= nextStory && now < stopSending)
            {
                std::vector<uint8_t> m(16, 0);
                std::memcpy(m.data(), &now, sizeof(now));
                std::memcpy(m.data() + 8, &storySeq, sizeof(storySeq));
                CHECK(host.Queue(0x201, true, m.data(), m.size()));
                storySeq++;
                nextStory += 1000;
            }
            host.Poll(now);
            guest.Poll(now);
            Message m;
            while (guest.Receive(m))
                if (m.type == 0x201 && m.payload.size() == 16)
                {
                    uint64_t sent;
                    std::memcpy(&sent, m.payload.data(), sizeof(sent));
                    delays.push_back(static_cast<double>(now - sent) - 200.0);
                }
        }
        DelayStats d;
        d.n = delays.size();
        CHECK(d.n == storySeq);
        if (delays.empty())
            return d;
        for (double v : delays)
            d.mean += v;
        d.mean /= static_cast<double>(delays.size());
        std::sort(delays.begin(), delays.end());
        d.p95 = delays[static_cast<size_t>(static_cast<double>(delays.size() - 1) * 0.95)];
        d.max = delays.back();
        return d;
    }

    void TestTimerStatesDontHoldStoryMessages()
    {
        DelayStats shared{}, apart{};
        for (uint32_t seed : {71u, 72u, 73u})
        {
            DelayStats a = StoryDelays(true, seed), b = StoryDelays(false, seed);
            std::printf("story message delay over the one-way 200 ms, 10%% loss (seed %u): TimerState reliable: mean %.0f p95 %.0f "
                        "max %.0f ms (%zu); unreliable: mean %.0f p95 %.0f max %.0f ms (%zu)\n",
                        seed, a.mean, a.p95, a.max, a.n, b.mean, b.p95, b.max, b.n);
            shared.mean += a.mean / 3;
            shared.p95 += a.p95 / 3;
            apart.mean += b.mean / 3;
            apart.p95 += b.p95 / 3;
        }
        CHECK(apart.mean < shared.mean && apart.p95 < shared.p95);
    }
}

int main()
{
    TestHandshakeAndMessages();
    TestAssignedCharacter();
    TestRejectAndHostFull();
    TestPeerLeftVersusReset();
    TestRoleConflict();
    TestOutageAndReconnect();
    TestRestartedGuestReplacesConnection();
    TestSameHostSecondGuestGivesUp();
    TestResetDisconnectLost();
    TestPeerNotKnownYet();
    TestQueueNeedsConnection();
    TestReconnectWithPacketsInFlight();
    TestStaleHelloIgnored();
    TestStaleSessionRetry();
    TestImpairedLink();
    TestEndpointsOverImpairedLinks();
    TestTimerStatesDontHoldStoryMessages();
    if (g_failures != 0)
    {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("coop_link_test: all passed\n");
    return 0;
}
