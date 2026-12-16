#pragma once

// Co-op bag sync (sItem bags: +0x20 Rebecca, +0x60 Billy, 0x40 bytes each, plus the per-character
// byte at sItem + 0xA0 + character). Pure: works on BagData copies handed in each frame.
//
// Rules:
//  * The PC that controls a character owns its bag. ~30 writers touch bags, so both bags are
//    diffed every frame against a shadow.
//  * Owner: a changed bag is sent whole (BagState, version + 1).
//  * Non-owner: mirrors the owner's BagState. A local change to the bag it doesn't own (exchange,
//    give, a script on the wrong PC) becomes a BagProposal: the changed words with their old and new
//    values. The local change stays (optimistic). The owner applies a proposal only if every old
//    word still matches its bag (all or nothing), and always answers with a BagState carrying
//    the proposal id and Accepted/Rejected.
//  * While the non-owner has proposals in flight, owner BagStates that don't answer the newest
//    one are held (not applied), so the optimistic change doesn't flicker; the answer applies.
//    A resync block for the mirrored bag is held the same way: proposals in flight are still
//    delivered and answered (ordered reliable channel), so they are never dropped.
//  * Moves: when both bags change in the same frame, the items that left one bag and arrived in
//    the other (same id and amount: a give or an exchange through 0x5E1D10) are recorded with the
//    proposal as BagMoves, the two halves of one in-game action.
//  * A rejected proposal's moves are compensated once the owner's bag is applied: first retried
//    against that bag (an item given goes to another free slot, an item taken must still be
//    there), as a new proposal, at most kMaxBagRetries times; if that's impossible, our own half
//    is undone (BagUndo: put the given items back into our bag, take the taken ones out). The
//    glue runs a BagUndo with the game's GetItem/SubItem on its own bag, and drops what
//    doesn't fit on the floor; the next diff sends the result (our bag, so it's an owner change).
//    Each action is retried or undone as a whole, so an exchange never duplicates an item.
//    Proposal changes that aren't moves (a script on the wrong PC) are only reported.
//  * No echo: everything applied is written into the shadow first (the retry's optimistic bag too).

#include "state_hash.h"
#include "sync_format.h"

#include <algorithm>
#include <deque>
#include <optional>
#include <utility>
#include <vector>

namespace enhanced::coop::sync
{
    // Bag words (see Co-op "Bags (sItem)"): 0 charId, 1 + 2s / 2 + 2s = slot s id / count
    // (s 0..5 the grid, 6 the personal slot), 15 equipped slot (-1 none), 16 the sItem + 0xA0 byte.
    inline constexpr int kBagSlots = 7;
    inline constexpr int kBagGridSlots = 6;
    inline constexpr int kBagPersonalSlot = 6;
    inline constexpr int32_t kBagFiller = 180; // the second half of a two-slot item
    inline constexpr size_t kBagEquippedWord = 15;
    inline constexpr uint8_t kMaxBagRetries = 3;

    inline int32_t SlotId(const BagData& b, int s) { return static_cast<int32_t>(b.Word(1 + s * 2)); }
    inline int32_t SlotCount(const BagData& b, int s) { return static_cast<int32_t>(b.Word(2 + s * 2)); }
    inline void SetSlot(BagData& b, int s, int32_t id, int32_t count)
    {
        b.SetWord(1 + s * 2, static_cast<uint32_t>(id));
        b.SetWord(2 + s * 2, static_cast<uint32_t>(count));
    }
    inline bool IsItem(int32_t id) { return id != 0 && id != kBagFiller; }

    struct BagWrite
    {
        uint8_t character = 0;
        BagData bag; // write words 0..15 to the bag, word 16 to sItem + 0xA0 + character
    };

    // One item that went between the two bags in one local action, seen from the partner's bag.
    struct BagMove
    {
        int32_t id = 0;
        int32_t count = 0;
        bool toPartner = true;  // true: from our bag into the partner's (give); false: taken from it
        uint8_t slot = 0;       // the partner's slot it went to / came from
        bool whole = true;      // give: into an empty slot (false: onto a stack); take: the slot was emptied
        int32_t stackTo = 0;    // give onto a stack: the stack's count after the original action
        bool twoSlot = false;   // give: a filler (kBagFiller) followed it in slot + 1
        int32_t fillerCount = 0;
        bool operator==(const BagMove&) const = default;
    };

    struct ItemStack
    {
        int32_t id = 0;
        int32_t count = 0;
        bool operator==(const ItemStack&) const = default;
    };

    // Undo our half of a rejected action in our own bag (`character` = the bag we own): remove
    // `remove` first, then add `add` (game GetItem; what doesn't fit goes on the floor).
    struct BagUndo
    {
        uint8_t character = 0;
        uint32_t proposal = 0;
        std::vector<ItemStack> remove;
        std::vector<ItemStack> add;
    };

    enum class BagOutcome : uint8_t
    {
        Dropped, // no moves: nothing of ours to compensate (e.g. a script on the wrong PC)
        Retried, // the moves were sent again as proposal `retry`
        Undone,  // our half was undone (a BagUndo)
    };

    struct RejectedProposal
    {
        BagProposal proposal;
        BagOutcome outcome = BagOutcome::Dropped;
        uint32_t retry = 0;     // Retried: the new proposal's id
        uint8_t attempts = 0;   // retries of this action so far (before this one)
    };

    // The words that differ between two bags, with their old and new values.
    inline std::vector<WordChange> DiffWords(const BagData& before, const BagData& after)
    {
        std::vector<WordChange> words;
        for (uint8_t w = 0; w < kBagWords; w++)
            if (after.Word(w) != before.Word(w))
                words.push_back(WordChange{w, before.Word(w), after.Word(w)});
        return words;
    }

    // The moves of one frame: items that left our bag and arrived in the partner's (same id and
    // amount), and the other way round. Whole slots pair first (same id and count), then amounts
    // (stacks) by id.
    inline std::vector<BagMove> MatchMoves(const BagData& ownBefore, const BagData& ownAfter, const BagData& otherBefore,
                                           const BagData& otherAfter)
    {
        struct Change
        {
            int32_t id, count;
            int slot;
            bool whole;
        };
        auto changes = [](const BagData& a, const BagData& b, std::vector<Change>& lost, std::vector<Change>& gained)
        {
            for (int s = 0; s < kBagSlots; s++)
            {
                int32_t oid = SlotId(a, s), oc = SlotCount(a, s), nid = SlotId(b, s), nc = SlotCount(b, s);
                if (oid == nid)
                {
                    if (!IsItem(oid) || oc == nc)
                        continue;
                    (nc < oc ? lost : gained).push_back(Change{oid, nc < oc ? oc - nc : nc - oc, s, false});
                    continue;
                }
                if (IsItem(oid))
                    lost.push_back(Change{oid, oc, s, true});
                if (IsItem(nid))
                    gained.push_back(Change{nid, nc, s, true});
            }
        };
        std::vector<Change> ownLost, ownGained, otherLost, otherGained;
        changes(ownBefore, ownAfter, ownLost, ownGained);
        changes(otherBefore, otherAfter, otherLost, otherGained);

        auto makeMove = [&](const Change& c, int32_t amount, bool toPartner)
        {
            BagMove m;
            m.id = c.id;
            m.count = amount;
            m.toPartner = toPartner;
            m.slot = static_cast<uint8_t>(c.slot);
            m.whole = c.whole && amount == c.count;
            if (toPartner)
            {
                if (c.whole)
                {
                    m.whole = true;
                    if (c.slot + 1 < kBagGridSlots && SlotId(otherAfter, c.slot + 1) == kBagFiller)
                    {
                        m.twoSlot = true;
                        m.fillerCount = SlotCount(otherAfter, c.slot + 1);
                    }
                }
                else
                    m.stackTo = SlotCount(otherAfter, c.slot);
            }
            return m;
        };

        std::vector<BagMove> moves;
        // other side gained what we lost (give), other side lost what we gained (take)
        for (int pass = 0; pass < 2; pass++)
            for (int dir = 0; dir < 2; dir++)
            {
                bool toPartner = dir == 0;
                auto& partner = toPartner ? otherGained : otherLost;
                auto& own = toPartner ? ownLost : ownGained;
                for (auto& p : partner)
                {
                    if (p.count < 0 || (pass == 1 && p.count == 0))
                        continue;
                    for (auto& o : own)
                    {
                        if (o.id != p.id || o.count < 0)
                            continue;
                        if (pass == 0)
                        {
                            // whole slots: the same item, same amount
                            if (!p.whole || !o.whole || o.count != p.count)
                                continue;
                            moves.push_back(makeMove(p, p.count, toPartner));
                            o.count = p.count = -1; // used
                            break;
                        }
                        // amounts (stacks): as much as both sides account for
                        int32_t amount = std::min(o.count, p.count);
                        if (amount <= 0)
                            continue;
                        moves.push_back(makeMove(p, amount, toPartner));
                        o.count -= amount;
                        p.count -= amount;
                        if (o.count == 0)
                            o.count = -1;
                        if (p.count == 0)
                        {
                            p.count = -1;
                            break;
                        }
                    }
                }
            }
        return moves;
    }

    // Replays moves on the owner's current bag the way the game placed them in the original
    // action. False (bag unchanged) when an item taken isn't there as it was, or a given item
    // has no room.
    inline bool PlaceMoves(BagData& bag, const std::vector<BagMove>& moves)
    {
        BagData b = bag;
        auto candidates = [](uint8_t slot)
        {
            std::vector<int> order;
            if (slot == kBagPersonalSlot)
                order.push_back(kBagPersonalSlot);
            else
            {
                order.push_back(slot);
                for (int s = 0; s < kBagGridSlots; s++)
                    if (s != slot)
                        order.push_back(s);
            }
            return order;
        };
        auto clear = [&](int s)
        {
            SetSlot(b, s, 0, 0);
            if (s + 1 < kBagGridSlots && SlotId(b, s + 1) == kBagFiller)
                SetSlot(b, s + 1, 0, 0);
            if (static_cast<int32_t>(b.Word(kBagEquippedWord)) == s)
                b.SetWord(kBagEquippedWord, 0xFFFFFFFFu);
        };
        // Takes first: they may free the slot a given item goes to (an exchange).
        for (const auto& m : moves)
        {
            if (m.toPartner)
                continue;
            bool done = false;
            for (int s : candidates(m.slot))
            {
                int32_t id = SlotId(b, s), count = SlotCount(b, s);
                if (id != m.id || (m.whole ? count != m.count : count < m.count))
                    continue;
                if (m.whole || count == m.count)
                    clear(s);
                else
                    SetSlot(b, s, id, count - m.count);
                done = true;
                break;
            }
            if (!done)
                return false;
        }
        for (const auto& m : moves)
        {
            if (!m.toPartner)
                continue;
            bool done = false;
            if (!m.whole)
                for (int s : candidates(m.slot))
                    if (SlotId(b, s) == m.id && SlotCount(b, s) + m.count <= m.stackTo)
                    {
                        SetSlot(b, s, m.id, SlotCount(b, s) + m.count);
                        done = true;
                        break;
                    }
            if (!done)
                for (int s : candidates(m.slot))
                {
                    if (SlotId(b, s) != 0)
                        continue;
                    if (m.twoSlot)
                    {
                        // the same column as the original (s and s + 1 in one row)
                        if (s % 2 != m.slot % 2 || s + 1 >= kBagGridSlots || SlotId(b, s + 1) != 0)
                            continue;
                        SetSlot(b, s + 1, kBagFiller, m.fillerCount);
                    }
                    SetSlot(b, s, m.id, m.count);
                    done = true;
                    break;
                }
            if (!done)
                return false;
        }
        bag = b;
        return true;
    }

    class BagSync
    {
    public:
        // `local` = the character this PC controls (it owns that bag).
        explicit BagSync(net::Character local) : m_local(static_cast<uint8_t>(local)) {}

        bool Owns(uint8_t character) const { return character == m_local; }

        // The players swapped characters (swap.h): each bag stays with its character and its owner changes. Only with
        // nothing in flight (the caller checks Idle on both PCs first): our version becomes the mirrored one and back,
        // so both PCs count the same versions on.
        bool Idle() const { return m_pending.empty() && m_awaiting.empty(); }
        bool SwapOwner()
        {
            if (!Idle())
                return false;
            m_local = static_cast<uint8_t>(1 - m_local);
            std::swap(m_version, m_mirrorVersion);
            return true;
        }

        // Adopts the bags without sending (after a load / resync / at connect).
        void Reset(const BagData bags[2])
        {
            for (int c = 0; c < 2; c++)
                m_shadow[c] = bags[c];
            m_pending.clear();
            m_awaiting.clear();
        }

        // Owner: send our bag now (on connect), whether it changed or not.
        void SendOwned(Outbox& out)
        {
            BagState s;
            s.character = m_local;
            s.version = m_version;
            s.bag = m_shadow[m_local];
            Post(out, SyncMessage::BagState, s);
        }

        // Diffs both bags. Returns true if anything was sent.
        bool OnLocalFrame(const BagData bags[2], Outbox& out)
        {
            uint8_t other = static_cast<uint8_t>(1 - m_local);
            std::vector<BagMove> moves;
            if (!(bags[other] == m_shadow[other]) && !(bags[m_local] == m_shadow[m_local]))
                moves = MatchMoves(m_shadow[m_local], bags[m_local], m_shadow[other], bags[other]);
            bool sent = false;
            for (uint8_t c = 0; c < 2; c++)
            {
                if (bags[c] == m_shadow[c])
                    continue;
                if (Owns(c))
                {
                    m_shadow[c] = bags[c];
                    m_version++;
                    SendOwned(out);
                }
                else
                {
                    Propose(c, DiffWords(m_shadow[c], bags[c]), std::move(moves), 0, out);
                    m_shadow[c] = bags[c];
                }
                sent = true;
            }
            return sent;
        }

        // A BagState from the owner (we are the non-owner). Returns the bag to write, if any
        // (the owner's, or the owner's with a retry of rejected moves on top). May send a retry.
        std::optional<BagWrite> OnState(const BagState& s, Outbox& out)
        {
            if (Owns(s.character))
                return std::nullopt; // only the owner sends BagStates for its bag
            if (s.proposal != 0)
            {
                while (!m_pending.empty() && m_pending.front().proposal.id <= s.proposal)
                {
                    if (m_pending.front().proposal.id == s.proposal && s.answer == BagAnswer::Rejected)
                        m_awaiting.push_back(std::move(m_pending.front()));
                    m_pending.pop_front();
                }
            }
            return Adopt(s, out);
        }

        // A resync block for the bag we mirror: the authority's bag. Held like any BagState while
        // our proposals are in flight: the owner gets them after this block and answers each.
        std::optional<BagWrite> OnResync(const BagState& s, Outbox& out)
        {
            if (Owns(s.character))
                return std::nullopt;
            return Adopt(s, out);
        }

        // A BagProposal for our bag. Returns the bag to write if accepted; always answers.
        std::optional<BagWrite> OnProposal(const BagProposal& p, Outbox& out)
        {
            if (!Owns(p.character))
                return std::nullopt;
            BagData& bag = m_shadow[p.character];
            bool ok = true;
            for (const auto& w : p.words)
                ok = ok && bag.Word(w.word) == w.oldValue;
            BagState s;
            s.character = p.character;
            s.proposal = p.id;
            s.answer = ok ? BagAnswer::Accepted : BagAnswer::Rejected;
            std::optional<BagWrite> write;
            if (ok)
            {
                for (const auto& w : p.words)
                    bag.SetWord(w.word, w.newValue);
                m_version++;
                write = BagWrite{p.character, bag};
            }
            s.version = m_version;
            s.bag = bag;
            Post(out, SyncMessage::BagState, s);
            return write;
        }

        // Owner: our bag as a BagState (resync block payload).
        BagState MakeState(uint8_t character) const
        {
            BagState s;
            s.character = character;
            s.version = Owns(character) ? m_version : m_mirrorVersion;
            s.bag = m_shadow[character];
            return s;
        }

        // Rejected proposals and what was done about them (for the log).
        std::vector<RejectedProposal> TakeRejected() { return std::exchange(m_rejected, {}); }
        // Our halves to undo in our own bag.
        std::vector<BagUndo> TakeUndos() { return std::exchange(m_undos, {}); }
        const BagData& Shadow(uint8_t character) const { return m_shadow[character]; }
        uint64_t Hash(uint8_t character) const { return HashBag(m_shadow[character]); }
        size_t PendingProposals() const { return m_pending.size(); }
        uint32_t Version() const { return m_version; }

    private:
        struct Pending
        {
            BagProposal proposal;
            std::vector<BagMove> moves;
            uint8_t attempts = 0; // retries before this proposal
        };

        void Propose(uint8_t c, std::vector<WordChange> words, std::vector<BagMove> moves, uint8_t attempts, Outbox& out)
        {
            Pending p;
            p.proposal.character = c;
            p.proposal.id = ++m_proposalId;
            p.proposal.baseVersion = m_mirrorVersion;
            p.proposal.words = std::move(words);
            p.moves = std::move(moves);
            p.attempts = attempts;
            Post(out, SyncMessage::BagProposal, p.proposal);
            m_pending.push_back(std::move(p));
        }

        std::optional<BagWrite> Adopt(const BagState& s, Outbox& out)
        {
            m_mirrorVersion = s.version;
            if (!m_pending.empty())
                return std::nullopt; // wait for the answer to our newest proposal (a newer state)
            BagData bag = s.bag;
            Compensate(s.character, bag, out);
            if (m_shadow[s.character] == bag)
                return std::nullopt;
            m_shadow[s.character] = bag;
            return BagWrite{s.character, bag};
        }

        // The owner's bag `bag` is about to be applied with nothing in flight: retry or undo the
        // moves of every rejected proposal. A retry is put on `bag` (optimistic) and proposed.
        void Compensate(uint8_t c, BagData& bag, Outbox& out)
        {
            if (m_awaiting.empty())
                return;
            BagData base = bag;
            std::vector<BagMove> retried;
            uint8_t attempts = 0;
            size_t first = m_rejected.size();
            for (auto& a : std::exchange(m_awaiting, {}))
            {
                RejectedProposal r;
                r.proposal = a.proposal;
                r.attempts = a.attempts;
                if (!a.moves.empty())
                {
                    if (a.attempts < kMaxBagRetries && PlaceMoves(bag, a.moves))
                    {
                        retried.insert(retried.end(), a.moves.begin(), a.moves.end());
                        attempts = std::max(attempts, static_cast<uint8_t>(a.attempts + 1));
                        r.outcome = BagOutcome::Retried;
                    }
                    else
                    {
                        BagUndo u;
                        u.character = m_local;
                        u.proposal = a.proposal.id;
                        for (const auto& m : a.moves)
                            (m.toPartner ? u.add : u.remove).push_back(ItemStack{m.id, m.count});
                        m_undos.push_back(std::move(u));
                        r.outcome = BagOutcome::Undone;
                    }
                }
                m_rejected.push_back(std::move(r));
            }
            if (retried.empty())
                return;
            Propose(c, DiffWords(base, bag), std::move(retried), attempts, out);
            for (size_t i = first; i < m_rejected.size(); i++)
                if (m_rejected[i].outcome == BagOutcome::Retried)
                    m_rejected[i].retry = m_proposalId;
        }

        uint8_t m_local;
        BagData m_shadow[2];
        uint32_t m_version = 0;       // our bag's version
        uint32_t m_mirrorVersion = 0; // the owner's version of the other bag, as last received
        uint32_t m_proposalId = 0;
        std::deque<Pending> m_pending;
        std::vector<Pending> m_awaiting; // rejected, compensated when the owner's bag applies
        std::vector<RejectedProposal> m_rejected;
        std::vector<BagUndo> m_undos;
    };
}
