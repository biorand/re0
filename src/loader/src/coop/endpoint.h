#pragma once

// One side of a co-op connection over any datagram link (link.h): the handshake (Hello /
// HelloReply / Disconnect), timeouts and reconnects, and the channels of reliable.h. No threads,
// clocks, sockets or Windows: the owner calls Poll with the time from one thread, and the tests run
// a host and a guest over an in-memory link (coop_link_test).
//
// The host listens; the guest sends Hello every 250 ms until the host answers. The host refuses a
// guest with another protocol version, exe build, loader version or mods hash (both sides log
// why), or when it already has a guest. After a timeout or disconnect the state shows it for two
// seconds, then the host listens again and the guest tries to reconnect (a new connection:
// ConnectionCount goes up, so the game knows to resync).

#include "link.h"
#include "net_format.h"
#include "reliable.h"

#include <cstdarg>
#include <cstdio>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <utility>

namespace biorand::coop::net
{
    enum class State
    {
        Off,
        Listening,
        Connecting,
        Connected,
        Rejected,
        TimedOut,
        Disconnected,
    };

    inline const char* StateName(State s)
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

    struct EndpointConfig
    {
        bool host = true;
        uint32_t timeoutMs = 10000;
        // Our protocol version, exe build, loader version, mods hash and name (role is set from host).
        Hello hello{};
    };

    class Endpoint
    {
    public:
        static constexpr uint64_t kHelloIntervalMs = 250;
        static constexpr uint64_t kWaitingLogMs = 5000;
        static constexpr uint64_t kLingerMs = 2000;
        // A Hello from the current guest's host (IP / SteamID) replaces its connection only when
        // that connection has been silent this long (the guest's game restarted); an active one
        // means a second guest.
        static constexpr uint64_t kReplaceSilentMs = 1500;

        using LogFn = std::function<void(const char* line)>;
        // A random, non-zero session id for each connection attempt.
        using SessionFn = std::function<uint32_t()>;

        Endpoint(IDatagramLink& link, const EndpointConfig& config, LogFn log, SessionFn newSession)
            : m_link(link), m_config(config), m_log(std::move(log)), m_newSession(std::move(newSession))
        {
            m_config.hello.role = config.host ? Role::Host : Role::Guest;
        }

        // Host: listening; guest: connecting.
        void Start(uint64_t now)
        {
            m_conn.reset();
            m_inbox.clear();
            m_peerName.clear();
            m_rejectText.clear();
            m_havePeer = false;
            m_lastRejectedSession = 0;
            if (m_config.host)
                m_state = State::Listening;
            else
                StartConnecting(now);
        }

        // Receives everything the link has, then sends what is due (Hello, Data, keepalives).
        void Poll(uint64_t now)
        {
            m_link.Update(now);
            uint8_t buf[2048];
            LinkAddress from;
            size_t size = 0;
            while (m_link.Receive(from, buf, sizeof(buf), size))
                OnDatagram(buf, size, from, now);
            Tick(now);
        }

        // Tells the peer we are leaving (three times: a lost Disconnect only costs it a timeout).
        void Close()
        {
            if (m_conn)
            {
                for (int i = 0; i < 3; i++)
                    SendControl(m_peer, PacketKind::Disconnect, m_conn->Session(), nullptr, nullptr);
                m_link.OnDisconnected(m_peer);
                Log("disconnected");
                m_conn.reset();
            }
            m_state = State::Off;
        }

        // Queues a message on the current connection (sent by the next Poll). False when not
        // connected or the connection refuses it (too large, queue full).
        bool Queue(uint16_t type, bool reliable, const void* data, size_t size)
        {
            if (!m_conn)
                return false;
            return reliable ? m_conn->QueueReliable(type, data, size) : m_conn->QueueUnreliable(type, data, size);
        }

        bool Receive(Message& out)
        {
            if (m_inbox.empty())
                return false;
            out = std::move(m_inbox.front());
            m_inbox.pop_front();
            return true;
        }

        State GetState() const { return m_state; }
        bool Connected() const { return m_conn != nullptr; }
        float RttMs() const { return m_conn ? m_conn->RttMs() : 0.0f; }
        uint32_t PacketsLost() const { return m_conn ? m_conn->Stats().packetsLost : 0; }
        uint32_t ConnectionCount() const { return m_connections; }
        const std::string& PeerName() const { return m_peerName; }
        const std::string& RejectText() const { return m_rejectText; }
        const LinkAddress& Peer() const { return m_peer; }

    private:
        IDatagramLink& m_link;
        EndpointConfig m_config;
        LogFn m_log;
        SessionFn m_newSession;

        State m_state = State::Off;
        std::unique_ptr<Connection> m_conn;
        std::deque<Message> m_inbox;
        std::string m_peerName;
        std::string m_rejectText;
        uint32_t m_connections = 0;
        LinkAddress m_peer{};
        bool m_havePeer = false;           // guest: m_peer is the host's resolved address
        uint32_t m_session = 0;            // guest: the session of the current attempt
        uint64_t m_nextHello = 0;
        uint64_t m_nextWaitingLog = 0;
        uint64_t m_lingerUntil = 0;
        uint32_t m_lastRejectedSession = 0; // host: log each refused attempt once

        void Log(const char* fmt, ...)
        {
            if (!m_log)
                return;
            char line[512];
            va_list args;
            va_start(args, fmt);
            std::vsnprintf(line, sizeof(line), fmt, args);
            va_end(args);
            m_log(line);
        }

        struct AddressText
        {
            char text[96];
        };
        AddressText Format(const LinkAddress& a) const
        {
            AddressText t{};
            m_link.Format(a, t.text, sizeof(t.text));
            return t;
        }

        void SendControl(const LinkAddress& to, PacketKind kind, uint32_t sessionId, const Hello* hello,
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
                m_link.Send(to, buf, w.Size());
        }

        void StartConnecting(uint64_t now)
        {
            uint32_t s = m_newSession ? m_newSession() : 1;
            m_session = s != 0 ? s : 1;
            m_nextHello = now;
            m_nextWaitingLog = 0;
            m_state = State::Connecting;
        }

        void OnConnected(uint32_t sessionId, const LinkAddress& from, const char* name, uint64_t now)
        {
            ConnectionConfig cc;
            cc.timeoutMs = m_config.timeoutMs;
            m_conn = std::make_unique<Connection>(sessionId, now, cc);
            m_peer = from;
            m_peerName = name;
            m_connections++;
            m_state = State::Connected;
            m_link.OnConnected(from);
            Log("connected to %s at %s (session %08X, connection #%u)", name, Format(from).text, sessionId,
                static_cast<unsigned>(m_connections));
        }

        void Dropped(State why, uint64_t now)
        {
            m_link.OnDisconnected(m_peer);
            m_conn.reset();
            m_state = why;
            m_lingerUntil = now + kLingerMs;
        }

        void OnHello(const PacketHeader& h, Reader& r, const LinkAddress& from, uint64_t now)
        {
            if (!m_config.host)
            {
                // Two guests pointed at each other: tell the other one.
                HelloReply reply;
                reply.reason = RejectReason::RoleConflict;
                JoinText(reply.reasonText, sizeof(reply.reasonText), "both players are set to role=guest");
                SendControl(from, PacketKind::HelloReply, h.session, nullptr, &reply);
                return;
            }
            if (h.session == 0)
                return;
            // A repeated Hello of the current guest (our reply was lost): answer it again.
            if (m_conn && m_conn->Session() == h.session && from == m_peer)
            {
                Hello same = m_config.hello;
                same.role = Role::Guest;
                HelloReply reply = EvaluateHello(m_config.hello, same, false);
                SendControl(from, PacketKind::HelloReply, h.session, nullptr, &reply);
                return;
            }
            Hello remote;
            HelloReply reply;
            if (h.protocol != kProtocolVersion)
            {
                remote.protocolVersion = h.protocol;
                reply = EvaluateHello(m_config.hello, remote, false);
            }
            else if (!ReadHello(r, remote))
            {
                reply.reason = RejectReason::Malformed;
                JoinText(reply.reasonText, sizeof(reply.reasonText), "malformed Hello");
            }
            else
            {
                // A new attempt from the same host whose old connection went quiet is the same
                // player reconnecting before the old connection timed out: it replaces the old one.
                bool other = m_conn && (!from.SameHost(m_peer) || now - m_conn->LastReceiveMs() < kReplaceSilentMs);
                reply = EvaluateHello(m_config.hello, remote, other);
            }
            SendControl(from, PacketKind::HelloReply, h.session, nullptr, &reply);
            if (!reply.accepted)
            {
                if (m_lastRejectedSession != h.session)
                {
                    m_lastRejectedSession = h.session;
                    Log("refused guest \"%s\" at %s: %s (%s)", remote.playerName, Format(from).text, reply.reasonText,
                        RejectReasonName(reply.reason));
                }
                return;
            }
            if (m_conn)
            {
                Log("guest at %s connected again; dropping the old connection", Format(from).text);
                m_link.OnDisconnected(m_peer);
            }
            OnConnected(h.session, from, remote.playerName, now);
        }

        void OnHelloReply(const PacketHeader& h, Reader& r, const LinkAddress& from, uint64_t now)
        {
            if (m_config.host || m_state != State::Connecting || h.session != m_session || !m_havePeer || from != m_peer)
                return;
            HelloReply reply;
            if (h.protocol != kProtocolVersion)
            {
                char text[96];
                std::snprintf(text, sizeof(text), "different co-op protocol version (host %u, us %u; update BioRand)",
                              static_cast<unsigned>(h.protocol), static_cast<unsigned>(kProtocolVersion));
                JoinText(reply.reasonText, sizeof(reply.reasonText), text);
                reply.reason = RejectReason::ProtocolVersion;
            }
            else if (!ReadHelloReply(r, reply))
            {
                return;
            }
            if (reply.accepted)
            {
                OnConnected(m_session, from, reply.hostName, now);
                return;
            }
            m_rejectText = reply.reasonText;
            m_state = State::Rejected;
            Log("the host refused us: %s (%s)", reply.reasonText, RejectReasonName(reply.reason));
        }

        void OnDatagram(const uint8_t* data, size_t size, const LinkAddress& from, uint64_t now)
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
                if (m_conn && h.session == m_conn->Session() && from == m_peer)
                {
                    m_conn->OnPacket(data, size, now);
                    Message msg;
                    while (m_conn->Receive(msg))
                        m_inbox.push_back(std::move(msg));
                }
                break;
            case PacketKind::Disconnect:
                if (m_conn && h.session == m_conn->Session() && from == m_peer)
                {
                    Log("the other player disconnected");
                    Dropped(State::Disconnected, now);
                }
                break;
            }
        }

        void Tick(uint64_t now)
        {
            if ((m_state == State::TimedOut || m_state == State::Disconnected) && now >= m_lingerUntil)
            {
                if (m_config.host)
                {
                    m_state = State::Listening;
                    Log("listening for a guest again");
                }
                else
                {
                    StartConnecting(now);
                }
            }

            if (m_state == State::Connecting && now >= m_nextHello)
            {
                if (!m_havePeer && m_link.ResolvePeer(now, m_peer))
                {
                    m_havePeer = true;
                    Log("connecting to %s", Format(m_peer).text);
                }
                if (m_havePeer)
                {
                    m_nextHello = now + kHelloIntervalMs;
                    SendControl(m_peer, PacketKind::Hello, m_session, &m_config.hello, nullptr);
                    if (now >= m_nextWaitingLog)
                    {
                        if (m_nextWaitingLog != 0)
                            Log("still waiting for the host at %s", Format(m_peer).text);
                        m_nextWaitingLog = now + kWaitingLogMs;
                    }
                }
            }

            if (!m_conn)
                return;
            if (m_conn->Failed())
            {
                Log("protocol error from the other player (%s); disconnecting", m_conn->FailReason());
                SendControl(m_peer, PacketKind::Disconnect, m_conn->Session(), nullptr, nullptr);
                Dropped(State::Disconnected, now);
                return;
            }
            if (m_conn->TimedOut(now))
            {
                Log("connection timed out (nothing received for %u ms)", static_cast<unsigned>(m_config.timeoutMs));
                Dropped(State::TimedOut, now);
                return;
            }
            std::vector<std::vector<uint8_t>> packets;
            m_conn->Update(now, packets);
            for (const auto& p : packets)
                m_link.Send(m_peer, p.data(), p.size());
        }
    };
}
