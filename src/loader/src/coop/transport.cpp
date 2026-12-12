// Co-op UDP transport (see transport.h). Winsock must come before windows.h (log.h includes it).
#include <winsock2.h>
#include <ws2tcpip.h>

#include "transport.h"

#include "../log.h"
#include "reliable.h"

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>

#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif

namespace biorand::coop::net
{
    namespace
    {
        constexpr uint64_t kHelloIntervalMs = 250;
        constexpr uint64_t kWaitingLogMs = 5000;
        constexpr uint64_t kLingerMs = 2000;
        constexpr uint64_t kResolveRetryMs = 5000;
        // A Hello from the current guest's IP replaces its connection only when that connection has
        // been silent this long (the guest's game restarted); an active one means a second guest.
        constexpr uint64_t kReplaceSilentMs = 1500;
        constexpr DWORD kTickMs = 5;
        constexpr size_t kMaxOutboxBytes = 16 * 1024 * 1024;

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

        void FormatAddress(const sockaddr_in& a, char (&out)[32])
        {
            char ip[INET_ADDRSTRLEN] = "?";
            inet_ntop(AF_INET, &a.sin_addr, ip, sizeof(ip));
            std::snprintf(out, sizeof(out), "%s:%u", ip, static_cast<unsigned>(ntohs(a.sin_port)));
        }

        bool SameAddress(const sockaddr_in& a, const sockaddr_in& b)
        {
            return a.sin_addr.s_addr == b.sin_addr.s_addr && a.sin_port == b.sin_port;
        }

        void CopyText(char* out, size_t size, const char* text)
        {
            JoinText(out, size, text);
        }
    }

    const char* StateName(State s)
    {
        switch (s)
        {
        case State::Off: return "off";
        case State::Listening: return "listening";
        case State::Connecting: return "connecting";
        case State::Connected: return "connected";
        case State::Rejected: return "rejected";
        case State::TimedOut: return "timed out";
        case State::Disconnected: return "disconnected";
        }
        return "?";
    }

    struct Transport::Impl
    {
        struct Outgoing
        {
            uint16_t type;
            bool reliable;
            std::vector<uint8_t> data;
        };

        Config config{};
        Hello localHello{};
        SOCKET sock = INVALID_SOCKET;
        bool wsaStarted = false;
        HANDLE thread = nullptr;
        HANDLE wake = nullptr;     // set by the game thread (new messages) and Stop
        HANDLE sockEvent = nullptr; // socket readable
        std::atomic<bool> stop{false};

        // Shared with the game thread (under lock).
        CRITICAL_SECTION lock;
        std::deque<Outgoing> outbox;
        size_t outboxBytes = 0;
        std::deque<Message> inbox;
        std::string peerName;
        std::string rejectText;
        std::atomic<int> state{static_cast<int>(State::Off)};
        std::atomic<float> rtt{0.0f};
        std::atomic<uint32_t> lost{0};
        std::atomic<uint32_t> connections{0};
        std::atomic<uint16_t> boundPort{0};

        // Network thread only.
        std::unique_ptr<Connection> conn;
        sockaddr_in peer{};
        bool havePeer = false;
        uint32_t session = 0;          // guest: the session of the current attempt
        uint64_t nextHello = 0;
        uint64_t nextWaitingLog = 0;
        uint64_t nextResolve = 0;
        uint64_t lingerUntil = 0;
        uint32_t lastRejectedSession = 0; // host: log each refused attempt once

        Impl() { InitializeCriticalSection(&lock); }
        ~Impl() { DeleteCriticalSection(&lock); }

        void Log(const char* fmt, ...)
        {
            char line[512];
            va_list args;
            va_start(args, fmt);
            std::vsnprintf(line, sizeof(line), fmt, args);
            va_end(args);
            biorand::Log("%s: net: %s", config.logTag, line);
        }

        State GetState() const { return static_cast<State>(state.load()); }
        void SetState(State s) { state.store(static_cast<int>(s)); }

        static DWORD WINAPI ThreadMain(LPVOID param)
        {
            static_cast<Impl*>(param)->Run();
            return 0;
        }

        void SendTo(const sockaddr_in& to, const uint8_t* data, size_t size)
        {
            sendto(sock, reinterpret_cast<const char*>(data), static_cast<int>(size), 0,
                   reinterpret_cast<const sockaddr*>(&to), sizeof(to));
        }

        void SendControl(const sockaddr_in& to, PacketKind kind, uint32_t sessionId, const Hello* hello,
                         const HelloReply* reply)
        {
            uint8_t buf[kMaxPacketSize];
            Writer w(buf, sizeof(buf));
            PacketHeader h;
            h.kind = kind;
            h.session = sessionId;
            WriteHeader(w, h);
            if (hello != nullptr)
                WriteHello(w, *hello);
            if (reply != nullptr)
                WriteHelloReply(w, *reply);
            if (w.Ok())
                SendTo(to, buf, w.Size());
        }

        bool ResolvePeer(uint64_t now)
        {
            if (havePeer)
                return true;
            if (now < nextResolve)
                return false;
            nextResolve = now + kResolveRetryMs;
            addrinfo hints{};
            hints.ai_family = AF_INET;
            hints.ai_socktype = SOCK_DGRAM;
            addrinfo* result = nullptr;
            char port[8];
            std::snprintf(port, sizeof(port), "%u", static_cast<unsigned>(config.port));
            int err = getaddrinfo(config.peerHost, port, &hints, &result);
            if (err != 0 || result == nullptr)
            {
                Log("could not resolve peer=%s (error %d); retrying", config.peerHost, err);
                return false;
            }
            std::memcpy(&peer, result->ai_addr, sizeof(peer));
            freeaddrinfo(result);
            havePeer = true;
            char addr[32];
            FormatAddress(peer, addr);
            Log("connecting to %s (%s)", config.peerHost, addr);
            return true;
        }

        void Connected(uint32_t sessionId, const sockaddr_in& from, const char* name, uint64_t now)
        {
            ConnectionConfig cc;
            cc.timeoutMs = config.timeoutMs;
            conn = std::make_unique<Connection>(sessionId, now, cc);
            peer = from;
            EnterCriticalSection(&lock);
            peerName = name;
            outbox.clear();
            outboxBytes = 0;
            LeaveCriticalSection(&lock);
            lost.store(0);
            rtt.store(0.0f);
            connections++;
            SetState(State::Connected);
            char addr[32];
            FormatAddress(from, addr);
            Log("connected to %s at %s (session %08X, connection #%u)", name, addr, sessionId,
                static_cast<unsigned>(connections.load()));
        }

        void Dropped(State why, uint64_t now)
        {
            conn.reset();
            SetState(why);
            lingerUntil = now + kLingerMs;
            EnterCriticalSection(&lock);
            outbox.clear();
            outboxBytes = 0;
            LeaveCriticalSection(&lock);
        }

        void OnHello(const PacketHeader& h, Reader& r, const sockaddr_in& from, uint64_t now)
        {
            char addr[32];
            FormatAddress(from, addr);
            if (!config.host)
            {
                // Two guests pointed at each other: tell the other one.
                HelloReply reply;
                reply.reason = RejectReason::RoleConflict;
                CopyText(reply.reasonText, sizeof(reply.reasonText), "both players are set to role=guest");
                SendControl(from, PacketKind::HelloReply, h.session, nullptr, &reply);
                return;
            }
            if (h.session == 0)
                return;
            // A repeated Hello of the current guest (our reply was lost): answer it again.
            if (conn && conn->Session() == h.session && SameAddress(from, peer))
            {
                Hello same = localHello;
                same.role = Role::Guest;
                HelloReply reply = EvaluateHello(localHello, same, false);
                SendControl(from, PacketKind::HelloReply, h.session, nullptr, &reply);
                return;
            }
            Hello remote;
            HelloReply reply;
            if (h.protocol != kProtocolVersion)
            {
                remote.protocolVersion = h.protocol;
                reply = EvaluateHello(localHello, remote, false);
            }
            else if (!ReadHello(r, remote))
            {
                reply.reason = RejectReason::Malformed;
                CopyText(reply.reasonText, sizeof(reply.reasonText), "malformed Hello");
            }
            else
            {
                // A new attempt from the same IP whose old connection went quiet is the same player
                // reconnecting before the old connection timed out: it replaces the old one.
                bool other = conn && (from.sin_addr.s_addr != peer.sin_addr.s_addr ||
                                      now - conn->LastReceiveMs() < kReplaceSilentMs);
                reply = EvaluateHello(localHello, remote, other);
            }
            SendControl(from, PacketKind::HelloReply, h.session, nullptr, &reply);
            if (!reply.accepted)
            {
                if (lastRejectedSession != h.session)
                {
                    lastRejectedSession = h.session;
                    Log("refused guest \"%s\" at %s: %s (%s)", remote.playerName, addr, reply.reasonText,
                        RejectReasonName(reply.reason));
                }
                return;
            }
            if (conn)
                Log("guest at %s connected again; dropping the old connection", addr);
            Connected(h.session, from, remote.playerName, now);
        }

        void OnHelloReply(const PacketHeader& h, Reader& r, const sockaddr_in& from, uint64_t now)
        {
            if (config.host || GetState() != State::Connecting || h.session != session || !havePeer ||
                !SameAddress(from, peer))
                return;
            HelloReply reply;
            if (h.protocol != kProtocolVersion)
            {
                char text[96];
                std::snprintf(text, sizeof(text), "different co-op protocol version (host %u, us %u; update BioRand)",
                              static_cast<unsigned>(h.protocol), static_cast<unsigned>(kProtocolVersion));
                CopyText(reply.reasonText, sizeof(reply.reasonText), text);
                reply.reason = RejectReason::ProtocolVersion;
            }
            else if (!ReadHelloReply(r, reply))
            {
                return;
            }
            if (reply.accepted)
            {
                Connected(session, from, reply.hostName, now);
                return;
            }
            EnterCriticalSection(&lock);
            rejectText = reply.reasonText;
            LeaveCriticalSection(&lock);
            SetState(State::Rejected);
            Log("the host refused us: %s (%s)", reply.reasonText, RejectReasonName(reply.reason));
        }

        void OnDatagram(const uint8_t* data, size_t size, const sockaddr_in& from, uint64_t now)
        {
            Reader r(data, size);
            PacketHeader h;
            if (!ReadHeader(r, h))
                return;
            switch (h.kind)
            {
            case PacketKind::Hello:
                OnHello(h, r, from, now);
                break;
            case PacketKind::HelloReply:
                OnHelloReply(h, r, from, now);
                break;
            case PacketKind::Data:
                if (conn && h.session == conn->Session() && SameAddress(from, peer))
                {
                    conn->OnPacket(data, size, now);
                    Message msg;
                    EnterCriticalSection(&lock);
                    while (conn->Receive(msg))
                        inbox.push_back(std::move(msg));
                    LeaveCriticalSection(&lock);
                }
                break;
            case PacketKind::Disconnect:
                if (conn && h.session == conn->Session() && SameAddress(from, peer))
                {
                    Log("the other player disconnected");
                    Dropped(State::Disconnected, now);
                }
                break;
            }
        }

        void ReceiveAll(uint64_t now)
        {
            uint8_t buf[2048];
            for (;;)
            {
                sockaddr_in from{};
                int fromLen = sizeof(from);
                int n = recvfrom(sock, reinterpret_cast<char*>(buf), sizeof(buf), 0, reinterpret_cast<sockaddr*>(&from),
                                 &fromLen);
                if (n == SOCKET_ERROR)
                {
                    int err = WSAGetLastError();
                    if (err == WSAEWOULDBLOCK)
                        return;
                    // WSAEMSGSIZE (not ours, too large) and others: skip that datagram.
                    if (err != WSAEMSGSIZE && err != WSAECONNRESET)
                        return;
                    continue;
                }
                if (from.sin_family == AF_INET)
                    OnDatagram(buf, static_cast<size_t>(n), from, now);
            }
        }

        void Tick(uint64_t now)
        {
            State s = GetState();
            if ((s == State::TimedOut || s == State::Disconnected) && now >= lingerUntil)
            {
                if (config.host)
                {
                    SetState(State::Listening);
                    Log("listening for a guest again");
                }
                else
                {
                    StartConnecting(now);
                }
                s = GetState();
            }

            if (s == State::Connecting && ResolvePeer(now) && now >= nextHello)
            {
                nextHello = now + kHelloIntervalMs;
                SendControl(peer, PacketKind::Hello, session, &localHello, nullptr);
                if (now >= nextWaitingLog)
                {
                    if (nextWaitingLog != 0)
                        Log("still waiting for the host at %s:%u", config.peerHost, static_cast<unsigned>(config.port));
                    nextWaitingLog = now + kWaitingLogMs;
                }
            }

            if (!conn)
                return;

            std::deque<Outgoing> pending;
            EnterCriticalSection(&lock);
            pending.swap(outbox);
            outboxBytes = 0;
            LeaveCriticalSection(&lock);
            for (auto& o : pending)
            {
                bool ok = o.reliable ? conn->QueueReliable(o.type, o.data.data(), o.data.size())
                                     : conn->QueueUnreliable(o.type, o.data.data(), o.data.size());
                if (!ok)
                    Log("send queue full: dropped a %s message of type 0x%X (%zu bytes)",
                        o.reliable ? "reliable" : "unreliable", static_cast<unsigned>(o.type), o.data.size());
            }

            if (conn->Failed())
            {
                Log("protocol error from the other player (%s); disconnecting", conn->FailReason());
                SendControl(peer, PacketKind::Disconnect, conn->Session(), nullptr, nullptr);
                Dropped(State::Disconnected, now);
                return;
            }
            if (conn->TimedOut(now))
            {
                Log("connection timed out (nothing received for %u ms)", static_cast<unsigned>(config.timeoutMs));
                Dropped(State::TimedOut, now);
                return;
            }
            std::vector<std::vector<uint8_t>> packets;
            conn->Update(now, packets);
            for (const auto& p : packets)
                SendTo(peer, p.data(), p.size());
            rtt.store(conn->RttMs());
            lost.store(conn->Stats().packetsLost);
        }

        void StartConnecting(uint64_t now)
        {
            session = NewSession();
            nextHello = now;
            nextWaitingLog = 0;
            SetState(State::Connecting);
        }

        void Run()
        {
            uint64_t now = 0;
            HANDLE events[2] = {wake, sockEvent};
            while (!stop.load())
            {
                WaitForMultipleObjects(2, events, FALSE, kTickMs);
                WSANETWORKEVENTS ignored{};
                WSAEnumNetworkEvents(sock, sockEvent, &ignored); // resets sockEvent
                now = NowMs();
                ReceiveAll(now);
                Tick(now);
            }
            if (conn)
            {
                // Said three times: a lost Disconnect only costs the other side a timeout.
                for (int i = 0; i < 3; i++)
                    SendControl(peer, PacketKind::Disconnect, conn->Session(), nullptr, nullptr);
                Log("disconnected");
                conn.reset();
            }
        }

        bool Queue(uint16_t type, bool reliable, const void* data, size_t size)
        {
            if (type < kFirstGameMessage || GetState() != State::Connected)
                return false;
            if (size > (reliable ? kMaxReliableSize : kMaxUnreliableSize) || (size != 0 && data == nullptr))
                return false;
            auto p = static_cast<const uint8_t*>(data);
            EnterCriticalSection(&lock);
            bool ok = outboxBytes + size <= kMaxOutboxBytes;
            if (ok)
            {
                outbox.push_back(Outgoing{type, reliable, std::vector<uint8_t>(p, p + size)});
                outboxBytes += size;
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
        m.localHello = Hello{};
        m.localHello.role = config.host ? Role::Host : Role::Guest;
        CopyText(m.localHello.exeBuild, sizeof(m.localHello.exeBuild), config.exeBuild);
        CopyText(m.localHello.loaderVersion, sizeof(m.localHello.loaderVersion), config.loaderVersion);
        CopyText(m.localHello.playerName, sizeof(m.localHello.playerName), m.config.playerName);
        m.localHello.modsHash = config.modsHash;
        m.conn.reset();
        m.havePeer = false;
        m.nextResolve = 0;
        m.lastRejectedSession = 0;
        m.inbox.clear();
        m.outbox.clear();
        m.outboxBytes = 0;
        m.peerName.clear();
        m.rejectText.clear();

        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
        {
            m.Log("WSAStartup failed");
            return false;
        }
        m.wsaStarted = true;
        m.sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (m.sock == INVALID_SOCKET)
        {
            m.Log("socket failed (%d)", WSAGetLastError());
            Stop();
            return false;
        }
        // Without this, an ICMP "port unreachable" (the host isn't up yet) makes the next recvfrom
        // fail with WSAECONNRESET.
        BOOL off = FALSE;
        DWORD bytes = 0;
        WSAIoctl(m.sock, SIO_UDP_CONNRESET, &off, sizeof(off), nullptr, 0, &bytes, nullptr, nullptr);
        int bufSize = 1 << 20;
        setsockopt(m.sock, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&bufSize), sizeof(bufSize));
        setsockopt(m.sock, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&bufSize), sizeof(bufSize));

        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_port = htons(config.host ? config.port : config.localPort);
        if (inet_pton(AF_INET, m.config.bindAddress, &local.sin_addr) != 1)
        {
            m.Log("bind=%s is not an IPv4 address", m.config.bindAddress);
            Stop();
            return false;
        }
        if (bind(m.sock, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) == SOCKET_ERROR)
        {
            m.Log("could not bind UDP %s:%u (%d); is another game using it?", m.config.bindAddress,
                  static_cast<unsigned>(ntohs(local.sin_port)), WSAGetLastError());
            Stop();
            return false;
        }
        int len = sizeof(local);
        getsockname(m.sock, reinterpret_cast<sockaddr*>(&local), &len);
        m.boundPort.store(ntohs(local.sin_port));

        m.wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        m.sockEvent = WSACreateEvent();
        if (m.wake == nullptr || m.sockEvent == WSA_INVALID_EVENT ||
            WSAEventSelect(m.sock, m.sockEvent, FD_READ) == SOCKET_ERROR)
        {
            m.Log("could not create the socket events");
            Stop();
            return false;
        }
        // The first state is set here, not on the thread, so it is right as soon as Start returns.
        if (config.host)
        {
            m.SetState(State::Listening);
            m.Log("listening on UDP %s:%u", m.config.bindAddress, static_cast<unsigned>(m.boundPort.load()));
        }
        else
        {
            m.StartConnecting(NowMs());
        }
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
        if (m.sock != INVALID_SOCKET)
        {
            closesocket(m.sock);
            m.sock = INVALID_SOCKET;
        }
        if (m.sockEvent != nullptr && m.sockEvent != WSA_INVALID_EVENT)
            WSACloseEvent(m.sockEvent);
        m.sockEvent = nullptr;
        if (m.wake != nullptr)
            CloseHandle(m.wake);
        m.wake = nullptr;
        if (m.wsaStarted)
        {
            WSACleanup();
            m.wsaStarted = false;
        }
        m.conn.reset();
        m.SetState(State::Off);
    }

    State Transport::GetState() const
    {
        return m_impl->GetState();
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
        EnterCriticalSection(&m.lock);
        bool have = !m.inbox.empty();
        if (have)
        {
            type = m.inbox.front().type;
            payload = std::move(m.inbox.front().payload);
            m.inbox.pop_front();
        }
        LeaveCriticalSection(&m.lock);
        return have;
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
        return m_impl->connections.load();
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

    uint16_t Transport::BoundPort() const
    {
        return m_impl->boundPort.load();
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
    float RttMs() { return Game().RttMs(); }
    uint32_t PacketsLost() { return Game().PacketsLost(); }
    uint32_t ConnectionCount() { return Game().ConnectionCount(); }
}
