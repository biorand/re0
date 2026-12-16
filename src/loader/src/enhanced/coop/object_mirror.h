#pragma once

// Co-op: room objects that the other player's action moves (16 Dec 2026, open items day). Pure C++; the glue is
// story_glue.cpp (the object op hooks and ApplyObjectStates).
//
// An Action trigger (examine, item use, door: types 1, 2, 8, 30, 31) runs on the presser's PC only, and its
// effects reach the other PC by state sync. Flags and bags are synced, but the room objects its script moves
// aren't: ch04 T9's bust (obj_move 112/75 over 120 frames, flag 219), bt02 T6's lift (112/85, flag 245),
// pl0b T3 / pl13 T4's turning wall (112/125, flag 240), pl0b T4 / T6's lift (112/87, visibility and position,
// flags 252/253), pl0c T4 / T5's lift (112/88, down and back up) stayed where they were on the other PC until
// that player came into the room again (the room's load-time setup reads the flags). Re-running the setup when
// a flag arrives isn't safe: pl0b T8 / pl13 T11 also clear flag 408 and fade the screen in, ch04 T17 only
// knows the end state.
//
// So the presser's PC sends the object's state after each object op of its own Action run (not a replay or a
// direct playback's tail, which the other PC runs itself): the unit's position (+0x40), rotation (+0x50) and
// the script's hide reason (bit 1 of +0xFC8, ObjInvisibleType / ObjVisibleType). The other PC, in the same room,
// puts its unit there. An animation (one obj_move step a frame) is sent at most every kObjectIntervalMs, and its
// last state a frame after the last step, reliably: the end state always arrives, and it is absolute, so a player
// who came into the room halfway through still ends where the presser's does.

#include "story_format.h"

#include <cstdint>
#include <cstring>
#include <vector>

namespace enhanced::coop::story
{
    // ---- ObjectState (0x20C) ----------------------------------------------------------------------
    //
    // Wire layout (34 bytes):
    //   0x00 u16  room     the arrange list room of the run (a variant's base room: tr1f -> tr07)
    //   0x02 u8   type     arrange type (112: the room objects)
    //   0x03 u8   id
    //   0x04 u8   nth      the nth node with that type and id (ObjPosSetOff, the TypeNo ops); 0 the first
    //   0x05 u8   flags    kObjectHidden: the script's hide reason is set; kObjectCarriesOther: the sender's script
    //                      attached the receiver's character to it (PlayerAddChild 0x30000: pl01 T7's lift takes the
    //                      partner standing on it along), so the receiver's player rides it
    //   0x06 f32  pos[3]
    //   0x12 f32  quat[4]
    inline constexpr uint8_t kObjectHidden = 0x1;
    inline constexpr uint8_t kObjectCarriesOther = 0x2;
    inline constexpr uint32_t kObjectIntervalMs = 100;

    struct ObjectState
    {
        uint16_t room = kNoRoom;
        uint8_t type = 0;
        uint8_t id = 0;
        uint8_t nth = 0;
        uint8_t flags = 0;
        float pos[3] = {};
        float quat[4] = {};

        bool SameObject(const ObjectState& o) const { return room == o.room && type == o.type && id == o.id && nth == o.nth; }
        bool SameState(const ObjectState& o) const
        {
            return SameObject(o) && flags == o.flags && std::memcmp(pos, o.pos, sizeof pos) == 0 && std::memcmp(quat, o.quat, sizeof quat) == 0;
        }
    };
    inline size_t EncodedSize(const ObjectState&) { return 34; }
    inline void Write(Writer& w, const ObjectState& m)
    {
        w.U16(m.room);
        w.U8(m.type);
        w.U8(m.id);
        w.U8(m.nth);
        w.U8(m.flags);
        for (float f : m.pos)
            WriteF32(w, f);
        for (float f : m.quat)
            WriteF32(w, f);
    }
    inline bool Read(Reader& r, ObjectState& m)
    {
        m.room = r.U16();
        m.type = r.U8();
        m.id = r.U8();
        m.nth = r.U8();
        m.flags = r.U8();
        for (float& f : m.pos)
            f = ReadF32(r);
        for (float& f : m.quat)
            f = ReadF32(r);
        return r.Ok() && ValidRoom(m.room) && (m.flags & ~(kObjectHidden | kObjectCarriesOther)) == 0;
    }

    // The sending side: the objects this PC's own Action runs changed, and when each one's state goes out.
    class ObjectMirror
    {
    public:
        // An object op of this PC's own Action run left the object in state s.
        void OnLocalChange(const ObjectState& s)
        {
            for (Entry& e : m_entries)
                if (e.state.SameObject(s))
                {
                    e.state = s;
                    e.pending = !e.hasSent || !e.sent.SameState(s);
                    e.touched = true;
                    return;
                }
            m_entries.push_back({s, {}, false, true, true, 0});
        }

        // Every late frame. A changed object goes out at once the first time, then at most every
        // kObjectIntervalMs while it keeps changing, and its last state once a frame passes without a change.
        // Returns the number of states sent (each added to *sentStates if given).
        int Update(uint32_t nowMs, sync::Outbox& out, std::vector<ObjectState>* sentStates = nullptr)
        {
            int sent = 0;
            for (Entry& e : m_entries)
            {
                if (e.pending && (!e.hasSent || !e.touched || nowMs - e.lastSentMs >= kObjectIntervalMs))
                {
                    Post(out, StoryMessage::ObjectState, e.state);
                    if (sentStates != nullptr)
                        sentStates->push_back(e.state);
                    e.sent = e.state;
                    e.hasSent = true;
                    e.pending = false;
                    e.lastSentMs = nowMs;
                    sent++;
                }
                e.touched = false;
            }
            // Objects at rest for a while are forgotten (a later change goes out at once again).
            std::erase_if(m_entries, [nowMs](const Entry& e) { return !e.pending && nowMs - e.lastSentMs > 5000; });
            return sent;
        }

        void Clear() { m_entries.clear(); }
        size_t Size() const { return m_entries.size(); }

    private:
        struct Entry
        {
            ObjectState state;
            ObjectState sent;
            bool hasSent;
            bool pending;
            bool touched; // changed since the last Update
            uint32_t lastSentMs;
        };
        std::vector<Entry> m_entries;
    };
}
