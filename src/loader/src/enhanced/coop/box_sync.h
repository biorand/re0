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
        };

        // The box here closed. `send` gets this player's change (empty: nothing to send). If a change or a
        // full box arrived while it was open, the result says what the box becomes.
        Result OnLocalClose(const std::vector<Item>& atOpen, const std::vector<Item>& atClose, BoxChange& send)
        {
            send = Diff(atOpen, atClose);
            Result r;
            if (!fullPending_ && pending_.empty())
                return r;
            std::vector<Item> base = fullPending_ ? full_ : RealItems(atOpen);
            for (const BoxChange& c : pending_)
                r.missing += Apply(base, c);
            r.missing += Apply(base, send);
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
        // came before it are in it already.
        Result OnRemoteFull(const std::vector<Item>& full, bool localOpen)
        {
            Result r;
            if (localOpen)
            {
                fullPending_ = true;
                full_ = RealItems(full);
                pending_.clear();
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
        }

    private:
        bool fullPending_ = false;
        std::vector<Item> full_;
        std::vector<BoxChange> pending_;
    };
}
