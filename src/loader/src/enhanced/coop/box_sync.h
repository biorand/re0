#pragma once

// Co-op: one item box for both PCs (16 Dec 2026). The loader's item box (itembox.cpp) is shared by
// both characters, so in a session it is shared by both players: what one player puts in or takes
// out, the other's box gets too. Independent of the game process (test/coop_sync_test.cpp).
//
// What goes over the wire is a change, not the box: the items a closed box lost and gained since it
// was opened (Diff). Both players may have the box open at once; a change that arrives while the box
// here is open waits and is applied when it closes, after this player's own change. The items are
// counted as a multiset, so the two changes merge. Only if both players took the same item does one
// removal find nothing (counted as missing: that item is then in both bags).
//
// The host's whole box (Full) replaces the guest's when the guest joins and after the guest's box was
// replaced by its own load or new game, which asks for it (Request).
//
// Lists here have no fillers and no empty slots; the box's own layout (itembox::Layout) puts the
// fillers back.

#include "../itembox_logic.h"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace enhanced::coop::box
{
    using Item = enhanced::itembox::Item;

    // Sanity limit for a box over the wire; the box never gets near it in play.
    inline constexpr size_t kMaxItems = 512;

    struct BoxChange
    {
        std::vector<Item> removed;
        std::vector<Item> added;
        bool Empty() const { return removed.empty() && added.empty(); }
        bool operator==(const BoxChange&) const = default;
    };

    // The real items of a box's slots: no empty slots, no fillers.
    inline std::vector<Item> RealItems(const std::vector<Item>& slots)
    {
        std::vector<Item> out;
        for (const Item& item : slots)
            if (!item.Empty() && !item.IsFiller())
                out.push_back(item);
        return out;
    }

    // What the box lost and gained between two states (multisets of id and count; order ignored).
    inline BoxChange Diff(const std::vector<Item>& before, const std::vector<Item>& after)
    {
        std::vector<Item> b = RealItems(before);
        std::vector<Item> a = RealItems(after);
        std::vector<bool> used(a.size(), false);
        BoxChange c;
        for (const Item& item : b)
        {
            bool found = false;
            for (size_t i = 0; i < a.size(); i++)
            {
                if (!used[i] && a[i] == item)
                {
                    used[i] = true;
                    found = true;
                    break;
                }
            }
            if (!found)
                c.removed.push_back(item);
        }
        for (size_t i = 0; i < a.size(); i++)
            if (!used[i])
                c.added.push_back(a[i]);
        return c;
    }

    // Applies a change to a box (its slots or its real items). A removed item is matched by id and
    // count, else by id alone (a stack the other box holds with another count); returns how many
    // removals found nothing. The result has no fillers.
    inline int Apply(std::vector<Item>& contents, const BoxChange& c)
    {
        std::vector<Item> items = RealItems(contents);
        int missing = 0;
        for (const Item& r : c.removed)
        {
            auto it = std::find(items.begin(), items.end(), r);
            if (it == items.end())
                it = std::find_if(items.begin(), items.end(), [&](const Item& x) { return x.id == r.id; });
            if (it == items.end())
            {
                missing++;
                continue;
            }
            items.erase(it);
        }
        for (const Item& item : c.added)
            if (item.IsValid() && !item.IsFiller())
                items.push_back(item);
        contents = std::move(items);
        return missing;
    }

    // The waiting part: what arrived while the box here was open.
    class BoxSync
    {
    public:
        struct Result
        {
            bool replace = false;      // set the box to `contents`
            std::vector<Item> contents;
            int missing = 0;           // removals that found nothing
            bool full = false;         // a close that used a full box that came while it was open
        };

        // The box here closed. `send` gets this player's change (empty: nothing to send): since `sent` (what
        // the box held at the last change sent while it was open; null: none was sent, the box at the open). If a
        // change or a full box arrived while it was open, the result says what the box becomes.
        Result OnLocalClose(const std::vector<Item>& atOpen, const std::vector<Item>& atClose, BoxChange& send,
                            const std::vector<Item>* sent = nullptr)
        {
            send = Diff(sent != nullptr ? *sent : atOpen, atClose);
            Result r;
            if (!fullPending_ && pending_.empty())
                return r;
            std::vector<Item> base = fullPending_ ? full_ : RealItems(atOpen);
            for (const BoxChange& c : pending_)
                r.missing += Apply(base, c);
            // A full box has the changes this player sent before it came (BOX-1b, 16 Dec 2026): only the rest goes
            // on it, or a deposit sent while the box was open was in the box twice.
            const std::vector<Item>& since = fullPending_ && sentAtFullValid_ ? sentAtFull_ : atOpen;
            r.missing += Apply(base, Diff(since, atClose));
            r.full = fullPending_;
            r.replace = true;
            r.contents = std::move(base);
            Reset();
            return r;
        }

        // The other player's change. With the box here closed, `current` (its slots) is the box now and
        // the result says what it becomes; with it open, the change waits.
        Result OnRemoteChange(const BoxChange& c, bool localOpen, const std::vector<Item>& current)
        {
            Result r;
            if (localOpen)
            {
                pending_.push_back(c);
                return r;
            }
            r.contents = current;
            r.missing = Apply(r.contents, c);
            r.replace = true;
            return r;
        }

        // The host's whole box (guest only). Replaces the box now, or when it closes: the changes that
        // came before it are in it already, this player's too (`sent`: the box as the last change sent while it was
        // open left it; null: none was sent). One that was still on its way isn't, so the close's result is
        // marked `full` and the glue asks the host for its box again.
        Result OnRemoteFull(const std::vector<Item>& full, bool localOpen, const std::vector<Item>* sent = nullptr)
        {
            Result r;
            if (localOpen)
            {
                fullPending_ = true;
                full_ = RealItems(full);
                pending_.clear();
                sentAtFullValid_ = sent != nullptr;
                if (sent != nullptr)
                    sentAtFull_ = *sent;
                return r;
            }
            r.replace = true;
            r.contents = RealItems(full);
            return r;
        }

        bool Waiting() const { return fullPending_ || !pending_.empty(); }
        void Reset()
        {
            fullPending_ = false;
            full_.clear();
            pending_.clear();
            sentAtFullValid_ = false;
            sentAtFull_.clear();
        }

    private:
        bool fullPending_ = false;
        std::vector<Item> full_;
        bool sentAtFullValid_ = false;
        std::vector<Item> sentAtFull_; // the box as this player's changes sent before the full box left it
        std::vector<BoxChange> pending_;
    };

    // ---- One player at the box at a time (follow-ups, 16 Dec 2026) -------------------------------------------------
    // With both boxes open, both players could take the same item: it was then in both bags. Now the box is one
    // player's at a time, and the host decides. The host takes it at once when the guest doesn't have it; the guest
    // asks the host (a request with a number) and waits, before the box opens, for the answer: Grant, or Busy (the
    // host has it). A player who can't have it gets a short note. The holder gives it back when its box closes (or
    // its typewriter's choice wasn't the box). While the box is open, each change goes across at once, so the other
    // PC's box (closed: the holder has it) is right even if the link drops before the close.
    //
    // A guest asking gets no answer for kAskTimeoutMs (the link is down): no box, and a release goes after the
    // request so a late grant is given back. The lock is forgotten when the session isn't live (a drop, a join):
    // the guest's game is then loaded from the host's record, the box's whole contents included.
    enum class LockMsg : uint8_t
    {
        Request = 3, // guest -> host: this player wants the box (seq)
        Release = 4, // guest -> host: this player is done with it (the request's seq)
        Grant = 5,   // host -> guest: yours (the request's seq)
        Busy = 6,    // host -> guest: the host's player has it (the request's seq)
    };

    enum class Acquire : uint8_t
    {
        Held,    // this player has the box
        Waiting, // the guest's request is out: ask again next frame
        Busy,    // the other player has it (or the host didn't answer): no box now
    };

    class BoxLock
    {
    public:
        static constexpr uint64_t kAskTimeoutMs = 3000;

        struct Send
        {
            LockMsg msg;
            uint16_t seq;
            bool operator==(const Send&) const = default;
        };

        explicit BoxLock(bool host = true) : host_(host) {}
        void SetRole(bool host)
        {
            if (host != host_)
            {
                host_ = host;
                Reset();
            }
        }

        // This player wants the box. The guest polls it every frame while it waits.
        Acquire Try(uint64_t now, std::vector<Send>& out)
        {
            if (host_)
            {
                if (holder_ == Holder::Guest)
                    return Acquire::Busy;
                holder_ = Holder::Host;
                return Acquire::Held;
            }
            switch (state_)
            {
            case State::Held:
                return Acquire::Held;
            case State::Refused:
                state_ = State::None;
                return Acquire::Busy;
            case State::Asking:
                if (now - askedMs_ < kAskTimeoutMs)
                    return Acquire::Waiting;
                out.push_back({LockMsg::Release, seq_}); // a grant still on its way is given back
                state_ = State::None;
                timedOut_ = true;
                return Acquire::Busy;
            case State::None:
                break;
            }
            seq_ = static_cast<uint16_t>(seq_ + 1);
            state_ = State::Asking;
            askedMs_ = now;
            timedOut_ = false;
            out.push_back({LockMsg::Request, seq_});
            return Acquire::Waiting;
        }

        // This player is done with the box (or no longer waits for it).
        void Release(std::vector<Send>& out)
        {
            if (host_)
            {
                if (holder_ == Holder::Host)
                    holder_ = Holder::None;
                return;
            }
            if (state_ == State::Held || state_ == State::Asking)
                out.push_back({LockMsg::Release, seq_});
            state_ = State::None;
        }

        // The other PC's lock message.
        void OnMessage(LockMsg msg, uint16_t seq, std::vector<Send>& out)
        {
            if (host_)
            {
                if (msg == LockMsg::Request)
                {
                    if (holder_ == Holder::Host)
                    {
                        out.push_back({LockMsg::Busy, seq});
                        return;
                    }
                    holder_ = Holder::Guest;
                    guestSeq_ = seq;
                    out.push_back({LockMsg::Grant, seq});
                }
                else if (msg == LockMsg::Release && holder_ == Holder::Guest && seq == guestSeq_)
                    holder_ = Holder::None;
                return;
            }
            if (state_ != State::Asking || seq != seq_)
                return; // an answer to an older request (released already)
            if (msg == LockMsg::Grant)
                state_ = State::Held;
            else if (msg == LockMsg::Busy)
                state_ = State::Refused;
        }

        bool HeldHere() const { return host_ ? holder_ == Holder::Host : state_ == State::Held; }
        bool HeldByOther() const { return host_ && holder_ == Holder::Guest; }
        bool Asking() const { return !host_ && state_ == State::Asking; }
        bool TimedOut() const { return timedOut_; } // the last Busy was no answer, not the host's player
        void Reset()
        {
            holder_ = Holder::None;
            state_ = State::None;
            timedOut_ = false;
        }

    private:
        enum class Holder : uint8_t { None, Host, Guest };
        enum class State : uint8_t { None, Asking, Held, Refused };
        bool host_;
        Holder holder_ = Holder::None; // host
        uint16_t guestSeq_ = 0;        // host: the guest's request that holds it
        State state_ = State::None;    // guest
        uint16_t seq_ = 0;             // guest: its last request
        uint64_t askedMs_ = 0;
        bool timedOut_ = false;
    };
}
