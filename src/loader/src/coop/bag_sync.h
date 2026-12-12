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
//  * A rejected proposal is reported (TakeRejected) so the glue can undo the other half of an
//    exchange (e.g. put the item back into its own bag).
//  * No echo: everything applied is written into the shadow first.

#include "state_hash.h"
#include "sync_format.h"

#include <deque>
#include <optional>
#include <utility>
#include <vector>

namespace biorand::coop::sync
{
    struct BagWrite
    {
        uint8_t character = 0;
        BagData bag; // write words 0..15 to the bag, word 16 to sItem + 0xA0 + character
    };

    struct RejectedProposal
    {
        BagProposal proposal;
    };

    class BagSync
    {
    public:
        // `local` = the character this PC controls (it owns that bag).
        explicit BagSync(net::Character local) : m_local(static_cast<uint8_t>(local)) {}

        bool Owns(uint8_t character) const { return character == m_local; }

        // Adopts the bags without sending (after a load / resync / at connect).
        void Reset(const BagData bags[2])
        {
            for (int c = 0; c < 2; c++)
                m_shadow[c] = bags[c];
            m_pending.clear();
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
                    BagProposal p;
                    p.character = c;
                    p.id = ++m_proposalId;
                    p.baseVersion = m_mirrorVersion;
                    for (uint8_t w = 0; w < kBagWords; w++)
                        if (bags[c].Word(w) != m_shadow[c].Word(w))
                            p.words.push_back(WordChange{w, m_shadow[c].Word(w), bags[c].Word(w)});
                    m_shadow[c] = bags[c];
                    m_pending.push_back(p);
                    Post(out, SyncMessage::BagProposal, p);
                }
                sent = true;
            }
            return sent;
        }

        // A BagState from the owner (we are the non-owner). Returns the bag to write, if any.
        std::optional<BagWrite> OnState(const BagState& s)
        {
            if (Owns(s.character))
                return std::nullopt; // only the owner sends BagStates for its bag
            if (s.proposal != 0)
            {
                while (!m_pending.empty() && m_pending.front().id <= s.proposal)
                {
                    if (m_pending.front().id == s.proposal && s.answer == BagAnswer::Rejected)
                        m_rejected.push_back(RejectedProposal{m_pending.front()});
                    m_pending.pop_front();
                }
            }
            m_mirrorVersion = s.version;
            if (!m_pending.empty())
                return std::nullopt; // wait for the answer to our newest proposal (a newer state)
            if (m_shadow[s.character] == s.bag)
                return std::nullopt;
            m_shadow[s.character] = s.bag;
            return BagWrite{s.character, s.bag};
        }

        // A resync block: take the authority's bag as is (drops our pending proposals: they are
        // reported as rejected so the glue can undo their other half).
        std::optional<BagWrite> OnResync(const BagState& s)
        {
            if (Owns(s.character))
                return std::nullopt;
            for (auto& p : m_pending)
                m_rejected.push_back(RejectedProposal{p});
            m_pending.clear();
            m_mirrorVersion = s.version;
            if (m_shadow[s.character] == s.bag)
                return std::nullopt;
            m_shadow[s.character] = s.bag;
            return BagWrite{s.character, s.bag};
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

        std::vector<RejectedProposal> TakeRejected() { return std::exchange(m_rejected, {}); }
        const BagData& Shadow(uint8_t character) const { return m_shadow[character]; }
        uint64_t Hash(uint8_t character) const { return HashBag(m_shadow[character]); }
        size_t PendingProposals() const { return m_pending.size(); }
        uint32_t Version() const { return m_version; }

    private:
        uint8_t m_local;
        BagData m_shadow[2];
        uint32_t m_version = 0;       // our bag's version
        uint32_t m_mirrorVersion = 0; // the owner's version of the other bag, as last received
        uint32_t m_proposalId = 0;
        std::deque<BagProposal> m_pending;
        std::vector<RejectedProposal> m_rejected;
    };
}
