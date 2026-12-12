// Co-op connection over the link abstraction (link.h, endpoint.h), pure: hosts and guests run over
// an in-memory datagram network with loss, duplicates, reordering and outages, on simulated time.
// The UDP link is covered by coop_transport_test, the Steam link by tools/coop_steam_probe.

#include "coop/endpoint.h"
#include "coop/link.h"
#include "coop/net_format.h"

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

using namespace biorand::coop::net;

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
        uint64_t sent = 0;
        uint64_t dropped = 0;

        explicit MemoryNetwork(uint32_t seed = 1) : m_rng(seed) {}

        void Send(const LinkAddress& from, const LinkAddress& to, const uint8_t* data, size_t size, uint64_t now)
        {
            CHECK(size <= kMaxPacketSize);
            sent++;
            int copies = 1 + (Chance(duplicate) ? 1 : 0);
            for (int i = 0; i < copies; i++)
            {
                if (down || Chance(loss))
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
        // A Hello from the same account while the old connection is still active is a second guest.
        Side early(net, LinkAddress{kGuestAddr.host, 3}, kHostAddr, MakeConfig(false, "Too early"), 9);
        early.endpoint.Start(now);
        CHECK(RunUntil(now, 500, {&host, &early}, [&] { return early.endpoint.GetState() == State::Rejected; }));
        // The game takes a while to start again: by then the old connection has been silent > 1.5 s.
        RunUntil(now, 1550, {&host}, [] { return false; });
        CHECK(host.endpoint.GetState() == State::Connected);
        Side restarted(net, LinkAddress{kGuestAddr.host, 2}, kHostAddr, MakeConfig(false, "Guest again"), 3);
        restarted.endpoint.Start(now);
        bool replaced = RunUntil(now, 300, {&host, &restarted}, [&] {
            return restarted.endpoint.GetState() == State::Connected;
        });
        CHECK(replaced);
        CHECK(host.endpoint.PeerName() == "Guest again");
        CHECK(host.endpoint.ConnectionCount() == 2);
        CHECK(host.Logged("connected again"));
        CHECK(host.link.disconnects >= 1);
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
}

int main()
{
    TestHandshakeAndMessages();
    TestRejectAndHostFull();
    TestRoleConflict();
    TestOutageAndReconnect();
    TestRestartedGuestReplacesConnection();
    TestPeerNotKnownYet();
    TestQueueNeedsConnection();
    if (g_failures != 0)
    {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("coop_link_test: all passed\n");
    return 0;
}
