// Co-op through Steam invites (#176): invite.h (lobby data, the guest's and the host's join logic, the
// join freeze handshake, the guest's title screen) and the JoinSignal messages of sync_format.h.

#include "enhanced/coop/invite.h"

#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace
{
    int g_failures = 0;

    void Check(bool cond, const char* expr, int line)
    {
        if (!cond)
        {
            std::fprintf(stderr, "FAIL (line %d): %s\n", line, expr);
            ++g_failures;
        }
    }
}

#define CHECK(expr) Check(static_cast<bool>(expr), #expr, __LINE__)

using namespace enhanced::coop;
using namespace enhanced::coop::invite;

namespace
{
    constexpr uint64_t kHostId = 76561198000000001ull;
    constexpr uint64_t kGuestId = 76561198000000002ull;
    constexpr uint64_t kOtherId = 76561198000000003ull;
    constexpr uint64_t kLobby = 109775240000000001ull;
    const char* kLoader = "dll-1234abcd";
    constexpr uint32_t kProto = 7;

    LobbyInfo GoodLobby()
    {
        std::map<std::string, std::string> kv;
        for (auto& [k, v] : LobbyData(kHostId, kLoader, kProto))
            kv[k] = v;
        return ReadLobby([&](const char* key) -> const char* {
            auto it = kv.find(key);
            return it == kv.end() ? nullptr : it->second.c_str();
        });
    }

    void TestLobbyData()
    {
        LobbyInfo info = GoodLobby();
        CHECK(info.marker && info.host == kHostId && info.loader == kLoader && info.protocol == kProto && info.udp.empty());
        CHECK(CheckLobby(info, kLoader, kProto, true) == LobbyCheck::Ok);
        CHECK(CheckLobby(info, "dll-00000000", kProto, true) == LobbyCheck::LoaderMismatch);
        CHECK(CheckLobby(info, kLoader, kProto + 1, true) == LobbyCheck::ProtocolMismatch);
        CHECK(CheckLobby(info, kLoader, kProto, false) == LobbyCheck::NoHost); // local lobbies need udp=
        LobbyInfo none = ReadLobby([](const char*) -> const char* { return nullptr; });
        CHECK(!none.marker && CheckLobby(none, kLoader, kProto, true) == LobbyCheck::NotEnhanced);
        LobbyInfo empty = ReadLobby([](const char*) -> const char* { return ""; });
        CHECK(CheckLobby(empty, kLoader, kProto, true) == LobbyCheck::NotEnhanced);
        // A lobby of the game's own MT Framework code (other keys only).
        LobbyInfo mt = ReadLobby([](const char* k) -> const char* { return std::strcmp(k, "SlotPublicMax") == 0 ? "4" : ""; });
        CHECK(CheckLobby(mt, kLoader, kProto, true) == LobbyCheck::NotEnhanced);
        // Local (UDP) lobbies.
        std::map<std::string, std::string> kv;
        for (auto& [k, v] : LobbyData(0, kLoader, kProto, "127.0.0.1:27350", "A"))
            kv[k] = v;
        LobbyInfo local = ReadLobby([&](const char* key) -> const char* {
            auto it = kv.find(key);
            return it == kv.end() ? nullptr : it->second.c_str();
        });
        CHECK(local.udp == "127.0.0.1:27350" && local.name == "A" && local.host == 0);
        CHECK(CheckLobby(local, kLoader, kProto, false) == LobbyCheck::Ok);
        CHECK(CheckLobby(local, kLoader, kProto, true) == LobbyCheck::NoHost);
        // Bad numbers.
        CHECK(ParseU64("12x") == 0 && ParseU64("") == 0 && ParseU64(nullptr) == 0 && ParseU64("42") == 42);
    }

    void TestConnectLobby()
    {
        CHECK(ParseConnectLobby({"re0hd.exe"}) == 0);
        CHECK(ParseConnectLobby({"re0hd.exe", "+connect_lobby", "109775240000000001"}) == kLobby);
        CHECK(ParseConnectLobby({"re0hd.exe", "+connect_lobby"}) == 0);
        CHECK(ParseConnectLobby({"re0hd.exe", "+connect_lobby", "abc"}) == 0);
        CHECK(ParseConnectLobby({"re0hd.exe", "--host", "+connect_lobby", "5", "+connect_lobby", "6"}) == 6);
    }

    void TestNames()
    {
        CHECK(SanitizeName("Ted", "Player") == "Ted");
        CHECK(SanitizeName("", "Player") == "Player");
        CHECK(SanitizeName("\xE3\x83\x86\xE3\x83\x83\xE3\x83\x89", "Player") == "Player"); // all non-ASCII
        CHECK(SanitizeName("Ted \xC3\xA9 <RGB 1>", "P") == "Ted (RGB 1)");
        CHECK(SanitizeName("  a\tb  ", "P") == "ab");
        CHECK(SanitizeName("abcdefghijklmnopqrstuvwxyz0123", "P").size() == 24);
        char a[8], b[8], c[8];
        RedactId(kHostId, a);
        RedactId(kHostId, b);
        RedactId(kGuestId, c);
        CHECK(std::strcmp(a, b) == 0 && std::strcmp(a, c) != 0 && a[0] == '#' && std::strlen(a) == 5);
        CHECK(std::strstr(a, "7656") == nullptr);
        CHECK(ParseMemberState(MemberStateText(MemberState::Declined)) == MemberState::Declined);
        CHECK(ParseMemberState(MemberStateText(MemberState::Joining)) == MemberState::Joining);
        CHECK(ParseMemberState(MemberStateText(MemberState::Mismatch)) == MemberState::Mismatch);
        CHECK(ParseMemberState(MemberStateText(MemberState::Busy)) == MemberState::Busy);
        CHECK(ParseMemberState("") == MemberState::None && ParseMemberState("x") == MemberState::None);
    }

    // The request arrives on the title screen: enter, check, connect, live.
    void TestGuestAtTitle()
    {
        GuestJoin g;
        GuestContext title;
        auto o = g.OnRequest(kLobby, kHostId, title, 1000);
        CHECK(o.enterLobby && o.box == Box::Joining && g.Stage() == GuestStage::Entering);
        // The game's own handler reports the same request: ignored.
        o = g.OnRequest(kLobby, kHostId, title, 1100);
        CHECK(!o.enterLobby && o.box == Box::None && g.Stage() == GuestStage::Entering);
        // A LobbyEnter for another lobby is ignored.
        o = g.OnLobbyEntered(kLobby + 1, EnterResponse::Ok, false, GoodLobby(), kLoader, kProto, true, title, 1200);
        CHECK(!o.connect && g.Stage() == GuestStage::Entering);
        o = g.OnLobbyEntered(kLobby, EnterResponse::Ok, false, GoodLobby(), kLoader, kProto, true, title, 1300);
        CHECK(o.connect && !o.ask && !o.goTitle && o.setMemberState && o.memberState == MemberState::Joining);
        CHECK(g.Stage() == GuestStage::Connecting && g.Info().host == kHostId);
        o = g.OnConnected(2000);
        CHECK(g.Stage() == GuestStage::Connected);
        // Connected: a second invite is refused, nothing else changes.
        GuestContext live;
        live.sessionConnected = true;
        o = g.OnRequest(kLobby + 7, kOtherId, live, 9000);
        CHECK(!o.enterLobby && o.box == Box::Busy && g.Stage() == GuestStage::Connected && g.Lobby() == kLobby);
        // The session ends: a new request works again.
        o = g.OnSessionEnded();
        CHECK(o.leaveLobby && g.Stage() == GuestStage::Idle);
        o = g.OnRequest(kLobby + 7, kOtherId, title, 20000);
        CHECK(o.enterLobby && g.Lobby() == kLobby + 7);
    }

    // In a game of its own: Yes/No first; No keeps the game and tells the host; Yes leaves it.
    void TestGuestInGame()
    {
        GuestContext inGame;
        inGame.inGame = true;
        {
            GuestJoin g;
            g.OnRequest(kLobby, kHostId, inGame, 0);
            auto o = g.OnLobbyEntered(kLobby, EnterResponse::Ok, false, GoodLobby(), kLoader, kProto, true, inGame, 500);
            CHECK(o.ask && o.freeze && o.box == Box::LeaveAndJoin && !o.connect && g.Stage() == GuestStage::Asking);
            o = g.OnAnswer(false, 3000);
            CHECK(o.unfreeze && o.closeBox && o.leaveLobby && o.leaveDelayMs > 0 && o.setMemberState &&
                  o.memberState == MemberState::Declined && !o.connect && !o.goTitle);
            CHECK(g.Stage() == GuestStage::Idle);
            // A late answer does nothing.
            o = g.OnAnswer(true, 3100);
            CHECK(!o.connect && !o.goTitle);
        }
        {
            GuestJoin g;
            g.OnRequest(kLobby, kHostId, inGame, 0);
            g.OnLobbyEntered(kLobby, EnterResponse::Ok, false, GoodLobby(), kLoader, kProto, true, inGame, 500);
            auto o = g.OnAnswer(true, 4000);
            CHECK(o.unfreeze && o.goTitle && o.connect && o.memberState == MemberState::Joining && o.box == Box::Joining);
            CHECK(g.Stage() == GuestStage::Connecting);
        }
        {
            // Nobody answers: No after 120 s.
            GuestJoin g;
            g.OnRequest(kLobby, kHostId, inGame, 0);
            g.OnLobbyEntered(kLobby, EnterResponse::Ok, false, GoodLobby(), kLoader, kProto, true, inGame, 500);
            CHECK(!g.Update(100000).unfreeze);
            auto o = g.Update(500 + GuestJoin::kAskTimeoutMs + 1);
            CHECK(o.unfreeze && o.memberState == MemberState::Declined && g.Stage() == GuestStage::Idle);
        }
    }

    // A different loader: the reason is shown, nothing connects, the host learns it from the member data.
    void TestGuestMismatch()
    {
        GuestJoin g;
        GuestContext title;
        g.OnRequest(kLobby, kHostId, title, 0);
        auto o = g.OnLobbyEntered(kLobby, EnterResponse::Ok, false, GoodLobby(), "dll-ffffffff", kProto, true, title, 100);
        CHECK(!o.connect && !o.ask && o.box == Box::Mismatch && o.leaveLobby && o.memberState == MemberState::Mismatch);
        CHECK(g.Stage() == GuestStage::Idle);
        // Not an Enhanced lobby at all.
        g.OnRequest(kLobby + 1, kHostId, title, 10000);
        LobbyInfo none;
        o = g.OnLobbyEntered(kLobby + 1, EnterResponse::Ok, false, none, kLoader, kProto, true, title, 10100);
        CHECK(!o.connect && o.box == Box::Failed);
        // In a game of its own, a mismatch doesn't ask first.
        GuestContext inGame;
        inGame.inGame = true;
        g.OnRequest(kLobby + 2, kHostId, inGame, 20000);
        o = g.OnLobbyEntered(kLobby + 2, EnterResponse::Ok, false, GoodLobby(), "dll-ffffffff", kProto, true, inGame, 20100);
        CHECK(!o.ask && !o.freeze && o.box == Box::Mismatch);
    }

    void TestGuestFailures()
    {
        GuestContext title;
        {
            GuestJoin g;
            g.OnRequest(kLobby, kHostId, title, 0);
            auto o = g.OnLobbyEntered(kLobby, EnterResponse::Full, false, LobbyInfo{}, kLoader, kProto, true, title, 50);
            CHECK(o.box == Box::Full && !o.connect && g.Stage() == GuestStage::Idle);
        }
        {
            GuestJoin g;
            g.OnRequest(kLobby, kHostId, title, 0);
            CHECK(g.Update(GuestJoin::kEnterTimeoutMs).box == Box::None);
            auto o = g.Update(GuestJoin::kEnterTimeoutMs + 1);
            CHECK(o.box == Box::Failed && o.leaveLobby && g.Stage() == GuestStage::Idle);
        }
        {
            GuestJoin g;
            g.OnRequest(kLobby, kHostId, title, 0);
            g.OnLobbyEntered(kLobby, EnterResponse::Ok, false, GoodLobby(), kLoader, kProto, true, title, 100);
            auto o = g.Update(100 + GuestJoin::kConnectTimeoutMs + 1);
            CHECK(o.disconnect && o.leaveLobby && o.box == Box::Failed && g.Stage() == GuestStage::Idle);
        }
        {
            // Not allowed and no knocking (a plain local lobby): fails at once.
            GuestJoin g;
            g.OnRequest(kLobby, kHostId, title, 0);
            auto o = g.OnLobbyEntered(kLobby, EnterResponse::NotAllowed, false, LobbyInfo{}, kLoader, kProto, true, title, 50);
            CHECK(o.box == Box::Failed && !g.Knocking() && g.Stage() == GuestStage::Idle);
        }
        {
            // A private lobby: knock, try again every 2 s, get in once the host's lobby invite is there.
            GuestJoin g;
            g.OnRequest(kLobby, kHostId, title, 0);
            auto o = g.OnLobbyEntered(kLobby, EnterResponse::NotAllowed, true, LobbyInfo{}, kLoader, kProto, true, title, 100);
            CHECK(o.box == Box::None && !o.enterLobby && g.Knocking() && g.Stage() == GuestStage::Entering);
            CHECK(!g.Update(100 + GuestJoin::kKnockRetryMs - 1).enterLobby);
            o = g.Update(100 + GuestJoin::kKnockRetryMs);
            CHECK(o.enterLobby && o.lobby == kLobby && o.box == Box::None && g.Knocking());
            CHECK(!g.Update(100 + GuestJoin::kKnockRetryMs + 10).enterLobby); // one try at a time
            // A stale result for another lobby is ignored.
            CHECK(g.OnLobbyEntered(kLobby + 1, EnterResponse::Ok, true, GoodLobby(), kLoader, kProto, true, title, 2200).log == nullptr);
            o = g.OnLobbyEntered(kLobby, EnterResponse::NotAllowed, true, LobbyInfo{}, kLoader, kProto, true, title, 2300);
            CHECK(g.Knocking() && !o.enterLobby);
            CHECK(g.Update(2300 + GuestJoin::kKnockRetryMs).enterLobby);
            o = g.OnLobbyEntered(kLobby, EnterResponse::Ok, true, GoodLobby(), kLoader, kProto, true, title, 4500);
            CHECK(o.connect && !g.Knocking() && g.Stage() == GuestStage::Connecting);
            // The 20 s enter timeout counts from the last try, not the first.
        }
        {
            // The host never lets us in: Failed after 30 s of knocking.
            GuestJoin g;
            g.OnRequest(kLobby, kHostId, title, 0);
            g.OnLobbyEntered(kLobby, EnterResponse::NotAllowed, true, LobbyInfo{}, kLoader, kProto, true, title, 100);
            uint64_t t = 100;
            bool failed = false;
            for (int i = 0; i < 40 && !failed; i++)
            {
                t += GuestJoin::kKnockRetryMs;
                CHECK(g.Update(t).enterLobby);
                auto o = g.OnLobbyEntered(kLobby, EnterResponse::NotAllowed, true, LobbyInfo{}, kLoader, kProto, true, title, t + 100);
                failed = o.box == Box::Failed;
                t += 100;
            }
            CHECK(failed && !g.Knocking() && g.Stage() == GuestStage::Idle && t - 100 >= 100 + GuestJoin::kKnockMs);
            CHECK(t <= 100 + GuestJoin::kKnockMs + GuestJoin::kKnockRetryMs + 200);
        }
        {
            // Full while knocking: Full.
            GuestJoin g;
            g.OnRequest(kLobby, kHostId, title, 0);
            g.OnLobbyEntered(kLobby, EnterResponse::NotAllowed, true, LobbyInfo{}, kLoader, kProto, true, title, 100);
            g.Update(2100);
            auto o = g.OnLobbyEntered(kLobby, EnterResponse::Full, true, LobbyInfo{}, kLoader, kProto, true, title, 2200);
            CHECK(o.box == Box::Full && !g.Knocking());
        }
        {
            // The knock's value.
            CHECK(BuildKnock(kLobby) == std::to_string(kLobby) && BuildKnock(0).empty());
            CHECK(KnockMatches(BuildKnock(kLobby).c_str(), kLobby));
            CHECK(!KnockMatches(BuildKnock(kLobby).c_str(), kLobby + 1) && !KnockMatches("", kLobby) && !KnockMatches(nullptr, kLobby));
            CHECK(!KnockMatches("0", 0) && !KnockMatches(BuildKnock(kLobby).c_str(), 0));
        }
        {
            // An ini session: invites are off.
            GuestJoin g;
            GuestContext ini;
            ini.explicitSession = true;
            auto o = g.OnRequest(kLobby, kHostId, ini, 0);
            CHECK(!o.enterLobby && o.box == Box::Busy && g.Stage() == GuestStage::Idle);
        }
        {
            // A second request while the first one is still entering.
            GuestJoin g;
            g.OnRequest(kLobby, kHostId, title, 0);
            auto o = g.OnRequest(kLobby + 9, kOtherId, title, 100);
            CHECK(!o.enterLobby && o.box == Box::Busy && g.Lobby() == kLobby);
            // The same lobby later (after the duplicate window) while entering: busy too.
            o = g.OnRequest(kLobby, kHostId, title, GuestJoin::kDuplicateMs + 10);
            CHECK(!o.enterLobby && o.box == Box::Busy);
        }
    }

    void TestHostLobby()
    {
        HostLobby h;
        // Nobody: nothing.
        auto o = h.OnMembers({}, false, false, 0);
        CHECK(!o.arm && !o.disarm && o.box == Box::None);
        // A member still checking: not yet.
        o = h.OnMembers({{kGuestId, MemberState::None}}, false, false, 100);
        CHECK(!o.arm);
        o = h.OnMembers({{kGuestId, MemberState::Joining}}, false, false, 200);
        CHECK(o.arm && o.peer == kGuestId && h.Armed() == kGuestId);
        o = h.OnMembers({{kGuestId, MemberState::Joining}}, false, false, 300);
        CHECK(!o.arm && !o.disarm);
        // It leaves before connecting: disarm.
        o = h.OnMembers({}, false, false, 400);
        CHECK(o.disarm && o.peer == kGuestId && h.Armed() == 0);
        // Joins again, never connects: disarm after 60 s.
        h.OnMembers({{kGuestId, MemberState::Joining}}, false, false, 1000);
        o = h.OnMembers({{kGuestId, MemberState::Joining}}, false, false, 1000 + HostLobby::kArmTimeoutMs + 1);
        CHECK(o.disarm);
        // Connected: stays armed even when it leaves the lobby.
        h.OnMembers({{kGuestId, MemberState::Joining}}, false, false, 100000);
        o = h.OnMembers({}, true, true, 100100);
        CHECK(!o.disarm && h.Armed() == kGuestId);
        // Live but disconnected, and the member gone: disarm is reported (the glue keeps the network).
        o = h.OnMembers({}, true, false, 100200);
        CHECK(o.disarm && h.Armed() == 0);
        // A new member joins the live session while it is disconnected: arm for it.
        o = h.OnMembers({{kOtherId, MemberState::Joining}}, true, false, 100300);
        CHECK(o.arm && o.peer == kOtherId);
    }

    void TestHostTold()
    {
        HostLobby h;
        auto o = h.OnMembers({{kGuestId, MemberState::Declined}}, false, false, 0);
        CHECK(o.box == Box::HostDeclined && o.peer == kGuestId && !o.arm);
        o = h.OnMembers({{kGuestId, MemberState::Declined}}, false, false, 500);
        CHECK(o.box == Box::None); // once
        HostLobby m;
        o = m.OnMembers({{kGuestId, MemberState::Mismatch}}, false, false, 0);
        CHECK(o.box == Box::HostMismatch && !o.arm);
        // A second invite while a guest is connected: the lobby is full on Steam's side; a member that
        // reports Busy is told once and nothing changes.
        HostLobby c;
        c.OnMembers({{kGuestId, MemberState::Joining}}, false, false, 0);
        o = c.OnMembers({{kGuestId, MemberState::Joining}, {kOtherId, MemberState::Busy}}, true, true, 10);
        CHECK(o.box == Box::HostDeclined && o.peer == kOtherId && !o.arm && !o.disarm && c.Armed() == kGuestId);
    }

    sync::JoinSignal Roundtrip(const sync::JoinSignal& m)
    {
        sync::JoinSignal out;
        auto bytes = sync::Encode(m);
        CHECK(bytes.size() == 8);
        CHECK(sync::Decode(bytes, out));
        return out;
    }

    void TestFreezeMessages()
    {
        sync::JoinSignal m;
        m.serial = 3;
        m.delayMs = 120;
        auto r = Roundtrip(m);
        CHECK(r.serial == 3 && r.delayMs == 120);
        sync::JoinSignal bad;
        std::vector<uint8_t> zero(8, 0);
        CHECK(!sync::Decode(zero, bad)); // serial 0
        auto big = sync::Encode(sync::JoinSignal{1, 2000});
        CHECK(!sync::Decode(big, bad));
        std::vector<uint8_t> shortMsg(6, 1);
        CHECK(!sync::Decode(shortMsg, bad));
    }

    // Open items day (16 Dec 2026): the live join. The host never freezes; JoinHold and JoinResume say so; the guest
    // still settles and reports; the host's answer ends the join at once.
    void TestFreezeLive()
    {
        JoinFreeze host(sync::Player::Host), guest(sync::Player::Guest);
        auto h = host.HostBegin(1000, true);
        CHECK(!h.freeze && h.send && h.type == sync::SyncMessage::JoinHold && h.message.serial == 1 && (h.message.flags & sync::kJoinLive));
        CHECK(!host.Frozen() && host.LivePending());
        auto g = guest.OnHold(Roundtrip(h.message), 1100);
        CHECK(guest.HoldPending() && guest.Live());
        CHECK(!host.Update(5000).unfreeze && host.LivePending());
        g = guest.GuestLoaded(7600);
        CHECK(g.freeze && guest.Frozen()); // the guest settles frozen as before
        g = guest.GuestSettled(8001, true, 20);
        CHECK(g.send && g.type == sync::SyncMessage::JoinReady && g.message.serial == 1);
        auto r = host.OnReady(Roundtrip(g.message), 60.0f, 8030);
        CHECK(r.send && r.type == sync::SyncMessage::JoinResume && r.message.delayMs == 0 && (r.message.flags & sync::kJoinLive));
        CHECK(r.unfreeze && !host.LivePending() && !host.Frozen()); // the join ends here at once
        CHECK(!host.OnReady(g.message, 60.0f, 8031).send);        // a duplicate: nothing
        CHECK(guest.OnResume(Roundtrip(r.message)).unfreeze && !guest.Frozen());
        // A second live hold before the first's ready: the old ready is stale, the new one ends it.
        auto a1 = host.HostBegin(20000, true);
        auto a2 = host.HostBegin(20015, true);
        CHECK(a2.message.serial == a1.message.serial + 1 && host.LivePending());
        sync::JoinSignal old{a1.message.serial, 0, 0};
        CHECK(!host.OnReady(old, 0.0f, 23000).send && host.LivePending());
        sync::JoinSignal cur{a2.message.serial, 0, 0};
        CHECK(host.OnReady(cur, 0.0f, 23001).send && !host.LivePending());
        // A guest that never reports: the live join ends after the host's timeout; a drop ends it at once.
        host.HostBegin(30000, true);
        CHECK(!host.Update(30000 + JoinFreeze::kHostTimeoutMs).unfreeze && host.LivePending());
        CHECK(host.Update(30000 + JoinFreeze::kHostTimeoutMs + 1).unfreeze && !host.LivePending());
        host.HostBegin(40000, true);
        host.OnDisconnected();
        CHECK(!host.LivePending());
        // A live hold while a frozen one waits stays frozen (no thaw in the middle of a frozen join).
        JoinFreeze h3(sync::Player::Host);
        h3.HostBegin(0);
        auto l = h3.HostBegin(100, true);
        CHECK(h3.Frozen() && !h3.LivePending() && !(l.message.flags & sync::kJoinLive));
        // Review NET-07: a hold whose record never comes, taken at the title (not frozen), ends after the host's
        // timeout (it kept the title's ask for the record off for good); a record that comes in time is waited for.
        {
            JoinFreeze g2(sync::Player::Guest);
            g2.OnHold(sync::JoinSignal{5, 0, 0}, 1000);
            CHECK(g2.HoldPending() && !g2.Frozen());
            auto u = g2.Update(1000 + JoinFreeze::kHostTimeoutMs);
            CHECK(u.log == nullptr && g2.HoldPending());
            u = g2.Update(1001 + JoinFreeze::kHostTimeoutMs);
            CHECK(u.log != nullptr && !u.unfreeze && !g2.HoldPending() && !g2.Frozen());
            g2.OnHold(sync::JoinSignal{6, 0, 0}, 200000);
            CHECK(g2.GuestLoaded(250000).freeze && g2.Frozen() && !g2.HoldPending());
            CHECK(g2.Update(250001 + JoinFreeze::kHostTimeoutMs).log == nullptr && g2.Frozen()); // loaded: settles, no hold timeout
        }
        // The flags survive the wire; unknown bits are refused.
        sync::JoinSignal bad;
        auto bytes = sync::Encode(sync::JoinSignal{1, 0, 2});
        CHECK(!sync::Decode(bytes, bad));
    }

    // The resume handshake: hold, record, ready, resume on both at the same moment.
    void TestFreezeHandshake()
    {
        JoinFreeze host(sync::Player::Host), guest(sync::Player::Guest);
        auto h = host.HostBegin(1000);
        CHECK(h.freeze && h.send && h.type == sync::SyncMessage::JoinHold && h.message.serial == 1 && host.Frozen());
        auto g = guest.OnHold(Roundtrip(h.message), 1100);
        CHECK(!g.freeze && guest.HoldPending() && !guest.Frozen());
        // The guest loads for a while; the host stays frozen.
        CHECK(!host.Update(5000).unfreeze && host.Frozen());
        g = guest.GuestLoaded(7600);
        CHECK(g.freeze && !g.send && guest.Frozen());
        // A second load (a later hard resync without a hold) doesn't wait.
        CHECK(!guest.GuestLoaded(7700).freeze);
        // Ready only once the frames settled (and 400 ms passed).
        CHECK(!guest.GuestSettled(7900, true, 0).send);
        CHECK(!guest.GuestSettled(8100, false, 0).send);
        g = guest.GuestSettled(8000 + 1, true, 0);
        CHECK(g.send && g.type == sync::SyncMessage::JoinReady && g.message.serial == 1);
        CHECK(!guest.GuestSettled(8002, true, 0).send); // once
        auto r = host.OnReady(Roundtrip(g.message), 60.0f, 8030);
        CHECK(r.send && r.type == sync::SyncMessage::JoinResume && r.message.delayMs == 30 && !r.unfreeze && host.Frozen());
        // A duplicate ready is ignored.
        CHECK(!host.OnReady(g.message, 60.0f, 8031).send);
        CHECK(!host.Update(8059).unfreeze);
        auto hu = host.Update(8060);
        CHECK(hu.unfreeze && !host.Frozen());
        auto gu = guest.OnResume(Roundtrip(r.message));
        CHECK(gu.unfreeze && !guest.Frozen());
        // A stale resume afterwards: nothing.
        CHECK(!guest.OnResume(r.message).unfreeze);
        // The next hold has a new serial; a ready for the old one is ignored.
        auto h2 = host.HostBegin(20000);
        CHECK(h2.message.serial == 2);
        CHECK(!host.OnReady(g.message, 60.0f, 20100).send);
        // No round trip measured: resume at once.
        sync::JoinSignal ready2{2, 0};
        auto r2 = host.OnReady(ready2, 0.0f, 20200);
        CHECK(r2.send && r2.unfreeze && r2.message.delayMs == 0 && !host.Frozen());
        // A long round trip is capped.
        auto h3 = host.HostBegin(30000);
        auto r3 = host.OnReady(sync::JoinSignal{h3.message.serial, 0}, 5000.0f, 30100);
        CHECK(r3.message.delayMs == JoinFreeze::kMaxDelayMs);
        // The guest's take-in latency adds to half the round trip.
        host.Update(40000);
        JoinFreeze g2(sync::Player::Guest);
        auto h4 = host.HostBegin(50000);
        g2.OnHold(h4.message, 50100);
        CHECK(g2.GuestLoaded(51000).freeze);
        auto ready4 = g2.GuestSettled(52000, true, 90);
        CHECK(ready4.send && ready4.message.delayMs == 90);
        auto r4 = host.OnReady(Roundtrip(ready4.message), 40.0f, 52010);
        CHECK(r4.message.delayMs == 110 && !r4.unfreeze);
        CHECK(!host.Update(52119).unfreeze && host.Update(52120).unfreeze);
        CHECK(g2.OnResume(r4.message).unfreeze);
        JoinFreeze g3(sync::Player::Guest);
        g3.OnHold(sync::JoinSignal{9, 0}, 0);
        g3.GuestLoaded(1);
        CHECK(g3.GuestSettled(2000, true, 5000).message.delayMs == JoinFreeze::kMaxDelayMs);
        // Frames that never settle: ready after 3 s anyway.
        JoinFreeze g4(sync::Player::Guest);
        g4.OnHold(sync::JoinSignal{3, 0}, 0);
        g4.GuestLoaded(10000);
        CHECK(!g4.GuestSettled(12999, false, 0).send && g4.GuestSettled(13000, false, 0).send);
    }

    // Review S7: a second JoinHold while the guest still settles (or waits on) the first record. Nothing
    // goes out for the new serial until its own record loaded and settled; the old resume is stale.
    void TestFreezeSecondHold()
    {
        JoinFreeze host(sync::Player::Host), guest(sync::Player::Guest);
        auto h1 = host.HostBegin(0);
        guest.OnHold(h1.message, 10);
        CHECK(guest.GuestLoaded(1000).freeze);
        auto h2 = host.HostBegin(1100); // another record follows (the host stays frozen)
        CHECK(h2.message.serial == 2 && !h2.freeze && host.Frozen());
        guest.OnHold(h2.message, 1150);
        CHECK(guest.Frozen() && guest.HoldPending());
        // The first load's frames settle: no ready, for either serial.
        CHECK(!guest.GuestSettled(5000, true, 0).send);
        CHECK(!guest.Update(1150 + JoinFreeze::kGuestTimeoutMs + 1).unfreeze); // the record is coming
        // The second record loads (still frozen), settles, and only then is ready sent: for serial 2.
        auto g = guest.GuestLoaded(6000);
        CHECK(!g.freeze && guest.Frozen() && !guest.HoldPending());
        CHECK(!guest.GuestSettled(6100, true, 0).send);
        g = guest.GuestSettled(6400, true, 0);
        CHECK(g.send && g.type == sync::SyncMessage::JoinReady && g.message.serial == 2);
        CHECK(!guest.OnResume(sync::JoinSignal{1, 0}).unfreeze); // the first hold's
        auto r = host.OnReady(g.message, 0.0f, 6410);
        CHECK(r.unfreeze && r.message.serial == 2);
        CHECK(guest.OnResume(r.message).unfreeze && !guest.Frozen());
        // Ready sent for the first record, then a second hold: the first resume no longer applies.
        JoinFreeze g2(sync::Player::Guest);
        g2.OnHold(sync::JoinSignal{1, 0}, 0);
        g2.GuestLoaded(100);
        CHECK(g2.GuestSettled(600, true, 0).message.serial == 1);
        g2.OnHold(sync::JoinSignal{2, 0}, 700);
        CHECK(!g2.OnResume(sync::JoinSignal{1, 0}).unfreeze && !g2.OnResume(sync::JoinSignal{2, 0}).unfreeze);
        CHECK(!g2.GuestSettled(5000, true, 0).send);
        // Its record never comes: the host's own limit, not the 20 s one.
        CHECK(!g2.Update(700 + JoinFreeze::kGuestTimeoutMs + 1).unfreeze);
        CHECK(g2.Update(700 + JoinFreeze::kHostTimeoutMs + 1).unfreeze && !g2.Frozen() && !g2.HoldPending());
    }

    // A status box that closed by itself no longer keeps a knock unasked (found in game: the "left" box).
    void TestBoxBlocks()
    {
        CHECK(!BoxBlocks(false, 0, false));
        CHECK(BoxBlocks(true, 200, false));    // just shown: the game may not report it open yet
        CHECK(BoxBlocks(true, 4000, true));    // still up
        CHECK(!BoxBlocks(true, 6000, false));  // its 5 s ran out
    }

    void TestFreezeTimeouts()
    {
        JoinFreeze host(sync::Player::Host), guest(sync::Player::Guest);
        host.HostBegin(0);
        CHECK(!host.Update(JoinFreeze::kHostTimeoutMs).unfreeze);
        CHECK(host.Update(JoinFreeze::kHostTimeoutMs + 1).unfreeze && !host.Frozen());
        guest.OnHold(sync::JoinSignal{5, 0}, 500);
        guest.GuestLoaded(1000);
        CHECK(!guest.Update(1000 + JoinFreeze::kGuestTimeoutMs + 1).unfreeze); // still settling
        CHECK(guest.GuestSettled(2000, true, 0).send);
        CHECK(guest.Update(2000 + JoinFreeze::kGuestTimeoutMs + 1).unfreeze && !guest.Frozen());
        // Disconnects never leave a game frozen.
        host.HostBegin(50000);
        CHECK(host.OnDisconnected().unfreeze && !host.Frozen());
        CHECK(!host.OnDisconnected().unfreeze);
        guest.OnHold(sync::JoinSignal{6, 0}, 60000);
        auto d = guest.OnDisconnected();
        CHECK(!d.unfreeze && !guest.HoldPending());
        // Roles: a guest can't begin a hold, a host ignores holds.
        CHECK(!guest.HostBegin(0).send);
        CHECK(!host.OnHold(sync::JoinSignal{9, 0}, 0).send && !host.HoldPending());
    }

    void TestTitle()
    {
        CHECK(TitleRefusesChoice(0x20, 0x21, true));
        CHECK(TitleRefusesChoice(0x20, 0x23, true));
        CHECK(!TitleRefusesChoice(0x20, 0x26, true)); // Options
        CHECK(!TitleRefusesChoice(0x20, 0x29, true)); // Extras
        CHECK(!TitleRefusesChoice(0x20, 0x21, false));
        CHECK(!TitleRefusesChoice(0x07, 0x21, true));
        CHECK(!TitleRefusesChoice(0x20, 0x20, true));
        CHECK(AttractOff(0x07, true) && !AttractOff(0x07, false) && !AttractOff(0x20, true));
    }
}

namespace
{
    void TestPrivateConnect()
    {
        const uint64_t lobby = 109775243123456789ull;
        std::string c = BuildPrivateConnect(lobby);
        CHECK(c == "+connect_lobby 109775243123456789");
        CHECK(c.size() < kPresenceMaxValue);
        CHECK(BuildPrivateConnect(0).empty());
        // Round trip: callback 337's string and the command line of a cold start.
        CHECK(ParseConnectString(c) == lobby);
        CHECK(ParseConnectLobby({"re0hd.exe", "+connect_lobby", "109775243123456789"}) == lobby);
        CHECK(ParseConnectString("  +connect_lobby\t109775243123456789 \r\n") == lobby);
        CHECK(ParseConnectString("-something +connect_lobby 5 +other x") == 5);
        CHECK(ParseConnectString("") == 0);
        CHECK(ParseConnectString("+connect_lobby") == 0);
        CHECK(ParseConnectString("+connect_lobby abc") == 0);
        CHECK(ParseConnectString("+connect 109775243123456789") == 0);
        char withNul[] = "+connect_lobby 7\0 +connect_lobby 9";
        CHECK(ParseConnectString(std::string_view(withNul, sizeof(withNul) - 1)) == 7);
        auto parts = SplitConnectString(" a  b\tc ");
        CHECK(parts.size() == 3 && parts[0] == "a" && parts[1] == "b" && parts[2] == "c");

        // Set only while a friend can join our open lobby.
        CHECK(WantPrivateConnect(lobby, false, false, false));
        CHECK(!WantPrivateConnect(0, false, false, false));
        CHECK(!WantPrivateConnect(lobby, true, false, false));  // a guest is connected or connecting
        CHECK(!WantPrivateConnect(lobby, false, true, false));  // joining someone else's
        CHECK(!WantPrivateConnect(lobby, false, false, true));  // the guest of someone else's
    }

    void TestInviteDialog()
    {
        InviteDialogContext ok;
        ok.invitesOn = true;
        ok.steamReady = true;
        ok.loggedOn = true;
        ok.ownLobby = 42;
        ok.overlayEnabled = true;
        CHECK(CheckInviteDialog(ok) == InviteDialog::Open);
        auto with = [&](auto change) {
            InviteDialogContext c = ok;
            change(c);
            return CheckInviteDialog(c);
        };
        CHECK(with([](auto& c) { c.overlayEnabled = false; }) == InviteDialog::OverlayOff);
        CHECK(with([](auto& c) { c.ownLobby = 0; }) == InviteDialog::LobbyNotOpen);
        CHECK(with([](auto& c) { c.loggedOn = false; c.ownLobby = 0; }) == InviteDialog::Offline);
        CHECK(with([](auto& c) { c.steamReady = false; c.loggedOn = false; }) == InviteDialog::NoSteam);
        CHECK(with([](auto& c) { c.localLobby = true; }) == InviteDialog::LocalLobby);
        CHECK(with([](auto& c) { c.guest = true; c.ownLobby = 0; }) == InviteDialog::Guest);
        CHECK(with([](auto& c) { c.joining = true; }) == InviteDialog::Joining);
        CHECK(with([](auto& c) { c.connected = true; }) == InviteDialog::InCoop);
        CHECK(with([](auto& c) { c.invitesOn = false; }) == InviteDialog::InvitesOff);
        CHECK(with([](auto& c) { c.invitesOn = false; c.commandLineSession = true; }) == InviteDialog::CommandLineSession);
        // Every outcome has a box text of at most 45 characters a line and a log reason.
        for (int i = 0; i <= static_cast<int>(InviteDialog::OverlayOff); i++)
        {
            auto d = static_cast<InviteDialog>(i);
            std::string t = InviteDialogText(d);
            CHECK(!t.empty() && std::string(InviteDialogWhy(d)) != "?");
            size_t line = 0;
            for (size_t at = 0; at <= t.size(); at++)
                if (at == t.size() || t[at] == '\r')
                {
                    CHECK(at - line <= 45);
                    line = at + 2;
                }
            CHECK(t.find('<') == std::string::npos && t.find('>') == std::string::npos); // no message tags
        }
    }
    // M19: the end of a live session, and the host's lobby after it.
    void TestSessionEnd()
    {
        using invite::DropKind;
        using invite::SessionEnd;
        SessionEnd e;
        // Not live, or connected: nothing.
        auto o = e.Update(0, false, DropKind::Left, true);
        CHECK(!o.stopNetwork && !o.end && e.GetStage() == SessionEnd::Stage::Idle);
        o = e.Update(10, true, DropKind::None, true);
        CHECK(!o.stopNetwork && !o.end);
        // The other player left: the network stops at once, the box shows; the end waits for 3 settled frames.
        o = e.Update(100, true, DropKind::Left, false);
        CHECK(o.stopNetwork && o.showLeft && !o.end && e.GetStage() == SessionEnd::Stage::Settling && e.Why() == DropKind::Left);
        o = e.Update(116, true, DropKind::Left, true);
        CHECK(!o.end && !o.stopNetwork);
        o = e.Update(132, true, DropKind::Left, false); // not settled again: counts from 0
        o = e.Update(148, true, DropKind::Left, true);
        o = e.Update(164, true, DropKind::Left, true);
        CHECK(!o.end);
        o = e.Update(180, true, DropKind::Left, true);
        CHECK(o.end && e.GetStage() == SessionEnd::Stage::Idle);
        // A timeout ends the same way; never settled: ends after kSettleMaxMs.
        SessionEnd t;
        o = t.Update(1000, true, DropKind::TimedOut, false);
        CHECK(o.stopNetwork && t.Why() == DropKind::TimedOut);
        o = t.Update(1000 + SessionEnd::kSettleMaxMs - 1, true, DropKind::TimedOut, false);
        CHECK(!o.end);
        o = t.Update(1000 + SessionEnd::kSettleMaxMs, true, DropKind::TimedOut, false);
        CHECK(o.end);
        // A plain drop (a reset): grace; it comes back: the session goes on.
        SessionEnd r;
        o = r.Update(0, true, DropKind::Other, false);
        CHECK(!o.stopNetwork && !o.showLeft && r.GetStage() == SessionEnd::Stage::Grace);
        o = r.Update(2400, true, DropKind::None, false);
        CHECK(!o.stopNetwork && r.GetStage() == SessionEnd::Stage::Idle);
        // It doesn't: the network stops after the grace.
        o = r.Update(10000, true, DropKind::Other, false);
        o = r.Update(10000 + SessionEnd::kReconnectGraceMs - 1, true, DropKind::Other, false);
        CHECK(!o.stopNetwork);
        o = r.Update(10000 + SessionEnd::kReconnectGraceMs, true, DropKind::Other, false);
        CHECK(o.stopNetwork && o.showLeft && r.Why() == DropKind::Other);
        // During the grace the drop turns out to be a leave: at once.
        SessionEnd g;
        g.Update(0, true, DropKind::Other, false);
        o = g.Update(500, true, DropKind::Left, false);
        CHECK(o.stopNetwork && g.Why() == DropKind::Left);
        // The session stops being live meanwhile (the game closed it): back to idle.
        o = g.Update(600, false, DropKind::Left, true);
        CHECK(!o.end && g.GetStage() == SessionEnd::Stage::Idle);
        // This player left (the guest's Quit Game, 16 Dec 2026 evening): no grace and no "<name> left" box.
        SessionEnd w;
        o = w.Update(0, true, DropKind::WeLeft, false);
        CHECK(o.stopNetwork && !o.showLeft && w.GetStage() == SessionEnd::Stage::Settling && w.Why() == DropKind::WeLeft);
        w.Update(16, true, DropKind::WeLeft, true);
        w.Update(32, true, DropKind::WeLeft, true);
        o = w.Update(48, true, DropKind::WeLeft, true);
        CHECK(o.end);

        // The host: the ended session's guest still listed as joining doesn't arm again until it has left.
        HostLobby h;
        h.OnMembers({{kGuestId, MemberState::Joining}}, false, false, 0);
        CHECK(h.Armed() == kGuestId);
        h.OnSessionEnded(kGuestId);
        CHECK(h.Armed() == 0);
        auto ho = h.OnMembers({{kGuestId, MemberState::Joining}}, false, false, 100);
        CHECK(!ho.arm);
        // Another friend may join meanwhile.
        ho = h.OnMembers({{kGuestId, MemberState::Joining}, {kOtherId, MemberState::Joining}}, false, false, 200);
        CHECK(ho.arm && ho.peer == kOtherId);
        // The old guest, gone and back: it can join again.
        HostLobby h2;
        h2.OnMembers({{kGuestId, MemberState::Joining}}, false, false, 0);
        h2.OnSessionEnded(kGuestId);
        h2.OnMembers({}, false, false, 100);
        ho = h2.OnMembers({{kGuestId, MemberState::Joining}}, false, false, 200);
        CHECK(ho.arm && ho.peer == kGuestId);
    }

    // Review finding 8: a knock asks the host's player; only Yes sends the lobby invite.
    void TestKnockGate()
    {
        constexpr uint64_t kA = 0x0110000100000001ull, kB = 0x0110000100000002ull;
        using A = KnockGate::Answer;
        KnockGate g;
        // A box can't open now: nothing asked, nothing admitted.
        auto o = g.OnKnock(kA, false, 0);
        CHECK(o.ask == 0 && o.admit == 0 && g.Asking() == 0);
        // Asked; a second friend waits its turn; the same friend knocking again isn't asked twice.
        o = g.OnKnock(kA, true, 1000);
        CHECK(o.ask == kA && o.admit == 0 && g.Asking() == kA);
        CHECK(g.OnKnock(kB, true, 1100).ask == 0 && g.OnKnock(kA, true, 1200).ask == 0);
        // No: A's knock is ignored for 2 minutes, B is asked next.
        o = g.OnAnswer(A::No, 2000);
        CHECK(o.admit == 0 && g.Asking() == 0);
        CHECK(g.OnKnock(kA, true, 3000).ask == 0);
        CHECK(g.OnKnock(kA, true, 2000 + KnockGate::kIgnoreMs - 1).ask == 0);
        o = g.OnKnock(kB, true, 3000);
        CHECK(o.ask == kB);
        // Yes: B gets the lobby invite, once per 10 s while it still knocks.
        o = g.OnAnswer(A::Yes, 4000);
        CHECK(o.admit == kB && o.ask == 0 && g.Asking() == 0);
        CHECK(g.OnKnock(kB, true, 5000).admit == 0 && g.OnKnock(kB, true, 5000).ask == 0);
        CHECK(g.OnKnock(kB, true, 4000 + KnockGate::kAdmitMs).admit == kB);
        // After the 2 minutes, A is asked again.
        CHECK(g.OnKnock(kA, true, 2000 + KnockGate::kIgnoreMs).ask == kA);
        // An answer with nothing asked does nothing.
        KnockGate idle;
        CHECK(idle.OnAnswer(A::Yes, 0).admit == 0);
        // Unanswered for 30 s: closed (no invite), asked again after kRetryMs.
        KnockGate t;
        t.OnKnock(kA, true, 0);
        CHECK(!t.Update(KnockGate::kAskMs - 1).closeBox);
        o = t.Update(KnockGate::kAskMs);
        CHECK(o.closeBox && o.admit == 0 && t.Asking() == 0);
        CHECK(t.OnKnock(kA, true, KnockGate::kAskMs + 1).ask == 0);
        CHECK(t.OnKnock(kA, true, KnockGate::kAskMs + KnockGate::kRetryMs).ask == kA);
        // Closed by another box: asked again after kRetryMs, never admitted.
        o = t.OnAnswer(A::Closed, 100000);
        CHECK(o.admit == 0 && t.OnKnock(kA, true, 100001).ask == 0 && t.OnKnock(kA, true, 100000 + KnockGate::kRetryMs).ask == kA);
        // Reset (a session went live): forgets the question and the answers.
        t.Reset();
        CHECK(t.Asking() == 0 && t.RememberedCount() == 0);
        // Bounded: many knocking friends keep at most kMaxRemembered answers.
        KnockGate many;
        for (uint64_t i = 1; i <= 200; i++)
        {
            many.OnKnock(i, true, i * 10);
            many.OnAnswer(A::No, i * 10);
        }
        CHECK(many.RememberedCount() == KnockGate::kMaxRemembered);
        // Friends in another game (or a mod, type != 0) are not looked at.
        CHECK(PlaysApp(339340, 339340) && !PlaysApp(339340 + 1, 339340) && !PlaysApp((1ull << 24) | 339340, 339340) && !PlaysApp(0, 339340));
        CHECK(PlaysApp((0x12345678ull << 32) | 339340, 339340)); // a mod id in the high bits doesn't matter for type 0
    }
}

int main()
{
    TestKnockGate();
    TestPrivateConnect();

    TestInviteDialog();
    TestLobbyData();
    TestConnectLobby();
    TestNames();
    TestGuestAtTitle();
    TestGuestInGame();
    TestGuestMismatch();
    TestGuestFailures();
    TestHostLobby();
    TestHostTold();
    TestSessionEnd();
    TestFreezeMessages();
    TestFreezeHandshake();
    TestFreezeLive();
    TestFreezeSecondHold();
    TestBoxBlocks();
    TestFreezeTimeouts();
    TestTitle();
    if (g_failures != 0)
    {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("coop_invite_test: all checks passed\n");
    return 0;
}
