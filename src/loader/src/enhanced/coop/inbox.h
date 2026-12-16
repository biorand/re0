#pragma once

// Received messages on their way to the game (no threads, clocks or Windows; coop_net_test).
//
// Inbox: a bounded queue of received messages, each tagged with the connection (epoch) it arrived
// on. Endpoint keeps one between its connection and its owner, Transport one between the network
// thread and the game thread. Taking a message for connection E drops those of earlier connections
// and leaves those of later ones queued, so nothing received on one connection is handed out as
// part of another.
//
// The bound: kMaxMessages messages and kMaxBytes payload bytes. On overflow it drops, in order:
// messages of earlier connections, then the oldest unreliable messages (they are superseded by
// newer ones anyway), then the new message if it is unreliable. A reliable message that still
// does not fit can't be dropped (the ordered stream would have a hole), so the push reports
// Overflow: the connection's queued messages are dropped, nothing more of that connection is
// accepted, and the owner ends the connection; the reconnect resyncs the game.
//
// GameView: what one game frame sees of the connection. The network thread changes the state at
// any time, but the game's per-connection code (the sync, enemy and story glue) checks it once
// per frame, after the frame's messages were taken. So the view changes only at the end of a frame
// (EndFrame), and the messages of a new connection are handed out only from the frame after the
// one that first saw it: by then every glue module has reset for it, and none of them clears a
// message of the new connection as left over from the old one.

#include "reliable.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <utility>

namespace enhanced::coop::net
{
    enum class InboxPush
    {
        Queued,
        DroppedUnreliable, // queued after dropping older unreliable messages, or this one was dropped
        Stale,             // of an earlier connection than one already queued: dropped
        Overflow,          // a reliable message did not fit: its connection must end
    };

    struct InboxStats
    {
        uint32_t droppedStale = 0;      // messages of an earlier connection
        uint32_t droppedUnreliable = 0; // unreliable messages dropped for room
        uint32_t droppedOverflow = 0;   // messages of a connection that overflowed
        uint32_t overflows = 0;
    };

    class Inbox
    {
    public:
        static constexpr size_t kMaxMessages = 16384;
        static constexpr size_t kMaxBytes = 16 * 1024 * 1024;

        explicit Inbox(size_t maxMessages = kMaxMessages, size_t maxBytes = kMaxBytes)
            : m_maxMessages(maxMessages), m_maxBytes(maxBytes)
        {
        }

        // Adds a message received on connection m.epoch.
        InboxPush Push(Message&& m)
        {
            if (m.epoch == m_overflowEpoch)
            {
                m_stats.droppedOverflow++; // its stream already has a hole
                return InboxPush::Overflow;
            }
            if (m.epoch < m_newestEpoch)
            {
                m_stats.droppedStale++; // a later connection has begun
                return InboxPush::Stale;
            }
            m_newestEpoch = m.epoch;
            size_t size = m.payload.size();
            bool dropped = false;
            while (!Fits(size))
            {
                if (DropOne(m.epoch))
                {
                    dropped = true;
                    continue;
                }
                if (!m.reliable)
                {
                    m_stats.droppedUnreliable++;
                    return InboxPush::DroppedUnreliable;
                }
                // Only reliable messages of this connection left: they must not be dropped one by one.
                m_overflowEpoch = m.epoch;
                m_stats.overflows++;
                m_stats.droppedOverflow++;
                DropEpoch(m.epoch);
                return InboxPush::Overflow;
            }
            m_bytes += size;
            m_queue.push_back(std::move(m));
            m_pushed++;
            return dropped ? InboxPush::DroppedUnreliable : InboxPush::Queued;
        }

        // The next message of connection `epoch`. Messages of earlier connections are dropped;
        // those of later ones stay queued.
        bool Pop(uint32_t epoch, Message& out)
        {
            while (!m_queue.empty())
            {
                Message& front = m_queue.front();
                if (front.epoch > epoch)
                    return false;
                bool stale = front.epoch < epoch;
                m_bytes -= front.payload.size();
                if (!stale)
                    out = std::move(front);
                m_queue.pop_front();
                m_removed++;
                if (!stale)
                    return true;
                m_stats.droppedStale++;
            }
            return false;
        }

        void Clear()
        {
            m_removed += m_queue.size();
            m_queue.clear();
            m_bytes = 0;
            m_overflowEpoch = 0;
            m_newestEpoch = 0;
        }

        size_t Count() const { return m_queue.size(); }
        // Messages queued so far, and taken out (popped, dropped or cleared): a message queued as number n has left
        // once Removed() >= n (another queue's message that must come after it waits for that: hold to swap).
        uint64_t Pushed() const { return m_pushed; }
        uint64_t Removed() const { return m_removed; }
        size_t Bytes() const { return m_bytes; }
        const InboxStats& Stats() const { return m_stats; }

    private:
        bool Fits(size_t size) const { return m_queue.size() < m_maxMessages && m_bytes + size <= m_maxBytes; }

        // Drops one message to make room for one of connection `epoch`: the oldest of an earlier
        // connection, else the oldest unreliable one. False if every queued message is reliable
        // and of this connection.
        bool DropOne(uint32_t epoch)
        {
            auto victim = m_queue.end();
            for (auto it = m_queue.begin(); it != m_queue.end(); ++it)
            {
                if (it->epoch < epoch)
                {
                    victim = it;
                    break;
                }
                if (!it->reliable && victim == m_queue.end())
                    victim = it;
            }
            if (victim == m_queue.end())
                return false;
            if (victim->epoch < epoch)
                m_stats.droppedStale++;
            else
                m_stats.droppedUnreliable++;
            m_bytes -= victim->payload.size();
            m_queue.erase(victim);
            m_removed++;
            return true;
        }

        void DropEpoch(uint32_t epoch)
        {
            for (auto it = m_queue.begin(); it != m_queue.end();)
            {
                if (it->epoch == epoch)
                {
                    m_bytes -= it->payload.size();
                    m_stats.droppedOverflow++;
                    m_removed++;
                    it = m_queue.erase(it);
                }
                else
                    ++it;
            }
        }

        size_t m_maxMessages;
        size_t m_maxBytes;
        std::deque<Message> m_queue;
        size_t m_bytes = 0;
        uint32_t m_overflowEpoch = 0; // 0: none (epochs count from 1)
        uint32_t m_newestEpoch = 0;
        uint64_t m_pushed = 0;
        uint64_t m_removed = 0;
        InboxStats m_stats;
    };

    // The connection as one game frame sees it (see the top of the file). Game thread only.
    class GameView
    {
    public:
        // At the end of each game frame: adopt the network's current state for the next frame.
        void EndFrame(bool connected, uint32_t epoch)
        {
            m_settled = m_haveFrame && epoch == m_epoch && connected == m_connected;
            m_haveFrame = true;
            m_connected = connected;
            m_epoch = epoch;
        }

        bool Connected() const { return m_connected; }
        // The connection the frame works on (the network's ConnectionCount when the frame began).
        uint32_t Epoch() const { return m_epoch; }
        // Messages of Epoch() may be handed out: the game has run a whole frame on this connection.
        bool CanReceive() const { return m_connected && m_settled; }

    private:
        bool m_haveFrame = false;
        bool m_connected = false;
        bool m_settled = false;
        uint32_t m_epoch = 0;
    };
}
