// Co-op transport (see transport.h): the network thread, the game-thread queues and the UDP link.
// Winsock must come before windows.h (log.h includes it).
#include <winsock2.h>
#include <ws2tcpip.h>

#include "transport.h"

#include "../log.h"
#include "steam_link.h"

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>

#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif

namespace enhanced::coop::net
{
    namespace
    {
        constexpr uint64_t kResolveRetryMs = 5000;
        constexpr DWORD kTickMs = 5;
        constexpr size_t kMaxOutboxBytes = 16 * 1024 * 1024;
        constexpr size_t kMaxOutboxMessages = 65536; // an empty message costs no bytes

        // Milliseconds from the performance counter: GetTickCount64 moves in 15.6 ms steps, too
        // coarse for RTT on a LAN.
        uint64_t NowMs()
        {
            static const uint64_t s_freq = [] {
                LARGE_INTEGER f{};
                QueryPerformanceFrequency(&f);
                return static_cast<uint64_t>(f.QuadPart);
            }();
            LARGE_INTEGER c{};
            QueryPerformanceCounter(&c);
            uint64_t t = static_cast<uint64_t>(c.QuadPart);
            return t / s_freq * 1000 + t % s_freq * 1000 / s_freq;
        }

        // A random, non-zero session id for each connection attempt.
        uint32_t NewSession()
        {
            LARGE_INTEGER qpc{};
            QueryPerformanceCounter(&qpc);
            uint64_t h = Fnv1a64(&qpc, sizeof(qpc));
            DWORD pid = GetCurrentProcessId();
            h = Fnv1a64(&pid, sizeof(pid), h);
            static std::atomic<uint32_t> s_counter{0};
            uint32_t n = s_counter++;
            h = Fnv1a64(&n, sizeof(n), h);
            uint32_t s = static_cast<uint32_t>(h ^ (h >> 32));
            return s != 0 ? s : 1;
        }

        LinkAddress ToLink(const sockaddr_in& a)
        {
            LinkAddress l;
            l.host = a.sin_addr.s_addr;
            l.port = ntohs(a.sin_port);
            return l;
        }

        sockaddr_in ToSockaddr(const LinkAddress& l)
        {
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = static_cast<ULONG>(l.host);
            a.sin_port = htons(static_cast<u_short>(l.port));
            return a;
        }

        // UDP over Winsock, bound to config.bindAddress.
        class UdpLink : public IDatagramLink
        {
        public:
            using LogFn = Endpoint::LogFn;

            UdpLink(const Config& config, LogFn log) : m_config(config), m_log(std::move(log)) {}
            ~UdpLink() override { Close(); }

            bool Open()
            {
                WSADATA wsa;
                if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
                {
                    Log("WSAStartup failed");
                    return false;
                }
                m_wsaStarted = true;
                m_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
                if (m_sock == INVALID_SOCKET)
                {
                    Log("socket failed (%d)", WSAGetLastError());
                    return false;
                }
                // Without this, an ICMP "port unreachable" (the host isn't up yet) makes the next
                // recvfrom fail with WSAECONNRESET.
                BOOL off = FALSE;
                DWORD bytes = 0;
                WSAIoctl(m_sock, SIO_UDP_CONNRESET, &off, sizeof(off), nullptr, 0, &bytes, nullptr, nullptr);
                int bufSize = 1 << 20;
                setsockopt(m_sock, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&bufSize), sizeof(bufSize));
                setsockopt(m_sock, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&bufSize), sizeof(bufSize));

                sockaddr_in local{};
                local.sin_family = AF_INET;
                local.sin_port = htons(m_config.host ? m_config.port : m_config.localPort);
                if (inet_pton(AF_INET, m_config.bindAddress, &local.sin_addr) != 1)
                {
                    Log("bind=%s is not an IPv4 address", m_config.bindAddress);
                    return false;
                }
                if (bind(m_sock, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) == SOCKET_ERROR)
                {
                    Log("could not bind UDP %s:%u (%d); is another game using it?", m_config.bindAddress,
                        static_cast<unsigned>(ntohs(local.sin_port)), WSAGetLastError());
                    return false;
                }
                int len = sizeof(local);
                getsockname(m_sock, reinterpret_cast<sockaddr*>(&local), &len);
                m_boundPort = ntohs(local.sin_port);

                m_event = WSACreateEvent();
                if (m_event == WSA_INVALID_EVENT || WSAEventSelect(m_sock, m_event, FD_READ) == SOCKET_ERROR)
                {
                    Log("could not create the socket event");
                    return false;
                }
                if (m_config.host)
                    Log("listening on UDP %s:%u", m_config.bindAddress, static_cast<unsigned>(m_boundPort));
                return true;
            }

            void Close()
            {
                if (m_sock != INVALID_SOCKET)
                {
                    closesocket(m_sock);
                    m_sock = INVALID_SOCKET;
                }
                if (m_event != WSA_INVALID_EVENT)
                {
                    WSACloseEvent(m_event);
                    m_event = WSA_INVALID_EVENT;
                }
                if (m_wsaStarted)
                {
                    WSACleanup();
                    m_wsaStarted = false;
                }
            }

            uint16_t BoundPort() const { return m_boundPort; }

            void Update(uint64_t) override
            {
                WSANETWORKEVENTS ignored{};
                WSAEnumNetworkEvents(m_sock, m_event, &ignored); // resets the event
            }

            bool Receive(LinkAddress& from, uint8_t* buffer, size_t capacity, size_t& size) override
            {
                for (;;)
                {
                    sockaddr_in addr{};
                    int addrLen = sizeof(addr);
                    int n = recvfrom(m_sock, reinterpret_cast<char*>(buffer), static_cast<int>(capacity), 0,
                                     reinterpret_cast<sockaddr*>(&addr), &addrLen);
                    if (n == SOCKET_ERROR)
                    {
                        int err = WSAGetLastError();
                        // WSAEMSGSIZE (not ours, too large) and WSAECONNRESET: skip that datagram.
                        if (err == WSAEMSGSIZE || err == WSAECONNRESET)
                            continue;
                        return false; // WSAEWOULDBLOCK: nothing more
                    }
                    if (addr.sin_family != AF_INET)
                        continue;
                    from = ToLink(addr);
                    size = static_cast<size_t>(n);
                    return true;
                }
            }

            void Send(const LinkAddress& to, const uint8_t* data, size_t size) override
            {
                sockaddr_in a = ToSockaddr(to);
                sendto(m_sock, reinterpret_cast<const char*>(data), static_cast<int>(size), 0,
                       reinterpret_cast<const sockaddr*>(&a), sizeof(a));
            }

            bool ResolvePeer(uint64_t now, LinkAddress& out) override
            {
                if (now < m_nextResolve)
                    return false;
                m_nextResolve = now + kResolveRetryMs;
                addrinfo hints{};
                hints.ai_family = AF_INET;
                hints.ai_socktype = SOCK_DGRAM;
                addrinfo* result = nullptr;
                char port[8];
                std::snprintf(port, sizeof(port), "%u", static_cast<unsigned>(m_config.port));
                int err = getaddrinfo(m_config.peerHost, port, &hints, &result);
                if (err != 0 || result == nullptr)
                {
                    Log("could not resolve peer=%s (error %d); retrying", m_config.peerHost, err);
                    return false;
                }
                sockaddr_in a{};
                std::memcpy(&a, result->ai_addr, sizeof(a));
                freeaddrinfo(result);
                out = ToLink(a);
                return true;
            }

            void Format(const LinkAddress& address, char* out, size_t size) const override
            {
                sockaddr_in a = ToSockaddr(address);
                char ip[INET_ADDRSTRLEN] = "?";
                inet_ntop(AF_INET, &a.sin_addr, ip, sizeof(ip));
                std::snprintf(out, size, "%s:%u", ip, static_cast<unsigned>(address.port));
            }

            void* WaitHandle() const override { return m_event; }

        private:
            Config m_config;
            LogFn m_log;
            SOCKET m_sock = INVALID_SOCKET;
            WSAEVENT m_event = WSA_INVALID_EVENT;
            bool m_wsaStarted = false;
            uint16_t m_boundPort = 0;
            uint64_t m_nextResolve = 0;

            void Log(const char* fmt, ...)
            {
                char line[512];
                va_list args;
                va_start(args, fmt);
                std::vsnprintf(line, sizeof(line), fmt, args);
                va_end(args);
                m_log(line);
            }
        };
    }

    struct Transport::Impl
    {
        struct Outgoing
        {
            uint16_t type;
            bool reliable;
            uint32_t epoch; // the connection it was sent on (as its sender saw it)
            std::vector<uint8_t> data;
        };

        Config config{};
        std::unique_ptr<IDatagramLink> link;
        ImpairmentControl impairControl;
        std::unique_ptr<ImpairedLink> impaired; // wraps link; what the endpoint uses
        std::unique_ptr<Endpoint> endpoint;
        HANDLE thread = nullptr;
        HANDLE wake = nullptr; // set by the game thread (new messages) and Stop
        std::atomic<bool> stop{false};

        // Shared with the game thread (under lock).
        CRITICAL_SECTION lock;
        std::deque<Outgoing> outbox;
        size_t outboxBytes = 0;
        Inbox inbox;
        uint32_t inboxEpoch = 0;      // the endpoint's connection count at the last Publish
        uint32_t loggedOverflow = 0;  // the connection whose inbox overflow was logged
        bool resetWanted = false;     // network thread: the inbox overflowed, end the connection
        std::string peerName;
        std::string rejectText;
        size_t inboxPeak = 0;
        size_t outboxPeak = 0;
        ImpairmentStats impairStats{};
        std::atomic<int> state{static_cast<int>(State::Off)};
        std::atomic<bool> peerLeft{false}; // Endpoint::PeerLeft, copied every tick
        std::atomic<int> assigned{static_cast<int>(Character::Billy)}; // Endpoint::AssignedCharacter, at each new connection
        std::atomic<int> guestCharacter{-1}; // host: SetGuestCharacter's character for the endpoint's next HelloReplies (-1 none)
        std::atomic<float> rtt{0.0f};
        std::atomic<uint32_t> lost{0};
        std::atomic<uint32_t> connections{0};
        std::atomic<uint16_t> boundPort{0};
        // State and connection count together, so EndFrame never pairs one connection's state with
        // another's count.
        std::atomic<uint64_t> snapshot{0};
        static uint64_t Snapshot(State s, uint32_t count) { return static_cast<uint64_t>(count) << 8 | static_cast<uint8_t>(s); }
        // Game thread only (gameFrames).
        GameView view;
        State viewState = State::Off;
        uint32_t staleSends = 0;

        Impl() { InitializeCriticalSection(&lock); }
        ~Impl() { DeleteCriticalSection(&lock); }

        void LogLine(const char* line) { enhanced::Log("%s: net: %s", config.logTag, line); }

        void Log(const char* fmt, ...)
        {
            char line[512];
            va_list args;
            va_start(args, fmt);
            std::vsnprintf(line, sizeof(line), fmt, args);
            va_end(args);
            LogLine(line);
        }

        State GetState() const { return static_cast<State>(state.load()); }

        static DWORD WINAPI ThreadMain(LPVOID param)
        {
            static_cast<Impl*>(param)->Run();
            return 0;
        }

        // Copies the endpoint's state for the game thread.
        void Publish()
        {
            Endpoint& ep = *endpoint;
            uint32_t count = ep.ConnectionCount();
            bool newConnection = count != connections.load();
            Message msg;
            EnterCriticalSection(&lock);
            // Messages queued for an earlier connection (or while not connected) are dropped.
            if (newConnection || !ep.Connected())
            {
                outbox.clear();
                outboxBytes = 0;
            }
            inboxEpoch = count;
            while (ep.Receive(msg))
            {
                uint32_t epoch = msg.epoch;
                if (inbox.Push(std::move(msg)) == InboxPush::Overflow && loggedOverflow != epoch)
                {
                    loggedOverflow = epoch;
                    resetWanted = true;
                    Log("game inbox full (%zu messages, %zu bytes): the game is not taking messages; dropping "
                        "connection #%u to resync",
                        inbox.Count(), inbox.Bytes(), static_cast<unsigned>(epoch));
                }
            }
            if (newConnection)
            {
                peerName = ep.PeerName();
                assigned.store(static_cast<int>(ep.AssignedCharacter()));
            }
            rejectText = ep.RejectText();
            inboxPeak = std::max(inboxPeak, inbox.Count());
            impairStats = impaired->Stats();
            LeaveCriticalSection(&lock);
            if (newConnection)
            {
                lost.store(0);
                rtt.store(0.0f);
                connections.store(count);
            }
            peerLeft.store(ep.PeerLeft());
            rtt.store(ep.RttMs());
            lost.store(ep.PacketsLost());
            state.store(static_cast<int>(ep.GetState()));
            snapshot.store(Snapshot(ep.GetState(), count));
        }

        // Moves the game thread's messages into the connection: only those sent on it (a message
        // the game queued for an earlier connection is about a game state the peer no longer has).
        void Flush()
        {
            std::deque<Outgoing> pending;
            EnterCriticalSection(&lock);
            pending.swap(outbox);
            outboxBytes = 0;
            bool reset = resetWanted;
            resetWanted = false;
            LeaveCriticalSection(&lock);
            if (reset)
                endpoint->Reset("the game inbox overflowed", NowMs());
            if (!endpoint->Connected())
                return;
            for (auto& o : pending)
                if (o.epoch != endpoint->ConnectionCount())
                    continue;
                else if (!endpoint->Queue(o.type, o.reliable, o.data.data(), o.data.size()))
                    Log("send queue full: dropped a %s message of type 0x%X (%zu bytes)",
                        o.reliable ? "reliable" : "unreliable", static_cast<unsigned>(o.type), o.data.size());
        }

        void Run()
        {
            HANDLE events[2] = {wake, static_cast<HANDLE>(link->WaitHandle())};
            DWORD count = events[1] != nullptr ? 2 : 1;
            while (!stop.load())
            {
                WaitForMultipleObjects(count, events, FALSE, kTickMs);
                Flush();
                if (int c = guestCharacter.exchange(-1); c >= 0)
                    endpoint->SetGuestCharacter(static_cast<Character>(c));
                endpoint->Poll(NowMs());
                Publish();
            }
            endpoint->Close();
            impaired->FlushAll();
        }

        // The state the game thread works with: the view adopted at the last EndFrame
        // (gameFrames), else the latest.
        State CallerState() const { return config.gameFrames ? viewState : GetState(); }
        uint32_t CallerConnection() const { return config.gameFrames ? view.Epoch() : connections.load(); }

        bool Queue(uint16_t type, bool reliable, const void* data, size_t size)
        {
            if (type < kFirstGameMessage || CallerState() != State::Connected)
                return false;
            if (size > (reliable ? kMaxReliableSize : kMaxUnreliableSize) || (size != 0 && data == nullptr))
                return false;
            auto p = static_cast<const uint8_t*>(data);
            EnterCriticalSection(&lock);
            bool ok = outboxBytes + size <= kMaxOutboxBytes && outbox.size() < kMaxOutboxMessages;
            if (ok)
            {
                outbox.push_back(Outgoing{type, reliable, CallerConnection(), std::vector<uint8_t>(p, p + size)});
                outboxBytes += size;
                outboxPeak = std::max(outboxPeak, outbox.size());
            }
            LeaveCriticalSection(&lock);
            if (ok)
                SetEvent(wake);
            return ok;
        }
    };

    Transport::Transport() : m_impl(std::make_unique<Impl>()) {}

    Transport::~Transport()
    {
        Stop();
    }

    bool Transport::Start(const Config& config)
    {
        Stop();
        Impl& m = *m_impl;
        m.config = config;
        m.config.peerHost[sizeof(m.config.peerHost) - 1] = '\0';
        m.config.playerName[sizeof(m.config.playerName) - 1] = '\0';
        m.config.logTag[sizeof(m.config.logTag) - 1] = '\0';
        m.config.bindAddress[sizeof(m.config.bindAddress) - 1] = '\0';
        m.inbox.Clear();
        m.inboxEpoch = 0;
        m.loggedOverflow = 0;
        m.resetWanted = false;
        m.view = GameView{};
        m.viewState = State::Off;
        m.outbox.clear();
        m.outboxBytes = 0;
        m.peerName.clear();
        m.rejectText.clear();
        m.inboxPeak = 0;
        m.outboxPeak = 0;
        m.impairStats = ImpairmentStats{};
        m.connections.store(0);
        m.peerLeft.store(false);
        m.rtt.store(0.0f);
        m.lost.store(0);
        m.boundPort.store(0);

        Endpoint::LogFn log = [&m](const char* line) { m.LogLine(line); };
        if (config.link == LinkKind::Steam)
        {
            m.link = CreateSteamLink(m.config, log);
            if (!m.link)
            {
                Stop();
                return false;
            }
        }
        else
        {
            auto udp = std::make_unique<UdpLink>(m.config, log);
            if (!udp->Open())
            {
                udp.reset();
                Stop();
                return false;
            }
            m.boundPort.store(udp->BoundPort());
            m.link = std::move(udp);
        }

        m.impairControl.Set(config.impair);
        m.impaired = std::make_unique<ImpairedLink>(*m.link, m.impairControl, NewSession());
        if (config.impair.Active())
        {
            char text[64];
            FormatImpairment(config.impair, text, sizeof(text));
            m.Log("DEBUG: simulating a bad network on what this game sends: %s", text);
        }

        EndpointConfig ec;
        ec.host = config.host;
        ec.timeoutMs = config.timeoutMs;
        JoinText(ec.hello.exeBuild, sizeof(ec.hello.exeBuild), config.exeBuild);
        JoinText(ec.hello.loaderVersion, sizeof(ec.hello.loaderVersion), config.loaderVersion);
        JoinText(ec.hello.playerName, sizeof(ec.hello.playerName), m.config.playerName);
        ec.hello.modsHash = config.modsHash;
        ec.hideNames = config.hideNames;
        ec.guestCharacter = config.guestCharacter;
        m.endpoint = std::make_unique<Endpoint>(*m.impaired, ec, log, &NewSession);

        m.wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (m.wake == nullptr)
        {
            m.Log("could not create the wake event");
            Stop();
            return false;
        }
        // The first state is set here, not on the thread, so it is right as soon as Start returns.
        m.endpoint->Start(NowMs());
        m.state.store(static_cast<int>(m.endpoint->GetState()));
        m.viewState = m.endpoint->GetState();
        m.snapshot.store(Impl::Snapshot(m.viewState, 0));
        m.stop.store(false);
        m.thread = CreateThread(nullptr, 0, &Impl::ThreadMain, &m, 0, nullptr);
        if (m.thread == nullptr)
        {
            m.Log("could not start the network thread");
            Stop();
            return false;
        }
        return true;
    }

    void Transport::Stop()
    {
        Impl& m = *m_impl;
        if (m.thread != nullptr)
        {
            m.stop.store(true);
            SetEvent(m.wake);
            WaitForSingleObject(m.thread, INFINITE);
            CloseHandle(m.thread);
            m.thread = nullptr;
        }
        if (m.wake != nullptr)
            CloseHandle(m.wake);
        m.wake = nullptr;
        m.endpoint.reset();
        m.impaired.reset();
        m.link.reset();
        m.state.store(static_cast<int>(State::Off));
        m.snapshot.store(Impl::Snapshot(State::Off, m.connections.load()));
    }

    State Transport::GetState() const
    {
        return m_impl->CallerState();
    }

    bool Transport::SendReliable(uint16_t type, const void* data, size_t size)
    {
        return m_impl->Queue(type, true, data, size);
    }

    bool Transport::SendUnreliable(uint16_t type, const void* data, size_t size)
    {
        return m_impl->Queue(type, false, data, size);
    }

    bool Transport::Receive(uint16_t& type, std::vector<uint8_t>& payload)
    {
        Impl& m = *m_impl;
        if (m.config.gameFrames && !m.view.CanReceive())
            return false;
        Message msg;
        EnterCriticalSection(&m.lock);
        bool have = m.inbox.Pop(m.config.gameFrames ? m.view.Epoch() : m.inboxEpoch, msg);
        LeaveCriticalSection(&m.lock);
        if (have)
        {
            type = msg.type;
            payload = std::move(msg.payload);
        }
        return have;
    }

    void Transport::ResetConnection(const char* why)
    {
        Impl& m = *m_impl;
        m.Log("resetting the connection: %s", why);
        EnterCriticalSection(&m.lock);
        m.resetWanted = true;
        LeaveCriticalSection(&m.lock);
        if (m.wake != nullptr)
            SetEvent(m.wake);
    }

    void Transport::EndFrame()
    {
        Impl& m = *m_impl;
        uint64_t snap = m.snapshot.load();
        auto state = static_cast<State>(snap & 0xFF);
        auto count = static_cast<uint32_t>(snap >> 8);
        m.view.EndFrame(state == State::Connected, count);
        m.viewState = state;
    }

    float Transport::RttMs() const
    {
        return m_impl->rtt.load();
    }

    uint32_t Transport::PacketsLost() const
    {
        return m_impl->lost.load();
    }

    uint32_t Transport::ConnectionCount() const
    {
        return m_impl->CallerConnection();
    }

    std::string Transport::PeerName() const
    {
        EnterCriticalSection(&m_impl->lock);
        std::string s = m_impl->peerName;
        LeaveCriticalSection(&m_impl->lock);
        return s;
    }

    std::string Transport::RejectText() const
    {
        EnterCriticalSection(&m_impl->lock);
        std::string s = m_impl->rejectText;
        LeaveCriticalSection(&m_impl->lock);
        return s;
    }

    bool Transport::PeerLeft() const
    {
        return m_impl->peerLeft.load();
    }

    Character Transport::AssignedCharacter() const
    {
        return static_cast<Character>(m_impl->assigned.load());
    }

    void Transport::SetGuestCharacter(Character c)
    {
        m_impl->guestCharacter.store(static_cast<int>(c));
    }

    uint16_t Transport::BoundPort() const
    {
        return m_impl->boundPort.load();
    }

    void Transport::SetImpairment(const Impairment& s)
    {
        Impl& m = *m_impl;
        Impairment old = m.impairControl.Get();
        m.impairControl.Set(s);
        if (!(old == s))
        {
            char text[64];
            FormatImpairment(m.impairControl.Get(), text, sizeof(text));
            m.Log("DEBUG: simulated network now %s", text[0] != '\0' ? text : "off");
        }
    }

    Impairment Transport::GetImpairment() const
    {
        return m_impl->impairControl.Get();
    }

    void Transport::Blackhole(uint32_t ms)
    {
        Impl& m = *m_impl;
        if (ms != 0)
            m.Log("DEBUG: cutting the link both ways for %u ms", static_cast<unsigned>(ms));
        else
            m.Log("DEBUG: link cut ended");
        m.impairControl.Blackhole(ms);
        if (m.wake != nullptr)
            SetEvent(m.wake);
    }

    TransportStats Transport::GetStats() const
    {
        Impl& m = *m_impl;
        TransportStats t;
        EnterCriticalSection(&m.lock);
        t.inboxCount = m.inbox.Count();
        t.inboxPeak = m.inboxPeak;
        t.outboxCount = m.outbox.size();
        t.outboxPeak = m.outboxPeak;
        t.inbox = m.inbox.Stats();
        t.impair = m.impairStats;
        LeaveCriticalSection(&m.lock);
        return t;
    }

    // ---- The game's instance ------------------------------------------------------------------

    namespace
    {
        // Never destroyed: its destructor would stop the thread and call WSACleanup from DllMain at
        // process exit, which Windows does not allow.
        Transport& Game()
        {
            static Transport* s_transport = new Transport();
            return *s_transport;
        }
    }

    bool Start(const Config& config) { return Game().Start(config); }
    void Stop() { Game().Stop(); }
    State GetState() { return Game().GetState(); }
    const char* StateText() { return Game().StateText(); }
    bool SendReliable(uint16_t type, const void* data, size_t size) { return Game().SendReliable(type, data, size); }
    bool SendUnreliable(uint16_t type, const void* data, size_t size) { return Game().SendUnreliable(type, data, size); }
    bool Receive(uint16_t& type, std::vector<uint8_t>& payload) { return Game().Receive(type, payload); }
    void EndFrame() { Game().EndFrame(); }
    void ResetConnection(const char* why) { Game().ResetConnection(why); }
    float RttMs() { return Game().RttMs(); }
    uint32_t PacketsLost() { return Game().PacketsLost(); }
    uint32_t ConnectionCount() { return Game().ConnectionCount(); }
    std::string PeerName() { return Game().PeerName(); }
    bool PeerLeft() { return Game().PeerLeft(); }
    Character AssignedCharacter() { return Game().AssignedCharacter(); }
    void SetImpairment(const Impairment& s) { Game().SetImpairment(s); }
    Impairment GetImpairment() { return Game().GetImpairment(); }
    void Blackhole(uint32_t ms) { Game().Blackhole(ms); }
    void SetGuestCharacter(Character c) { Game().SetGuestCharacter(c); }
    TransportStats GetStats() { return Game().GetStats(); }
}
