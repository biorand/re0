#pragma once

// One co-op connection over an unreliable datagram transport (no sockets, no clocks, no Windows):
// the transport feeds it received Data packets and sends what Update produces. Time is passed in,
// in milliseconds, so the tests can drive it deterministically over a simulated lossy link.
//
// Two channels share each packet:
//  * Reliable ordered: messages up to kMaxReliableSize, split into kFragmentPayload fragments.
//    Reliability rides on packet acks (every packet carries the newest packet number received and a
//    32-bit field for the 32 before it), so acks are repeated in every packet and a lost ack costs
//    nothing. A fragment whose packet is not acked within the RTO is sent again in a new packet;
//    a packet that falls out of the ack window unacked counts as lost and its fragments are sent
//    again at once. The receiver buffers out-of-order fragments and delivers whole messages in order.
//  * Unreliable sequenced: one message per chunk, never resent; per message type, a message older
//    than the newest one received is dropped (old player state is useless).
// Each update packs due reliable fragments into up to reliablePacketsPerUpdate packets first, then
// the unreliable messages (what doesn't fit is dropped), then more reliable fragments in the room left.
//
// Flow control: at most maxInFlightBytes of fragment data sent and not yet acked, and the
// messages from the oldest unacked one on are limited to kMessageWindow messages and
// maxWindowBytes, which bounds what the receiver has to buffer.

#include "net_format.h"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <unordered_map>
#include <utility>
#include <vector>

namespace enhanced::coop::net
{
    // PacketHeader flags.
    inline constexpr uint8_t kFlagHasAck = 1u << 0;  // ack/ackBits are valid (the sender has received a packet)
    inline constexpr uint8_t kFlagAckOnly = 1u << 1; // sent only to carry acks: do not ack it back

    // Reliable messages in flight (sent but not all acked) at most; also the receiver's window.
    inline constexpr uint16_t kMessageWindow = 256;
    // Sent packets remembered for acks. Packets older than the newest ack - 32 count as lost.
    inline constexpr uint16_t kPacketWindow = 1024;

    struct ConnectionConfig
    {
        uint32_t timeoutMs = 10000;  // no packet from the peer for this long: timed out
        uint32_t keepAliveMs = 100;  // send at least one packet this often
        uint32_t initialRtoMs = 250; // until the first RTT sample
        uint32_t minRtoMs = 30;
        uint32_t maxRtoMs = 2000;
        size_t maxInFlightBytes = 32 * 1024;
        size_t maxWindowBytes = 1024 * 1024;
        size_t maxQueuedBytes = 8 * 1024 * 1024; // QueueReliable fails past this
        // One ack covers 33 packets, so a burst larger than that between two of the peer's updates
        // would have its first packets declared lost (and resent) although they arrived.
        size_t maxPacketsPerUpdate = 32;
        // Due reliable fragments (new and resent) are packed first, into up to this many of an update's
        // packets; unreliable messages then get the rest, and reliable fragments any room left after them.
        // So neither channel can starve the other (review S8).
        size_t reliablePacketsPerUpdate = 16;
        // First packet and message numbers (tests start them near 0xFFFF to cover wraparound).
        uint16_t firstPacketSeq = 0;
        uint16_t firstMessageSeq = 0;
        // The host's epoch for this connection (PacketHeader.epoch): sent in every packet, and a
        // packet with another epoch is not for this connection.
        uint32_t epoch = 0;
        // QueueReliable fails past this many queued messages (an empty message costs no bytes).
        size_t maxQueuedMessages = 16384;
    };

    struct Message
    {
        uint16_t type = 0;
        bool reliable = false;
        // The connection it arrived on (Endpoint::ConnectionCount, from 1); 0 from a bare Connection.
        uint32_t epoch = 0;
        std::vector<uint8_t> payload;
    };

    struct ConnectionStats
    {
        uint32_t packetsSent = 0;
        uint32_t packetsReceived = 0;
        uint32_t packetsLost = 0;       // sent packets that fell out of the ack window unacked
        uint32_t duplicatePackets = 0;
        uint32_t fragmentsSent = 0;
        uint32_t fragmentsResent = 0;
        uint32_t duplicateFragments = 0;
        uint32_t staleUnreliable = 0;   // unreliable messages dropped as older than one received
        uint32_t droppedUnreliable = 0; // unreliable messages dropped before sending (queue full)
        uint32_t messagesDelivered = 0;
    };

    class Connection
    {
    public:
        explicit Connection(uint32_t session, uint64_t nowMs, const ConnectionConfig& config = {})
            : m_config(config), m_session(session), m_nextSeq(config.firstPacketSeq), m_lossCheck(config.firstPacketSeq),
              m_nextMessage(config.firstMessageSeq), m_expectedMessage(config.firstMessageSeq), m_lastReceive(nowMs),
              m_lastSend(nowMs), m_rtoMs(config.initialRtoMs), m_sent(kPacketWindow), m_incoming(kMessageWindow)
        {
        }

        uint32_t Session() const { return m_session; }
        uint32_t Epoch() const { return m_config.epoch; }

        // Queues a reliable ordered message. False if it is too large or the send queue is full.
        bool QueueReliable(uint16_t type, const void* data, size_t size)
        {
            if (size > kMaxReliableSize || m_queuedBytes + size > m_config.maxQueuedBytes ||
                m_out.size() >= m_config.maxQueuedMessages)
                return false;
            OutMessage m;
            m.seq = m_nextMessage++;
            m.type = type;
            auto p = static_cast<const uint8_t*>(data);
            m.data.assign(p, p + size);
            size_t count = size == 0 ? 1 : (size + kFragmentPayload - 1) / kFragmentPayload;
            m.fragments.resize(count);
            m_queuedBytes += size;
            m_out.push_back(std::move(m));
            return true;
        }

        // Queues an unreliable message for the next Update. False if it does not fit in one packet.
        bool QueueUnreliable(uint16_t type, const void* data, size_t size)
        {
            if (size > kMaxUnreliableSize)
                return false;
            if (m_unreliable.size() >= 256)
            {
                m_unreliable.pop_front();
                m_stats.droppedUnreliable++;
            }
            PendingUnreliable u;
            u.type = type;
            u.seq = m_unreliableSendSeq[type]++;
            auto p = static_cast<const uint8_t*>(data);
            u.data.assign(p, p + size);
            m_unreliable.push_back(std::move(u));
            return true;
        }

        // Handles one received datagram of kind Data. Returns false if it was not for this
        // connection or was malformed (a malformed one also sets Failed()).
        bool OnPacket(const uint8_t* data, size_t size, uint64_t nowMs)
        {
            Reader r(data, size);
            PacketHeader h;
            if (!ReadHeader(r, h) || h.protocol != kProtocolVersion || h.kind != PacketKind::Data ||
                h.session != m_session || h.epoch != m_config.epoch)
                return false;
            m_lastReceive = nowMs;
            m_stats.packetsReceived++;

            bool duplicate = TrackReceived(h.sequence);
            if (h.flags & kFlagHasAck)
                ProcessAcks(h.ack, h.ackBits, nowMs);
            if (duplicate)
            {
                m_stats.duplicatePackets++;
                return true;
            }
            if (!(h.flags & kFlagAckOnly))
                m_ackPending = true;

            while (r.Remaining() > 0 && !m_failed)
            {
                auto kind = static_cast<ChunkKind>(r.U8());
                if (kind == ChunkKind::Reliable)
                {
                    FragmentHeader f;
                    ReadFragmentHeader(r, f);
                    const uint8_t* payload = r.Skip(f.length);
                    if (!r.Ok() || !FragmentValid(f))
                        return Fail("malformed reliable fragment");
                    OnFragment(f, payload);
                }
                else if (kind == ChunkKind::Unreliable)
                {
                    UnreliableHeader u;
                    ReadUnreliableHeader(r, u);
                    const uint8_t* payload = r.Skip(u.length);
                    if (!r.Ok())
                        return Fail("malformed unreliable message");
                    OnUnreliable(u, payload);
                }
                else
                {
                    return Fail("unknown chunk kind");
                }
            }
            return !m_failed;
        }

        // Builds the datagrams to send now: new and timed-out reliable fragments, queued unreliable
        // messages, and an empty packet for acks or as a keepalive when nothing else is due.
        void Update(uint64_t nowMs, std::vector<std::vector<uint8_t>>& out)
        {
            if (m_failed)
                return;
            PacketBuilder b(*this, nowMs, out);

            // Reliable fragments that are due go first, into their share of the packets: a stream of
            // unreliable state must not hold back (or stall) the reliable channel.
            size_t inFlight = 0;
            for (auto& m : m_out)
                for (auto& f : m.fragments)
                    if (f.sent && !f.acked && !Due(f, nowMs))
                        inFlight += FragmentLength(m, &f - m.fragments.data());
            b.SetPacketLimit(std::min(m_config.reliablePacketsPerUpdate, m_config.maxPacketsPerUpdate));
            PackReliable(b, nowMs, inFlight);
            b.SetPacketLimit(m_config.maxPacketsPerUpdate);

            // Unreliable messages: the freshest state, never resent; what doesn't fit is dropped.
            while (!m_unreliable.empty())
            {
                auto& u = m_unreliable.front();
                if (!b.Reserve(kUnreliableHeaderSize + u.data.size()))
                    break;
                Writer& w = b.Body();
                WriteUnreliableHeader(w, UnreliableHeader{u.type, u.seq, static_cast<uint16_t>(u.data.size())});
                w.Bytes(u.data.data(), u.data.size());
                m_unreliable.pop_front();
            }
            m_stats.droppedUnreliable += static_cast<uint32_t>(m_unreliable.size());
            m_unreliable.clear();

            // More reliable fragments in the room the unreliable ones left (those sent above are no
            // longer due).
            PackReliable(b, nowMs, inFlight);
            b.Finish();

            if (out.size() == b.StartCount())
            {
                bool keepAlive = nowMs - m_lastSend >= m_config.keepAliveMs;
                if (keepAlive || m_ackPending)
                {
                    b.Reserve(0);
                    b.Finish(!keepAlive);
                }
            }
        }

        // Next delivered message: reliable ones in order, unreliable ones as they arrive.
        bool Receive(Message& out)
        {
            if (m_delivered.empty())
                return false;
            out = std::move(m_delivered.front());
            m_delivered.pop_front();
            return true;
        }

        bool TimedOut(uint64_t nowMs) const { return nowMs - m_lastReceive >= m_config.timeoutMs; }
        bool Failed() const { return m_failed; }
        const char* FailReason() const { return m_failReason; }
        // Smoothed round-trip time (0 until the first sample).
        float RttMs() const { return m_haveRtt ? m_srtt : 0.0f; }
        uint32_t RtoMs() const { return m_rtoMs; }
        const ConnectionStats& Stats() const { return m_stats; }
        // Reliable messages not yet fully acked by the peer.
        size_t PendingReliable() const { return m_out.size(); }
        uint64_t LastReceiveMs() const { return m_lastReceive; }

    private:
        struct FragmentState
        {
            uint64_t lastSent = 0;
            uint8_t sends = 0;
            bool sent = false;
            bool acked = false;
            bool resend = false; // its packet was declared lost: send again without waiting for the RTO
            uint16_t lastPacket = 0;
        };

        struct OutMessage
        {
            uint16_t seq = 0;
            uint16_t type = 0;
            bool started = false;
            size_t acked = 0;
            std::vector<uint8_t> data;
            std::vector<FragmentState> fragments;
        };

        struct PendingUnreliable
        {
            uint16_t type = 0;
            uint16_t seq = 0;
            std::vector<uint8_t> data;
        };

        enum class SentState : uint8_t
        {
            Empty,
            Pending,
            Acked,
            Lost,
        };

        struct SentPacket
        {
            uint16_t seq = 0;
            SentState state = SentState::Empty;
            bool ackOnly = false; // the peer acks these only when it next sends: no RTT sample
            uint64_t sendTime = 0;
            std::vector<std::pair<uint16_t, uint16_t>> fragments; // (message seq, fragment index)
        };

        struct InMessage
        {
            bool active = false;
            uint16_t seq = 0;
            uint16_t type = 0;
            uint16_t fragmentCount = 0;
            uint16_t received = 0;
            uint16_t lastLength = 0;
            std::vector<uint8_t> data;
            std::vector<bool> have;
        };

        // Packs chunks into packets of at most kMaxPacketSize.
        class PacketBuilder
        {
        public:
            PacketBuilder(Connection& c, uint64_t now, std::vector<std::vector<uint8_t>>& out)
                : m_c(c), m_now(now), m_out(out), m_start(out.size()), m_limit(c.m_config.maxPacketsPerUpdate), m_w(nullptr, 0)
            {
            }

            size_t StartCount() const { return m_start; }
            // Packets this update may start at most (from the first; maxPacketsPerUpdate by default).
            void SetPacketLimit(size_t packets) { m_limit = packets; }

            // Makes room for a chunk of `size` bytes, finishing the current packet if it is full.
            // False when the packet limit is reached (the open packet stays open for smaller chunks).
            bool Reserve(size_t size)
            {
                if (m_open && m_w.Remaining() >= size)
                    return true;
                // Counting the open packet: no new one past the limit.
                if (m_out.size() - m_start + (m_open ? 1 : 0) >= m_limit)
                    return false;
                Finish();
                m_buf.assign(kMaxPacketSize, 0);
                m_w = Writer(m_buf.data(), m_buf.size());
                // The header is written in Finish, once the flags are known.
                const uint8_t zeros[kPacketHeaderSize] = {};
                m_w.Bytes(zeros, sizeof(zeros));
                m_open = true;
                m_fragments.clear();
                return true;
            }

            Writer& Body() { return m_w; }
            void AddFragment(uint16_t message, uint16_t index) { m_fragments.emplace_back(message, index); }

            void Finish(bool ackOnly = false)
            {
                if (!m_open)
                    return;
                m_open = false;
                uint16_t seq = m_c.m_nextSeq++;
                PacketHeader h;
                h.kind = PacketKind::Data;
                h.session = m_c.m_session;
                h.epoch = m_c.m_config.epoch;
                h.sequence = seq;
                if (m_c.m_haveRemote)
                {
                    h.flags |= kFlagHasAck;
                    h.ack = m_c.m_remoteSeq;
                    h.ackBits = m_c.m_remoteBits;
                }
                if (ackOnly)
                    h.flags |= kFlagAckOnly;
                Writer hw(m_buf.data(), kPacketHeaderSize);
                WriteHeader(hw, h);
                m_buf.resize(m_w.Size());

                m_c.RecordSent(seq, m_now, ackOnly, std::move(m_fragments));
                m_fragments.clear();
                m_out.push_back(std::move(m_buf));
                m_buf.clear();
                m_c.m_ackPending = false;
                m_c.m_lastSend = m_now;
                m_c.m_stats.packetsSent++;
            }

        private:
            Connection& m_c;
            uint64_t m_now;
            std::vector<std::vector<uint8_t>>& m_out;
            size_t m_start;
            size_t m_limit;
            std::vector<uint8_t> m_buf;
            Writer m_w;
            bool m_open = false;
            std::vector<std::pair<uint16_t, uint16_t>> m_fragments;
        };

        bool Fail(const char* reason)
        {
            if (!m_failed)
            {
                m_failed = true;
                m_failReason = reason;
            }
            return false;
        }

        static size_t FragmentLength(const OutMessage& m, size_t index)
        {
            size_t start = index * kFragmentPayload;
            return std::min(kFragmentPayload, m.data.size() - start);
        }

        uint32_t RtoFor(const FragmentState& f) const
        {
            // Exponential backoff for a fragment that keeps getting lost.
            uint64_t rto = static_cast<uint64_t>(m_rtoMs) << std::min<int>(f.sends > 0 ? f.sends - 1 : 0, 4);
            // At least 1 ms: a fragment sent in this update is never due again in the same one (Update packs twice).
            return static_cast<uint32_t>(std::max<uint64_t>(std::min<uint64_t>(rto, m_config.maxRtoMs), 1));
        }

        // Packs the reliable fragments that are due, oldest first, while the in-flight limit and the
        // builder's packet limit allow. Can run more than once per update: a fragment it sends is no
        // longer due.
        void PackReliable(PacketBuilder& b, uint64_t nowMs, size_t& inFlight)
        {
            size_t windowBytes = 0;
            for (size_t i = 0; i < m_out.size(); i++)
            {
                auto& m = m_out[i];
                windowBytes += m.data.size();
                if (!m.started && (i >= kMessageWindow || (i > 0 && windowBytes > m_config.maxWindowBytes)))
                    return;
                for (size_t fi = 0; fi < m.fragments.size(); fi++)
                {
                    auto& f = m.fragments[fi];
                    if (f.acked || !Due(f, nowMs))
                        continue;
                    size_t len = FragmentLength(m, fi);
                    if (inFlight > 0 && inFlight + len > m_config.maxInFlightBytes)
                        return;
                    if (!b.Reserve(kFragmentHeaderSize + len))
                        return;
                    Writer& w = b.Body();
                    WriteFragmentHeader(w, FragmentHeader{m.type, m.seq, static_cast<uint16_t>(fi),
                                                          static_cast<uint16_t>(m.fragments.size()),
                                                          static_cast<uint16_t>(len)});
                    w.Bytes(m.data.data() + fi * kFragmentPayload, len);
                    if (f.sent)
                        m_stats.fragmentsResent++;
                    m_stats.fragmentsSent++;
                    f.sent = true;
                    f.resend = false;
                    f.lastSent = nowMs;
                    if (f.sends < 255)
                        f.sends++;
                    b.AddFragment(m.seq, static_cast<uint16_t>(fi));
                    m.started = true;
                    inFlight += len;
                }
            }
        }

        bool Due(const FragmentState& f, uint64_t now) const
        {
            return !f.sent || f.resend || now - f.lastSent >= RtoFor(f);
        }

        OutMessage* FindOut(uint16_t seq)
        {
            if (m_out.empty())
                return nullptr;
            size_t index = static_cast<uint16_t>(seq - m_out.front().seq);
            return index < m_out.size() ? &m_out[index] : nullptr;
        }

        void RecordSent(uint16_t seq, uint64_t now, bool ackOnly, std::vector<std::pair<uint16_t, uint16_t>>&& fragments)
        {
            // The ring is full of packets the peer never acked or nacked: classify the oldest.
            while (static_cast<uint16_t>(seq - m_lossCheck) >= kPacketWindow)
                ClassifyOldest();
            auto& slot = m_sent[seq % kPacketWindow];
            slot.seq = seq;
            slot.state = SentState::Pending;
            slot.ackOnly = ackOnly;
            slot.sendTime = now;
            slot.fragments = std::move(fragments);
            for (auto [message, index] : slot.fragments)
                if (auto* m = FindOut(message))
                    m->fragments[index].lastPacket = seq;
        }

        void ClassifyOldest()
        {
            auto& slot = m_sent[m_lossCheck % kPacketWindow];
            if (slot.seq == m_lossCheck && slot.state == SentState::Pending)
            {
                slot.state = SentState::Lost;
                m_stats.packetsLost++;
                for (auto [message, index] : slot.fragments)
                    if (auto* m = FindOut(message))
                    {
                        auto& f = m->fragments[index];
                        if (!f.acked && f.lastPacket == slot.seq)
                            f.resend = true;
                    }
            }
            m_lossCheck++;
        }

        // Records a received packet number. Returns true if it was seen before.
        bool TrackReceived(uint16_t seq)
        {
            if (!m_haveRemote)
            {
                m_haveRemote = true;
                m_remoteSeq = seq;
                m_remoteBits = 0;
                return false;
            }
            if (SeqGreater(seq, m_remoteSeq))
            {
                uint32_t shift = static_cast<uint16_t>(seq - m_remoteSeq);
                uint64_t bits = shift > 32 ? 0 : ((static_cast<uint64_t>(m_remoteBits) << shift) | (1ull << (shift - 1)));
                m_remoteBits = static_cast<uint32_t>(bits);
                m_remoteSeq = seq;
                return false;
            }
            if (seq == m_remoteSeq)
                return true;
            uint32_t back = static_cast<uint16_t>(m_remoteSeq - seq);
            if (back > 32)
                return false; // too old to tell; the reliable layer drops anything it already has
            uint32_t bit = 1u << (back - 1);
            if (m_remoteBits & bit)
                return true;
            m_remoteBits |= bit;
            return false;
        }

        void ProcessAcks(uint16_t ack, uint32_t bits, uint64_t now)
        {
            // Only acks for packets we have sent.
            if (!SeqGreater(m_nextSeq, ack))
                return;
            AckPacket(ack, now, true);
            for (uint32_t i = 0; i < 32; i++)
                if (bits & (1u << i))
                    AckPacket(static_cast<uint16_t>(ack - 1 - i), now, false);
            // Packets older than the ack window can't be acked any more: lost.
            uint16_t limit = static_cast<uint16_t>(ack - 32);
            while (m_lossCheck != m_nextSeq && SeqGreater(limit, m_lossCheck))
                ClassifyOldest();
            while (!m_out.empty() && m_out.front().acked == m_out.front().fragments.size())
            {
                m_queuedBytes -= m_out.front().data.size();
                m_out.pop_front();
            }
        }

        void AckPacket(uint16_t seq, uint64_t now, bool newest)
        {
            auto& slot = m_sent[seq % kPacketWindow];
            if (slot.seq != seq || slot.state == SentState::Empty || slot.state == SentState::Acked)
                return;
            if (newest && slot.state == SentState::Pending && !slot.ackOnly)
                AddRttSample(static_cast<float>(now - slot.sendTime));
            slot.state = SentState::Acked;
            for (auto [message, index] : slot.fragments)
                if (auto* m = FindOut(message))
                {
                    auto& f = m->fragments[index];
                    if (!f.acked)
                    {
                        f.acked = true;
                        m->acked++;
                    }
                }
            slot.fragments.clear();
        }

        void AddRttSample(float sample)
        {
            // RFC 6298 smoothing.
            if (!m_haveRtt)
            {
                m_haveRtt = true;
                m_srtt = sample;
                m_rttVar = sample / 2;
            }
            else
            {
                float diff = m_srtt > sample ? m_srtt - sample : sample - m_srtt;
                m_rttVar = 0.75f * m_rttVar + 0.25f * diff;
                m_srtt = 0.875f * m_srtt + 0.125f * sample;
            }
            float rto = m_srtt + 4 * m_rttVar;
            rto = std::max(rto, static_cast<float>(m_config.minRtoMs));
            rto = std::min(rto, static_cast<float>(m_config.maxRtoMs));
            m_rtoMs = static_cast<uint32_t>(rto);
        }

        void OnFragment(const FragmentHeader& f, const uint8_t* payload)
        {
            uint16_t ahead = static_cast<uint16_t>(f.messageSeq - m_expectedMessage);
            if (ahead >= kMessageWindow)
            {
                if (SeqGreater(m_expectedMessage, f.messageSeq))
                    m_stats.duplicateFragments++; // already delivered
                else
                    Fail("reliable message beyond the window");
                return;
            }
            auto& in = m_incoming[f.messageSeq % kMessageWindow];
            if (!in.active)
            {
                size_t capacity = static_cast<size_t>(f.fragmentCount) * kFragmentPayload;
                if (m_bufferedBytes + capacity > m_config.maxWindowBytes + 2 * kMaxReliableSize)
                {
                    Fail("receive buffer overflow");
                    return;
                }
                in.active = true;
                in.seq = f.messageSeq;
                in.type = f.type;
                in.fragmentCount = f.fragmentCount;
                in.received = 0;
                in.data.assign(capacity, 0);
                in.have.assign(f.fragmentCount, false);
                m_bufferedBytes += capacity;
            }
            else if (in.seq != f.messageSeq || in.type != f.type || in.fragmentCount != f.fragmentCount)
            {
                Fail("fragment does not match its message");
                return;
            }
            if (in.have[f.fragmentIndex])
            {
                m_stats.duplicateFragments++;
                return;
            }
            in.have[f.fragmentIndex] = true;
            in.received++;
            if (f.length != 0)
                std::memcpy(in.data.data() + static_cast<size_t>(f.fragmentIndex) * kFragmentPayload, payload, f.length);
            if (f.fragmentIndex + 1 == f.fragmentCount)
                in.lastLength = f.length;

            // Deliver every complete message at the head of the window.
            for (;;)
            {
                auto& head = m_incoming[m_expectedMessage % kMessageWindow];
                if (!head.active || head.seq != m_expectedMessage || head.received != head.fragmentCount)
                    break;
                m_bufferedBytes -= head.data.size();
                Message msg;
                msg.type = head.type;
                msg.reliable = true;
                msg.payload = std::move(head.data);
                msg.payload.resize(static_cast<size_t>(head.fragmentCount - 1) * kFragmentPayload + head.lastLength);
                m_delivered.push_back(std::move(msg));
                m_stats.messagesDelivered++;
                head = InMessage{};
                m_expectedMessage++;
            }
        }

        void OnUnreliable(const UnreliableHeader& u, const uint8_t* payload)
        {
            auto it = m_unreliableRecvSeq.find(u.type);
            if (it != m_unreliableRecvSeq.end() && !SeqGreater(u.sequence, it->second))
            {
                m_stats.staleUnreliable++;
                return;
            }
            m_unreliableRecvSeq[u.type] = u.sequence;
            Message msg;
            msg.type = u.type;
            msg.reliable = false;
            msg.payload.assign(payload, payload + u.length);
            m_delivered.push_back(std::move(msg));
            m_stats.messagesDelivered++;
        }

        ConnectionConfig m_config;
        uint32_t m_session;
        bool m_failed = false;
        const char* m_failReason = "";

        // Packets sent.
        uint16_t m_nextSeq;
        uint16_t m_lossCheck; // oldest sent packet not yet acked or declared lost
        // Packets received.
        bool m_haveRemote = false;
        uint16_t m_remoteSeq = 0;
        uint32_t m_remoteBits = 0;
        bool m_ackPending = false;

        // Reliable send side.
        uint16_t m_nextMessage;
        std::deque<OutMessage> m_out;
        size_t m_queuedBytes = 0;
        // Reliable receive side.
        uint16_t m_expectedMessage;
        size_t m_bufferedBytes = 0;

        uint64_t m_lastReceive;
        uint64_t m_lastSend;
        bool m_haveRtt = false;
        float m_srtt = 0;
        float m_rttVar = 0;
        uint32_t m_rtoMs;

        std::vector<SentPacket> m_sent;
        std::vector<InMessage> m_incoming;
        std::deque<PendingUnreliable> m_unreliable;
        std::unordered_map<uint16_t, uint16_t> m_unreliableSendSeq;
        std::unordered_map<uint16_t, uint16_t> m_unreliableRecvSeq;
        std::deque<Message> m_delivered;
        ConnectionStats m_stats;
    };
}
