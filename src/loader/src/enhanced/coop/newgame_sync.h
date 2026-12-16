// Co-op M14 (issue #139): one game after another in the same session, and the opening on both PCs.
//
// * Between games: when a game ends on a PC (game over, quit to the title, the ending), its shared
//   state session ends with it (BetweenGames). The next game joins again: by the host's save record
//   (a loaded game, or a guest that isn't on its title), or by NewGameFollow.
// * NewGameFollow: the host's New Game is offered to the guest (NewGame). A guest on its title screen
//   starts the same new game itself (difficulty included) and acks it, so both play the opening
//   (the intro movie and the "door to safety" caption) together, and both sessions start from two
//   fresh games at their first playable frame, with no save record and no reload. A guest that
//   can't (not on its title) says so, and the host sends its save record as before.
// * OpeningSkipVote: during that opening, Esc is a skip vote, as in a synced cutscene (story_sync.h's
//   EventBarrier): the skip happens when both voted, or 5 s after the host voted alone. The host
//   decides and sends "skip now"; each PC then presses Esc itself. Round by round (the movie, then
//   the caption).
//
// Pure logic, no game access; driven by sync_glue.cpp and story_glue.cpp. Tests: coop_sync_test.

#pragma once

#include "sync_format.h"

#include <cstdint>
#include <string>

namespace enhanced::coop::sync
{
    // A game ended on this PC (it is on the title screen with a running session that isn't the
    // guest's own join load, which also passes through the title): the session must end.
    inline bool BetweenGames(bool onTitle, bool sessionRunning, bool guestJoinLoading)
    {
        return onTitle && sessionRunning && !guestJoinLoading;
    }

    // The save slot a join load borrowed (the host's record in the guest's spare slot's mirror) goes
    // back once that load is over: the game area again after the load left it, or at once when no
    // load is pending. Checked every frame while a slot is borrowed, whatever the session state: a
    // session that ends mid-load must not leave the host's record where the next save writes it.
    inline bool BorrowedSlotReturns(bool borrowed, bool loadPending, bool loadSawOtherArea, bool inGame)
    {
        return borrowed && inGame && (!loadPending || loadSawOtherArea);
    }

    // The guest never writes the save file (sync_glue.cpp's save guard), except the Options menu's own save: op 3
    // (save) for slot 0x15, which writes this PC's options (control type, subtitles, brightness...) into the file with
    // the mirror's 20 slots as they are. Refusing it made the game say "Failed to save" and forget the options at the
    // next start. It is still refused when the mirror may not be this PC's file: a join load borrowed a slot (the
    // host's record is in it), or both instances share one data0.bin (the one-PC test rig: UDP to the loopback, where
    // the guest's mirror may be older than the host's saves). A mirror never read from the file needs no rule: the
    // game's own owner check (0x612600) refuses it.
    inline constexpr int32_t kSaveOpSave = 3;
    inline constexpr int32_t kSaveSlotOptions = 0x15;

    inline bool GuestMayWriteSave(int32_t op, int32_t slot, bool slotBorrowed, bool saveFileShared)
    {
        return op == kSaveOpSave && slot == kSaveSlotOptions && !slotBorrowed && !saveFileShared;
    }

    // The save guard's verdict for one op of the save manager at its first step (sync_glue.cpp's RefusedSaveOp; the
    // dispatch's calls of execCreate, execDestroy and execSave are hooked). Later steps of an op always run.
    enum class SaveExec : uint8_t
    {
        Create,  // op 1: a new, empty file
        Destroy, // op 2: deletes the file
        Save,    // ops 3, 4: a slot, a copy, the system data (0x15) or all slots (0x18)
    };
    struct SaveOpQuery
    {
        SaveExec exec = SaveExec::Save;
        int32_t op = 0, slot = 0;
        bool firstStep = true;         // the op's first step (+0x08 == 1)
        bool session = false;          // a co-op session
        bool guest = false;            // this PC is the session's guest
        int saveSlotOnly = -1;         // the test switch save_slot_only (0-based), -1 off (and off with save_file)
        bool typewriter = false;       // a co-op typewriter's save screen is open, after its read of the file
        bool typewriterCreate = false; // that typewriter's read found no file and asked for a new one
        bool slotBorrowed = false;     // a join load borrowed a slot (the host's record is in the mirror)
        bool fileShared = false;       // both instances use one data0.bin (the one-PC rig)
        bool fileMissing = false;      // a read of this PC's file said there is none
    };
    enum class SaveVerdict : uint8_t
    {
        Run,                // as the game does
        RefuseTestSlot,     // save_slot_only: another slot, or a new or deleted file
        SkipSystemData,     // a co-op typewriter save's system data (type 0x15): not written, reported done
        GuestTypewriter,    // the guest's typewriter save of one slot, to its own file
        GuestCreate,        // the guest's typewriter found no file: its new file
        GuestOptionsCreate, // the guest's Options save with no file yet: the new file instead (it holds the options)
        GuestOptions,       // the guest's Options save into its own file
        Refuse,             // the guest never writes otherwise (result 5, the game's own failure)
    };

    inline SaveVerdict DecideSaveOp(const SaveOpQuery& q)
    {
        if (!q.firstStep)
            return SaveVerdict::Run;
        if (q.saveSlotOnly >= 0 && (q.exec != SaveExec::Save || (q.slot >= 0 && q.slot < 20 && q.slot != q.saveSlotOnly)))
            return SaveVerdict::RefuseTestSlot;
        if (q.session && q.exec == SaveExec::Save && q.slot == kSaveSlotOptions && q.typewriter)
            return SaveVerdict::SkipSystemData;
        if (q.guest && q.exec == SaveExec::Save && q.typewriter)
            return SaveVerdict::GuestTypewriter;
        if (q.guest && q.exec == SaveExec::Create && q.typewriterCreate && !q.fileShared)
            return SaveVerdict::GuestCreate;
        if (!q.guest)
            return SaveVerdict::Run;
        if (q.exec == SaveExec::Save && q.op == kSaveOpSave && q.slot == kSaveSlotOptions && q.fileMissing && !q.fileShared && !q.slotBorrowed)
            return SaveVerdict::GuestOptionsCreate;
        if (q.exec == SaveExec::Save && GuestMayWriteSave(q.op, q.slot, q.slotBorrowed, q.fileShared))
            return SaveVerdict::GuestOptions;
        return SaveVerdict::Refuse;
    }

    // A typewriter's read of the save file found none (result 3): a new file is made first where this PC owns its file:
    // always on the host, on the guest only when its file isn't the host's too (the one-PC rig: the host's file).
    inline bool TypewriterCreatesFile(int32_t readResult, bool guest, bool fileShared)
    {
        return readResult == 3 && (!guest || !fileShared);
    }

    // Whether a guest's UDP peer address is this PC (127.x.x.x, localhost or ::1): both instances then use the same
    // Steam account's data0.bin.
    inline bool IsLoopbackPeer(const char* address)
    {
        if (address == nullptr)
            return false;
        auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
        auto starts = [&](const char* prefix) {
            for (size_t i = 0; prefix[i] != '\0'; i++)
                if (lower(address[i]) != prefix[i])
                    return false;
            return true;
        };
        auto is = [&](const char* name) { return starts(name) && (address[std::char_traits<char>::length(name)] == '\0' ||
                                                                  address[std::char_traits<char>::length(name)] == ':'); };
        return starts("127.") || is("localhost") || is("::1") || is("[::1]");
    }

    enum class FollowStage : uint8_t
    {
        None,        // no new game in progress (or a loaded game: the save record joins)
        Offered,     // host: NewGame sent, no answer yet
        Following,   // both: the guest follows this new game; the opening plays until the first playable frame
        Refused,     // host: the guest can't follow; its save record will join it
        Started,     // both: the session started from the followed new game (the opening is over)
    };

    class NewGameFollow
    {
    public:
        explicit NewGameFollow(Player self = Player::Host) : m_self(self) {}

        FollowStage Stage() const { return m_stage; }
        uint32_t Serial() const { return m_serial; }
        bool InOpening() const { return m_stage == FollowStage::Following || (m_self == Player::Host && m_stage == FollowStage::Offered); }

        // Host: a New Game just started here (area aInGameStart, mode 0).
        void OnHostNewGame(uint8_t difficulty, Outbox& out)
        {
            m_serial++;
            m_stage = FollowStage::Offered;
            Post(out, SyncMessage::NewGame, NewGame{m_serial, difficulty});
        }

        // Host: a Load Game starts here (M19, caption_sync.h LoadFollow): the next serial of this session's game
        // starts (one counter for new games and loads), and no new game is in progress.
        uint32_t NextLoadSerial()
        {
            m_stage = FollowStage::None;
            return ++m_serial;
        }

        // Host: the guest's answer. Stale answers (an older new game) are ignored.
        void OnAck(const NewGameAck& a)
        {
            if (m_self != Player::Host || a.serial != m_serial || m_stage != FollowStage::Offered)
                return;
            m_stage = a.following ? FollowStage::Following : FollowStage::Refused;
        }

        // Host, at the first playable frame of the new game: true = start the session without a save
        // record (the guest plays the same fresh game). An answer still missing counts as a refusal.
        bool HostStartsWithoutRecord()
        {
            bool follow = m_stage == FollowStage::Following;
            m_stage = follow ? FollowStage::Started : FollowStage::None;
            return follow;
        }

        // Guest: the host's NewGame. `canStart` = on the title screen with no game or load running.
        // Returns true when the guest must start the new game now (the ack is queued either way).
        bool OnNewGame(const NewGame& m, bool canStart, Outbox& out)
        {
            if (m_self != Player::Guest)
                return false;
            m_serial = m.serial;
            m_stage = canStart ? FollowStage::Following : FollowStage::None;
            Post(out, SyncMessage::NewGameAck, NewGameAck{m.serial, static_cast<uint8_t>(canStart ? 1 : 0)});
            return canStart;
        }

        // Guest, at the first playable frame: true = start the session from this fresh game.
        bool GuestStartsWithoutRecord()
        {
            if (m_self != Player::Guest || m_stage != FollowStage::Following)
                return false;
            m_stage = FollowStage::Started;
            return true;
        }

        // Back on the title, a disconnect: whatever was in progress is over.
        void Reset() { m_stage = FollowStage::None; }

    private:
        Player m_self;
        FollowStage m_stage = FollowStage::None;
        uint32_t m_serial = 0;
    };

    enum class OpeningSkipAction : uint8_t
    {
        None,
        PressEsc,    // skip here now (the vote passed)
    };

    class OpeningSkipVote
    {
    public:
        static constexpr uint32_t kHostAloneMs = 5000;

        explicit OpeningSkipVote(Player self = Player::Host) : m_self(self) {}

        bool Voted(Player p) const { return p == m_self ? m_localVoted : m_peerVoted; }
        uint8_t Round() const { return m_round; }

        void Reset(uint32_t serial)
        {
            m_serial = serial;
            m_round = 0;
            m_localVoted = m_peerVoted = false;
        }

        // This player pressed Esc (or Start/Back) in the opening.
        OpeningSkipAction OnLocalVote(uint32_t now, Outbox& out)
        {
            if (m_localVoted)
                return OpeningSkipAction::None;
            m_localVoted = true;
            m_votedAtMs = now;
            if (m_self == Player::Host && m_peerVoted)
                return Pass(out);
            Post(out, SyncMessage::OpeningSkip, OpeningSkip{m_serial, OpeningSkipKind::Vote, m_round});
            return OpeningSkipAction::None;
        }

        OpeningSkipAction OnRemote(const OpeningSkip& m, Outbox& out)
        {
            if (m.serial != m_serial || m.round != m_round)
                return OpeningSkipAction::None;
            if (m.kind == OpeningSkipKind::Skip)
            {
                if (m_self != Player::Guest)
                    return OpeningSkipAction::None;
                NextRound();
                return OpeningSkipAction::PressEsc;
            }
            m_peerVoted = true;
            if (m_self == Player::Host && m_localVoted)
                return Pass(out);
            return OpeningSkipAction::None;
        }

        // Host: its vote alone passes after kHostAloneMs.
        OpeningSkipAction Update(uint32_t now, Outbox& out)
        {
            if (m_self == Player::Host && m_localVoted && static_cast<int32_t>(now - m_votedAtMs) >= static_cast<int32_t>(kHostAloneMs))
                return Pass(out);
            return OpeningSkipAction::None;
        }

    private:
        OpeningSkipAction Pass(Outbox& out)
        {
            Post(out, SyncMessage::OpeningSkip, OpeningSkip{m_serial, OpeningSkipKind::Skip, m_round});
            NextRound();
            return OpeningSkipAction::PressEsc;
        }
        void NextRound()
        {
            m_round++;
            m_localVoted = m_peerVoted = false;
        }

        Player m_self;
        uint32_t m_serial = 0;
        uint8_t m_round = 0;
        bool m_localVoted = false;
        bool m_peerVoted = false;
        uint32_t m_votedAtMs = 0;
    };
    // Review O1: a skip of the opening that this PC's game didn't take. The opening's movie (mt00, played
    // by aInGameStart) ignores Esc during its fade-in, and the host, having skipped, has left the opening:
    // no other decision comes, and this player's Esc would only vote. After a passed vote, while this game
    // is still in the opening, Esc is pressed again once a second (as story_glue does for demos and
    // movies), and this player's own Esc skips directly.
    class OpeningSkipRetry
    {
    public:
        static constexpr uint32_t kIntervalMs = 1000;
        // 30 s: at ~5 fps (second PC acceptance, 16 Dec 2026) a fade-in that ignores Esc lasted ~10 s of a
        // demo; while the opening still plays, an Esc only skips it.
        static constexpr int kPresses = 30;

        // The vote passed and Esc was pressed here.
        void OnSkip(uint32_t now)
        {
            m_left = kPresses;
            m_nextMs = now + kIntervalMs;
        }
        // The skip decided, and this game may still be in the opening (its own Esc skips directly).
        bool Active() const { return m_left > 0; }
        // Every frame: true = press Esc again now. `inOpening`: this game still plays the opening.
        bool Due(uint32_t now, bool inOpening)
        {
            if (!inOpening)
                m_left = 0;
            if (m_left <= 0 || static_cast<int32_t>(now - m_nextMs) < 0)
                return false;
            m_left--;
            m_nextMs = now + kIntervalMs;
            return true;
        }
        void Reset() { m_left = 0; }

    private:
        int m_left = 0;
        uint32_t m_nextMs = 0;
    };
}
