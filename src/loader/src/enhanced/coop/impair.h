#pragma once

// Debug only: a bad network on purpose. ImpairedLink wraps the real datagram link (link.h) and
// delays, jitters and drops the datagrams this game sends, and can cut the link both ways for a
// while (a "blackhole": nothing sent or received, so the connection times out as if a cable was
// pulled). Off unless biorand-coop.ini has a [debug] section that sets one of its keys (config.h),
// or the bot asks for it (CoopTest 2 / 3); with everything zero a datagram goes straight through.
//
// Only outgoing datagrams are delayed and dropped, so the same settings on both games give a
// symmetric link: round trip = 2 x delay, each direction loses `loss`. Jitter adds a uniform
// random -jitter..+jitter to each datagram's delay; it keeps their order unless `reorder` is set.
// Pure (no Windows): the network thread calls Update with the time before Receive and Send, as
// Endpoint::Poll does; the settings can be changed from any thread.

#include "link.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <vector>

namespace enhanced::coop::net
{
    struct Impairment
    {
        uint32_t delayMs = 0;     // one way, added to every datagram this game sends
        uint32_t jitterMs = 0;    // +- uniform
        uint32_t lossPermyriad = 0; // 0..10000: 200 = 2% of the sent datagrams are dropped
        bool reorder = false;     // jitter may reorder datagrams (default: they keep their order)

        bool Active() const { return delayMs != 0 || jitterMs != 0 || lossPermyriad != 0; }
        bool operator==(const Impairment& o) const
        {
            return delayMs == o.delayMs && jitterMs == o.jitterMs && lossPermyriad == o.lossPermyriad && reorder == o.reorder;
        }
    };

    // The settings, shared between the game thread (bot, ini) and the network thread.
    class ImpairmentControl
    {
    public:
        void Set(const Impairment& s)
        {
            m_delay.store(s.delayMs);
            m_jitter.store(s.jitterMs);
            m_loss.store(std::min<uint32_t>(s.lossPermyriad, 10000));
            m_reorder.store(s.reorder);
        }
        Impairment Get() const
        {
            Impairment s;
            s.delayMs = m_delay.load();
            s.jitterMs = m_jitter.load();
            s.lossPermyriad = m_loss.load();
            s.reorder = m_reorder.load();
            return s;
        }
        // Cuts the link both ways for `ms` from the network thread's next update (0 ends a cut).
        void Blackhole(uint32_t ms)
        {
            m_blackholeMs.store(ms);
            m_blackholeSet.store(true);
        }
        // Network thread: the pending cut request, once.
        bool TakeBlackhole(uint32_t& ms)
        {
            if (!m_blackholeSet.exchange(false))
                return false;
            ms = m_blackholeMs.load();
            return true;
        }

    private:
        std::atomic<uint32_t> m_delay{0};
        std::atomic<uint32_t> m_jitter{0};
        std::atomic<uint32_t> m_loss{0};
        std::atomic<bool> m_reorder{false};
        std::atomic<uint32_t> m_blackholeMs{0};
        std::atomic<bool> m_blackholeSet{false};
    };

    struct ImpairmentStats
    {
        uint64_t sent = 0;        // datagrams the endpoint sent
        uint64_t dropped = 0;     // lost on purpose (loss)
        uint64_t cut = 0;         // dropped by a blackhole (sent or received)
        uint64_t overflowed = 0;  // the delay queue was full
        size_t queued = 0;        // waiting for their time now
        size_t queuedPeak = 0;
    };

    class ImpairedLink : public IDatagramLink
    {
    public:
        static constexpr size_t kMaxQueued = 8192;        // datagrams
        static constexpr size_t kMaxQueuedBytes = 8 << 20;

        ImpairedLink(IDatagramLink& inner, ImpairmentControl& control, uint32_t seed = 0x9E3779B9u)
            : m_inner(inner), m_control(control), m_rng(seed != 0 ? seed : 1)
        {
        }

        void Update(uint64_t now) override
        {
            m_now = now;
            uint32_t ms = 0;
            if (m_control.TakeBlackhole(ms))
                m_cutUntil = ms != 0 ? now + ms : 0;
            m_inner.Update(now);
            FlushDue();
        }

        bool Receive(LinkAddress& from, uint8_t* buffer, size_t capacity, size_t& size) override
        {
            while (m_inner.Receive(from, buffer, capacity, size))
            {
                if (!Cut())
                    return true;
                m_stats.cut++;
            }
            return false;
        }

        void Send(const LinkAddress& to, const uint8_t* data, size_t size) override
        {
            m_stats.sent++;
            if (Cut())
            {
                m_stats.cut++;
                return;
            }
            Impairment s = m_control.Get();
            if (s.lossPermyriad != 0 && Next() % 10000 < s.lossPermyriad)
            {
                m_stats.dropped++;
                return;
            }
            if (!s.Active() && m_queue.empty())
            {
                m_inner.Send(to, data, size);
                return;
            }
            int64_t delay = s.delayMs;
            if (s.jitterMs != 0)
                delay += static_cast<int64_t>(Next() % (2 * s.jitterMs + 1)) - s.jitterMs;
            uint64_t due = m_now + static_cast<uint64_t>(std::max<int64_t>(delay, 0));
            if (!s.reorder)
                due = std::max(due, m_lastDue);
            m_lastDue = std::max(m_lastDue, due);
            if (m_queue.size() >= kMaxQueued || m_queuedBytes + size > kMaxQueuedBytes)
            {
                m_stats.overflowed++;
                return;
            }
            Pending p{due, m_order++, to, std::vector<uint8_t>(data, data + size)};
            // Sorted by (due, order); a new datagram is almost always the last.
            auto it = m_queue.end();
            while (it != m_queue.begin() && (it - 1)->due > due)
                --it;
            m_queue.insert(it, std::move(p));
            m_queuedBytes += size;
            m_stats.queued = m_queue.size();
            m_stats.queuedPeak = std::max(m_stats.queuedPeak, m_queue.size());
            FlushDue(); // a zero delay goes out at once
        }

        bool ResolvePeer(uint64_t now, LinkAddress& out) override { return m_inner.ResolvePeer(now, out); }
        void Format(const LinkAddress& address, char* out, size_t size) const override { m_inner.Format(address, out, size); }
        void OnConnected(const LinkAddress& peer) override { m_inner.OnConnected(peer); }
        void OnDisconnected(const LinkAddress& peer) override { m_inner.OnDisconnected(peer); }
        void* WaitHandle() const override { return m_inner.WaitHandle(); }

        // Datagrams still waiting go out now (the endpoint's last Disconnects on Close).
        void FlushAll()
        {
            for (auto& p : m_queue)
                if (!Cut())
                    m_inner.Send(p.to, p.data.data(), p.data.size());
            m_queue.clear();
            m_queuedBytes = 0;
            m_stats.queued = 0;
        }

        bool Cutting() const { return Cut(); }
        const ImpairmentStats& Stats() const { return m_stats; }

    private:
        struct Pending
        {
            uint64_t due;
            uint64_t order;
            LinkAddress to;
            std::vector<uint8_t> data;
        };

        IDatagramLink& m_inner;
        ImpairmentControl& m_control;
        uint32_t m_rng;
        uint64_t m_now = 0;
        uint64_t m_cutUntil = 0;
        uint64_t m_lastDue = 0;
        uint64_t m_order = 0;
        std::deque<Pending> m_queue;
        size_t m_queuedBytes = 0;
        ImpairmentStats m_stats;

        bool Cut() const { return m_cutUntil != 0 && m_now < m_cutUntil; }

        uint32_t Next() // xorshift32
        {
            uint32_t x = m_rng;
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            return m_rng = x;
        }

        void FlushDue()
        {
            while (!m_queue.empty() && m_queue.front().due <= m_now)
            {
                Pending& p = m_queue.front();
                if (!Cut())
                    m_inner.Send(p.to, p.data.data(), p.data.size());
                else
                    m_stats.cut++;
                m_queuedBytes -= p.data.size();
                m_queue.pop_front();
            }
            m_stats.queued = m_queue.size();
        }
    };

    // "75+-25ms 2.00%" for the logs and the status line; "" when nothing is set.
    inline void FormatImpairment(const Impairment& s, char* out, size_t size)
    {
        if (size == 0)
            return;
        out[0] = '\0';
        if (!s.Active())
            return;
        int n = 0;
        if (s.jitterMs != 0)
            n = std::snprintf(out, size, "%u+-%ums", static_cast<unsigned>(s.delayMs), static_cast<unsigned>(s.jitterMs));
        else
            n = std::snprintf(out, size, "%ums", static_cast<unsigned>(s.delayMs));
        if (n > 0 && static_cast<size_t>(n) < size)
            std::snprintf(out + n, size - n, " %u.%02u%%%s", static_cast<unsigned>(s.lossPermyriad / 100),
                          static_cast<unsigned>(s.lossPermyriad % 100), s.reorder ? " reorder" : "");
    }
}
