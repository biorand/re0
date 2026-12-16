#pragma once

// One side of a co-op connection over any datagram link (link.h): the handshake (Hello /
// HelloReply / Disconnect), timeouts and reconnects, and the channels of reliable.h. No threads,
// clocks, sockets or Windows: the owner calls Poll with the time from one thread, and the tests run
// a host and a guest over an in-memory link (coop_link_test).
//
// The host listens; the guest sends Hello every 250 ms until the host answers. The host refuses a
// guest with another protocol version, exe build, loader version or mods hash (both sides log
// why), or when it already has a guest. A guest on the same host (IP / SteamID) as an active guest
// is told StillConnected and retries for kStillConnectedRetryMs: it is that player's restarted game
// once the old connection has been silent kReplaceSilentMs, and then replaces it. After a timeout or
// disconnect the state shows it for two seconds, then the host listens again and the guest tries to
// reconnect (a new connection: ConnectionCount goes up, so the game knows to resync). A reset's
// Disconnect is sent three times and repeated in answer to the peer's packets of that connection.
//
// A connection is (session, epoch): the guest picks the session for each attempt, the host picks
// the epoch for each guest it accepts and sends it in the HelloReply. Every Data and Disconnect
// carries both, so packets of an earlier connection still in flight after a reconnect are dropped,
// and the received messages are tagged with the connection count and dropped by the Inbox once a
// later connection has begun. The host ignores a Hello of a session it has already accepted (a
// late copy of the guest's previous attempt), so it cannot replace the guest's current connection.

#include "inbox.h"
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

namespace enhanced::coop::net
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
        // #176: names from Steam stay out of the log.
        bool hideNames = false;
        // Host: the character the guest plays, sent in every HelloReply (the one the host doesn't control).
        Character guestCharacter = Character::Billy;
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
        // Host: sessions accepted before, whose late Hellos are ignored.
        static constexpr size_t kPastSessions = 16;
        // A Disconnect's reason byte (M19): the sender leaves (Close), so the other side need not wait for a reconnect.
        static constexpr uint8_t kDisconnectLeaving = 1;
        // A reset (Reset, a protocol error) sends its Disconnect this many times, and then answers every Data of the
        // reset connection from its peer with another one (at most one per kResetNoticeIntervalMs, for timeoutMs):
        // a lost Disconnect costs the peer a round trip, not its 10 s timeout (review S5: an invite session gives a
        // reset only 5 s to reconnect).
        static constexpr int kResetNotices = 3;
        static constexpr uint64_t kResetNoticeIntervalMs = 100;
        // Guest: how long a StillConnected refusal is retried (the host lets an old connection of ours go once it has
        // been silent kReplaceSilentMs); past this the host's connection from our address is someone else's.
        static constexpr uint64_t kStillConnectedRetryMs = 5000;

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
            m_inbox.Clear();
            m_peerName.clear();
            m_rejectText.clear();
            m_havePeer = false;
            m_lastRejectedSession = 0;
            m_reset = ResetConnection{};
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
                    SendControl(m_peer, PacketKind::Disconnect, m_conn->Session(), m_conn->Epoch(), nullptr, nullptr, kDisconnectLeaving);
                m_link.OnDisconnected(m_peer);
                Log("disconnected (we leave: the other player is told)");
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

        // The next message of the current connection (Message::epoch == ConnectionCount()).
        bool Receive(Message& out) { return m_inbox.Pop(m_connections, out); }

        // Ends the current connection as if the peer had broken the protocol: tells the peer, then
        // lingers, listens / reconnects like after a disconnect (the reconnect resyncs the game).
        void Reset(const char* why, uint64_t now)
        {
            if (!m_conn)
                return;
            Log("dropping the connection: %s", why);
            NotifyReset(now);
            Dropped(State::Disconnected, now);
        }

        State GetState() const { return m_state; }
        bool Connected() const { return m_conn != nullptr; }
        float RttMs() const { return m_conn ? m_conn->RttMs() : 0.0f; }
        uint32_t PacketsLost() const { return m_conn ? m_conn->Stats().packetsLost : 0; }
        uint32_t ConnectionCount() const { return m_connections; }
        // The current connection's session (guest: also of the attempt in progress).
        uint32_t Session() const { return m_conn ? m_conn->Session() : m_session; }
        // The current connection's epoch (0 when not connected).
        uint32_t Epoch() const { return m_conn ? m_conn->Epoch() : 0; }
        const InboxStats& InboxStatistics() const { return m_inbox.Stats(); }
        const std::string& PeerName() const { return m_peerName; }
        // The last connection ended because the other player left (its Disconnect said so), not a reset or a
        // timeout. Cleared by the next connection.
        bool PeerLeft() const { return m_peerLeft; }
        // Guest: the character the host gave us in its last accepting HelloReply (Billy before one).
        Character AssignedCharacter() const { return m_assigned; }
        // Host: the character later HelloReplies give the guest (hold to swap: the players swapped characters).
        void SetGuestCharacter(Character c) { m_config.guestCharacter = c; }
        const std::string& RejectText() const { return m_rejectText; }
        const LinkAddress& Peer() const { return m_peer; }

    private:
        IDatagramLink& m_link;
        EndpointConfig m_config;
        LogFn m_log;
        SessionFn m_newSession;

        State m_state = State::Off;
        std::unique_ptr<Connection> m_conn;
        Inbox m_inbox;
        std::string m_peerName;
        bool m_peerLeft = false;
        Character m_assigned = Character::Billy;
        std::string m_rejectText;
        uint32_t m_connections = 0;
        LinkAddress m_peer{};
        bool m_havePeer = false;           // guest: m_peer is the host's resolved address
        uint32_t m_session = 0;            // guest: the session of the current attempt
        uint64_t m_nextHello = 0;
        uint64_t m_nextWaitingLog = 0;
        uint64_t m_lingerUntil = 0;
        uint32_t m_lastRejectedSession = 0; // host: log each refused attempt once
        uint32_t m_lastEpoch = 0;           // host: the epoch of the latest accepted connection
        uint32_t m_pastSessions[kPastSessions] = {}; // host: sessions accepted so far (ring)
        size_t m_pastSessionNext = 0;
        bool m_stillConnected = false;      // guest: this attempt was told StillConnected (since m_stillConnectedSince)
        uint64_t m_stillConnectedSince = 0;

        // The connection we reset last: its peer's Data is answered with a Disconnect (kResetNotices).
        struct ResetConnection
        {
            bool active = false;
            bool answered = false; // logged once
            uint32_t session = 0;
            uint32_t epoch = 0;
            LinkAddress peer{};
            uint64_t untilMs = 0;
            uint64_t nextNoticeMs = 0;
        };
        ResetConnection m_reset;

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

        // reason: a Disconnect's one byte after the header (kDisconnectLeaving: this player leaves, not a reset). An
        // older receiver ignores it.
        void SendControl(const LinkAddress& to, PacketKind kind, uint32_t sessionId, uint32_t epoch, const Hello* hello,
                         const HelloReply* reply, uint8_t reason = 0)
        {
            uint8_t buf[kMaxPacketSize];
            Writer w(buf, sizeof(buf));
            PacketHeader h;
            h.kind = kind;
            h.session = sessionId;
            h.epoch = epoch;
            WriteHeader(w, h);
            if (hello != nullptr)
                WriteHello(w, *hello);
            if (reply != nullptr)
                WriteHelloReply(w, *reply);
            if (reason != 0)
                w.U8(reason);
            if (w.Ok())
                m_link.Send(to, buf, w.Size());
        }

        void StartConnecting(uint64_t now)
        {
            // Never the previous attempt's session: the host ignores a session it has accepted.
            uint32_t s = m_newSession ? m_newSession() : m_session + 1;
            if (s == 0 || s == m_session)
                s = m_session + 1;
            m_session = s != 0 ? s : 1;
            m_nextHello = now;
            m_nextWaitingLog = 0;
            m_stillConnected = false;
            m_state = State::Connecting;
        }

        // Tells the peer the current connection is reset (kResetNotices Disconnects) and remembers it, so the
        // peer's next packets of it are answered with another Disconnect (AnswerResetConnection).
        void NotifyReset(uint64_t now)
        {
            for (int i = 0; i < kResetNotices; i++)
                SendControl(m_peer, PacketKind::Disconnect, m_conn->Session(), m_conn->Epoch(), nullptr, nullptr);
            m_reset = ResetConnection{};
            m_reset.active = true;
            m_reset.session = m_conn->Session();
            m_reset.epoch = m_conn->Epoch();
            m_reset.peer = m_peer;
            m_reset.untilMs = now + m_config.timeoutMs;
            m_reset.nextNoticeMs = now + kResetNoticeIntervalMs;
        }

        // A Data of the connection we reset from its peer: the peer missed our Disconnects; send another.
        void AnswerResetConnection(const PacketHeader& h, const LinkAddress& from, uint64_t now)
        {
            if (!m_reset.active || h.protocol != kProtocolVersion || h.session != m_reset.session ||
                h.epoch != m_reset.epoch || from != m_reset.peer)
                return;
            if (now >= m_reset.untilMs)
            {
                m_reset.active = false;
                return;
            }
            if (now < m_reset.nextNoticeMs)
                return;
            m_reset.nextNoticeMs = now + kResetNoticeIntervalMs;
            SendControl(from, PacketKind::Disconnect, h.session, h.epoch, nullptr, nullptr);
            if (!m_reset.answered)
            {
                m_reset.answered = true;
                Log("the other player still sends on the connection we reset: telling it again");
            }
        }

        // Host: a new connection's epoch, never 0 and never the previous one.
        uint32_t NewEpoch()
        {
            uint32_t e = m_newSession ? m_newSession() : m_lastEpoch + 1;
            if (e == 0 || e == m_lastEpoch)
                e = m_lastEpoch + 1;
            if (e == 0)
                e = 1;
            m_lastEpoch = e;
            return e;
        }

        bool AcceptedBefore(uint32_t sessionId) const
        {
            for (uint32_t s : m_pastSessions)
                if (s == sessionId)
                    return true;
            return false;
        }

        void OnConnected(uint32_t sessionId, uint32_t epoch, const LinkAddress& from, const char* name, uint64_t now)
        {
            ConnectionConfig cc;
            cc.timeoutMs = m_config.timeoutMs;
            cc.epoch = epoch;
            m_conn = std::make_unique<Connection>(sessionId, now, cc);
            m_peer = from;
            m_peerName = name;
            m_connections++;
            m_state = State::Connected;
            m_peerLeft = false;
            m_link.OnConnected(from);
            Log("connected to %s at %s (session %08X, epoch %08X, connection #%u)", m_config.hideNames ? "(name hidden)" : name, Format(from).text, sessionId,
                epoch, static_cast<unsigned>(m_connections));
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
                SendControl(from, PacketKind::HelloReply, h.session, 0, nullptr, &reply);
                return;
            }
            if (h.session == 0)
                return;
            // A repeated Hello of the current guest (our reply was lost): answer it again, with
            // the same epoch.
            if (m_conn && m_conn->Session() == h.session && from == m_peer)
            {
                Hello same = m_config.hello;
                same.role = Role::Guest;
                HelloReply reply = EvaluateHello(m_config.hello, same, false, m_config.guestCharacter);
                SendControl(from, PacketKind::HelloReply, h.session, m_conn->Epoch(), nullptr, &reply);
                return;
            }
            // A Hello of a session we accepted before: a late copy of a previous attempt (the guest
            // has moved on to another session and ignores the answer), or the guest never got our
            // reply and that connection is over. Either way it must not start or replace a
            // connection; the refusal makes a guest still on that session retry with a new one.
            if (AcceptedBefore(h.session))
            {
                HelloReply stale;
                stale.reason = RejectReason::StaleSession;
                JoinText(stale.reasonText, sizeof(stale.reasonText), "this attempt's session was already used");
                SendControl(from, PacketKind::HelloReply, h.session, 0, nullptr, &stale);
                return;
            }
            Hello remote;
            HelloReply reply;
            if (h.protocol != kProtocolVersion)
            {
                remote.protocolVersion = h.protocol;
                reply = EvaluateHello(m_config.hello, remote, false, m_config.guestCharacter);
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
                // While the old one is still active it may be a second guest on that host, or the
                // same player whose game restarted within kReplaceSilentMs (review S6): it is told
                // to retry (StillConnected), and replaces the old connection once that has been
                // silent long enough.
                bool otherHost = m_conn && !from.SameHost(m_peer);
                bool sameHostActive = m_conn && !otherHost && now - m_conn->LastReceiveMs() < kReplaceSilentMs;
                reply = EvaluateHello(m_config.hello, remote, otherHost, m_config.guestCharacter);
                if (reply.accepted && sameHostActive)
                {
                    reply.accepted = false;
                    reply.reason = RejectReason::StillConnected;
                    JoinText(reply.reasonText, sizeof(reply.reasonText),
                             "the host still has an active connection from this address");
                }
            }
            uint32_t epoch = reply.accepted ? NewEpoch() : 0;
            SendControl(from, PacketKind::HelloReply, h.session, epoch, nullptr, &reply);
            if (!reply.accepted)
            {
                if (m_lastRejectedSession != h.session)
                {
                    m_lastRejectedSession = h.session;
                    Log("refused guest \"%s\" at %s: %s (%s)", m_config.hideNames ? "(name hidden)" : remote.playerName, Format(from).text, reply.reasonText,
                        RejectReasonName(reply.reason));
                }
                return;
            }
            if (m_conn)
            {
                Log("guest at %s connected again; dropping the old connection", Format(from).text);
                m_link.OnDisconnected(m_peer);
            }
            m_pastSessions[m_pastSessionNext] = h.session;
            m_pastSessionNext = (m_pastSessionNext + 1) % kPastSessions;
            OnConnected(h.session, epoch, from, remote.playerName, now);
        }

        void OnHelloReply(const PacketHeader& h, Reader& r, const LinkAddress& from, uint64_t now)
        {
            if (m_config.host || m_state != State::Connecting || h.session != m_session || !m_havePeer || from != m_peer)
                return;
            HelloReply reply;
            if (h.protocol != kProtocolVersion)
            {
                char text[96];
                std::snprintf(text, sizeof(text), "different co-op protocol version (host %u, us %u; update Enhanced)",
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
                if (h.epoch == 0)
                    return; // an accepting reply always assigns an epoch
                m_assigned = reply.character == Character::Rebecca ? Character::Rebecca : Character::Billy;
                OnConnected(m_session, h.epoch, from, reply.hostName, now);
                return;
            }
            if (reply.reason == RejectReason::StaleSession)
            {
                Log("the host has already used session %08X; retrying with a new one", m_session);
                StartConnecting(now);
                return;
            }
            if (reply.reason == RejectReason::StillConnected)
            {
                // Our game restarted (or our previous connection dropped) and the host hasn't let the old
                // connection go yet: keep sending Hellos of this attempt until it does.
                if (!m_stillConnected)
                {
                    m_stillConnected = true;
                    m_stillConnectedSince = now;
                    Log("the host still has our previous connection; retrying until it lets go");
                }
                if (now - m_stillConnectedSince < kStillConnectedRetryMs)
                    return;
            }
            m_rejectText = reply.reasonText;
            m_state = State::Rejected;
            Log("the host refused us: %s (%s)", reply.reasonText, RejectReasonName(reply.reason));
        }

        // A Data or Disconnect of the current connection (its session and epoch, from its peer).
        bool IsCurrent(const PacketHeader& h, const LinkAddress& from) const
        {
            return m_conn && h.protocol == kProtocolVersion && h.session == m_conn->Session() &&
                   h.epoch == m_conn->Epoch() && from == m_peer;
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
                if (IsCurrent(h, from))
                {
                    m_conn->OnPacket(data, size, now);
                    Message msg;
                    while (m_conn && m_conn->Receive(msg))
                    {
                        msg.epoch = m_connections;
                        if (m_inbox.Push(std::move(msg)) == InboxPush::Overflow)
                        {
                            Log("receive queue full (%zu messages, %zu bytes; nobody takes them)", m_inbox.Count(),
                                m_inbox.Bytes());
                            Reset("receive queue full", now);
                        }
                    }
                }
                else
                {
                    AnswerResetConnection(h, from, now);
                }
                break;
            case PacketKind::Disconnect:
                if (IsCurrent(h, from))
                {
                    bool leaving = r.Remaining() >= 1 && r.U8() == kDisconnectLeaving;
                    Log(leaving ? "the other player left (its game closed or ended the session)" : "the other player disconnected");
                    Dropped(State::Disconnected, now);
                    m_peerLeft = leaving;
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
                    SendControl(m_peer, PacketKind::Hello, m_session, 0, &m_config.hello, nullptr);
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
                NotifyReset(now);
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
