// Co-op game side, pure parts: the PlayerState message and its interpolation buffer
// (coop/game_format.h), the session defaults and the overrides of enhanced-debug.ini's [coop] (coop/config.h), and
// the inventory / map pause rule (coop/menu_pause.h, M16), and where a spectator's own character comes
// back and the camera cut a demo's end may set (coop/unpark.h), and when the other player's character is
// solid (coop/player_push.h), and the puppet's damage and grab bits (coop/puppet_held.h), and the spectator's
// freeze and the switch-character button's watch (coop/spectate.h), and a weapon worn from the network waiting for
// its resource (coop/weapon_load.h).

#include "enhanced/coop/config.h"
#include "enhanced/coop/game_format.h"
#include "enhanced/coop/menu_pause.h"
#include "enhanced/coop/player_push.h"
#include "enhanced/coop/puppet_fade.h"
#include "enhanced/coop/puppet_held.h"
#include "enhanced/coop/puppet_struggle.h"
#include "enhanced/coop/spectate.h"
#include "enhanced/coop/swap.h"
#include "enhanced/coop/unpark.h"
#include "enhanced/coop/veil.h"
#include "enhanced/coop/weapon_load.h"

#include <cmath>
#include <cstdio>
#include <cstring>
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

    bool Near(float a, float b, float eps = 1e-3f)
    {
        return std::fabs(a - b) <= eps;
    }
}

#define CHECK(expr) Check(static_cast<bool>(expr), #expr, __LINE__)

using namespace enhanced::coop;
using namespace enhanced::coop::game;

namespace
{
    PlayerState Make(uint32_t timeMs, float x, float yaw = 0, int room = 0x100)
    {
        PlayerState s;
        s.character = 2;
        s.flags = kStatePlayable | kStateAiming;
        s.frame = timeMs / 16;
        s.timeMs = timeMs;
        s.room = room;
        s.cameraCut = 3;
        s.pos[0] = x;
        s.pos[1] = 300.0f;
        s.pos[2] = -2.5f;
        s.yaw = yaw;
        s.motion0 = 0x0300;
        s.motion1 = 0xFFFF;
        s.frame0 = 4.5f;
        s.frame1 = 0;
        s.speed0 = 1.0f;
        s.weapon = 0x11;
        s.hp = 132;
        s.maxHp = 150;
        s.status = 0x4001;
        s.condition = 1;
        s.listRoom = 6;
        s.origin[0] = 3180.0f;
        s.origin[2] = -12.5f;
        s.thinkState = 1;
        s.thinkSub = 2;
        s.aimDir = 1;
        s.struggles = 0xBEEF;
        s.doorRoom = 0x1C;
        s.doorEntry = 3;
        s.doorModel = 117;
        s.doorDir = 1;
        s.costume = 4;
        s.mapFloor = 7;
        return s;
    }

    void TestPlayerStateLayout()
    {
        PlayerState s = Make(0x01020304, 1.0f);
        uint8_t buf[128];
        size_t n = EncodePlayerState(s, buf, sizeof(buf));
        CHECK(n == kPlayerStateSize);
        // Spot-check the wire offsets documented in game_format.h.
        CHECK(buf[0x00] == kPlayerStateVersion);
        CHECK(buf[0x01] == 2);
        CHECK(buf[0x02] == (kStatePlayable | kStateAiming));
        CHECK(buf[0x08] == 0x04 && buf[0x0B] == 0x01);
        CHECK(buf[0x0C] == 0x00 && buf[0x0D] == 0x01);           // room 0x100
        CHECK(buf[0x10] == 3);                                    // camera cut
        float x;
        std::memcpy(&x, buf + 0x14, 4);
        CHECK(x == 1.0f);
        CHECK(buf[0x24] == 0x00 && buf[0x25] == 0x03);           // motion0 0x0300
        CHECK(buf[0x26] == 0xFF && buf[0x27] == 0xFF);           // motion1 none
        CHECK(buf[0x34] == 0x11);                                 // weapon
        CHECK(buf[0x38] == 132 && buf[0x3A] == 150);              // hp, maxHp
        CHECK(buf[0x3C] == 0x01 && buf[0x3D] == 0x40);           // status
        CHECK(buf[0x40] == 1 && buf[0x41] == 1 && buf[0x42] == 2 && buf[0x43] == 1);
        CHECK(buf[0x44] == 6 && buf[0x47] == 0);                  // listRoom
        float ox;
        std::memcpy(&ox, buf + 0x48, 4);
        CHECK(ox == 3180.0f);                                      // origin[0]
        CHECK(buf[0x54] == 0xEF && buf[0x55] == 0xBE);           // struggles
        CHECK(buf[0x56] == 0x1C && buf[0x57] == 0 && buf[0x58] == 3 && buf[0x59] == 117 && buf[0x5A] == 1 && buf[0x5B] == 4);
        CHECK(buf[0x5C] == 7);

        PlayerState d;
        CHECK(DecodePlayerState(buf, n, d));
        CHECK(d.timeMs == s.timeMs && d.room == s.room && d.cameraCut == 3);
        CHECK(d.pos[0] == 1.0f && d.pos[1] == 300.0f && d.pos[2] == -2.5f);
        CHECK(d.motion0 == 0x0300 && d.motion1 == 0xFFFF && d.frame0 == 4.5f);
        CHECK(d.weapon == 0x11 && d.hp == 132 && d.maxHp == 150 && d.status == 0x4001);
        CHECK(d.thinkState == 1 && d.thinkSub == 2 && d.aimDir == 1 && d.condition == 1);
        CHECK(d.listRoom == 6 && d.origin[0] == 3180.0f && d.origin[2] == -12.5f);
        CHECK(d.struggles == 0xBEEF);
        CHECK(d.doorRoom == 0x1C && d.doorEntry == 3 && d.doorModel == 117 && d.doorDir == 1);
        CHECK(d.costume == 4);
        CHECK(d.mapFloor == 7);
        // No door: -1 survives.
        s.doorRoom = -1;
        n = EncodePlayerState(s, buf, sizeof(buf));
        CHECK(DecodePlayerState(buf, n, d) && d.doorRoom == -1);

        // Negative room and HP survive.
        s.room = -1;
        s.hp = -5;
        n = EncodePlayerState(s, buf, sizeof(buf));
        CHECK(DecodePlayerState(buf, n, d) && d.room == -1 && d.hp == -5);

        // Short, newer version, NaN: rejected.
        CHECK(!DecodePlayerState(buf, n - 1, d));
        buf[0] = kPlayerStateVersion + 1;
        CHECK(!DecodePlayerState(buf, n, d));
        s.pos[1] = std::nanf("");
        n = EncodePlayerState(s, buf, sizeof(buf));
        CHECK(!DecodePlayerState(buf, n, d));
        // Too small a buffer to encode.
        CHECK(EncodePlayerState(s, buf, kPlayerStateSize - 1) == 0);
    }

    // The puppet's fade at the remote player's doors (puppet_fade.h, 16 Dec 2026).
    void TestPuppetFade()
    {
        PuppetFade f;
        CHECK(f.Update(false, 1000) == 1.0f && !f.Fading());
        // Out: from the first leaving frame, over 500 ms, then stays 0 until hidden.
        CHECK(f.Update(true, 2000) == 1.0f && f.Fading());
        CHECK(f.Update(true, 2250) == 0.5f);
        CHECK(f.Update(true, 2500) == 0.0f && f.Update(true, 9000) == 0.0f);
        // The door didn't lead out after all (the state went back): opaque at once.
        CHECK(f.Update(false, 9016) == 1.0f && !f.Fading());
        // In: from 0 over 500 ms, then opaque and done.
        f.StartIn(10000);
        CHECK(f.Update(false, 10000) == 0.0f);
        CHECK(f.Update(false, 10125) == 0.25f);
        CHECK(f.Update(false, 10500) == 1.0f && !f.Fading());
        CHECK(f.Update(false, 11000) == 1.0f);
        // A door out while fading in: out from where it starts (opaque), and Reset ends both.
        f.StartIn(20000);
        CHECK(f.Update(true, 20100) == 1.0f && f.Update(true, 20350) == 0.5f);
        f.Reset();
        CHECK(!f.Fading() && f.Update(false, 20400) == 1.0f);
        // Clock wrap.
        f.Update(true, 0xFFFFFF00u);
        CHECK(f.Update(true, 0x100u) == 0.0f);
    }

    void TestLerpAngle()
    {
        CHECK(Near(LerpAngle(0.0f, 1.0f, 0.5f), 0.5f));
        // From +170 to -170 degrees goes through 180, not through 0.
        float a = 170.0f * kPi / 180, b = -170.0f * kPi / 180;
        float m = LerpAngle(a, b, 0.5f);
        CHECK(Near(std::cos(m), -1.0f, 1e-3f));
        CHECK(Near(LerpAngle(b, a, 0.5f), -kPi, 1e-3f));
        CHECK(Near(FrameDistance(1.0f, 39.0f, 40.0f), 2.0f));
        CHECK(Near(FrameDistance(10.0f, 20.0f, 40.0f), 10.0f));
        CHECK(Near(FrameDistance(10.0f, 20.0f, 0.0f), 10.0f));
    // A loop from frame 90 (Rebecca's idle, 0..200): 199 and 90 are 2 apart, not 92; outside the loop as before.
    CHECK(Near(FrameDistance(199.0f, 90.0f, 201.0f, 90.0f), 2.0f));
    CHECK(Near(FrameDistance(199.0f, 90.0f, 201.0f), 92.0f));
    CHECK(Near(FrameDistance(100.0f, 91.7f, 201.0f, 90.0f), 8.3f));
    CHECK(Near(FrameDistance(10.0f, 195.0f, 201.0f, 90.0f), 16.0f)); // 10 is before the loop: the whole length
    // The puppet's control speed for the other player's layer speed (scale 2): 0.667 -> 0.333; nothing to set when equal
    // or unusable.
    CHECK(Near(PuppetControlSpeed(0.667f, 2.0f, 2.0f), 0.3335f));
    CHECK(PuppetControlSpeed(2.0f, 2.005f, 2.0f) < 0);
    CHECK(Near(PuppetControlSpeed(0.0f, 2.0f, 2.0f), 0.0f)); // a held pose
    CHECK(PuppetControlSpeed(-1.0f, 2.0f, 2.0f) < 0);
    CHECK(PuppetControlSpeed(100.0f, 2.0f, 2.0f) < 0);
    CHECK(PuppetControlSpeed(1.0f, 2.0f, 0.0f) < 0);
    // The measured speed: 30 states a second, the valve's frames 10 a second (layer speed 1/3) while speed0 says 2.
    {
        StateBuffer rate;
        PlayerState st;
        st.room = 0x1205;
        st.motion0 = 0x75;
        st.speed0 = 2.0f;
        CHECK(rate.MeasuredLayerSpeed() < 0);
        for (int i = 0; i < 10; i++)
        {
            st.timeMs = 1000 + i * 33;
            st.frame0 = 100.0f + i * 0.333f;
            rate.Push(st, 5000 + i * 33);
        }
        CHECK(Near(rate.MeasuredLayerSpeed(), 0.3367f, 0.01f));
        CHECK(Near(PuppetLayerSpeed(2.0f, rate.MeasuredLayerSpeed()), 0.3367f, 0.01f));
        CHECK(Near(PuppetLayerSpeed(2.0f, 1.9f), 2.0f)); // close enough: speed0
        CHECK(Near(PuppetLayerSpeed(2.0f, -1.0f), 2.0f));
        // A wrap (280 -> 100) in the window: unknown until the window is past it.
        st.timeMs += 33;
        st.frame0 = 90.0f;
        rate.Push(st, 6000);
        CHECK(rate.MeasuredLayerSpeed() < 0);
        // Another motion: unknown.
        st.timeMs += 33;
        st.motion0 = 0x0C;
        rate.Push(st, 6033);
        CHECK(rate.MeasuredLayerSpeed() < 0);
    }
    }

    void TestStateBuffer()
    {
        StateBuffer buf;
        PlayerState out;
        CHECK(!buf.Sample(1000, 100, out));

        // Remote clock 5000, local clock 1000 + 20 ms latency: offset = -3980.
        for (uint32_t i = 0; i < 10; i++)
            CHECK(buf.Push(Make(5000 + i * 33, static_cast<float>(i * 33)), 1020 + i * 33));
        CHECK(buf.Count() == 10);
        // Duplicate and out-of-order states are dropped.
        CHECK(!buf.Push(Make(5000 + 9 * 33, 0), 1400));
        CHECK(!buf.Push(Make(5000 + 2 * 33, 0), 1400));
        CHECK(buf.Count() == 10);

        // Local 1317 = remote 5297 now; 100 ms behind = remote 5197: between 5165 (x 165) and 5198 (x 198).
        CHECK(buf.Sample(1317, 100, out));
        CHECK(Near(out.pos[0], 197.0f, 0.01f));
        CHECK(out.pos[1] == 300.0f);
        // Past the newest state: hold the newest.
        CHECK(buf.Sample(5000, 100, out));
        CHECK(Near(out.pos[0], 297.0f));
        // Before the oldest: hold the oldest.
        CHECK(buf.Sample(900, 100, out));
        CHECK(Near(out.pos[0], 0.0f));

        // A room change between the two states: no interpolation across it.
        StateBuffer rooms;
        rooms.Push(Make(0, 0.0f, 0, 0x100), 0);
        rooms.Push(Make(100, 1000.0f, 0, 0x10E), 100);
        rooms.Push(Make(200, 2000.0f, 0, 0x10E), 200);
        CHECK(rooms.Sample(150, 100, out));
        CHECK(out.room == 0x100 && out.pos[0] == 0.0f);
        CHECK(rooms.Sample(250, 100, out));
        CHECK(out.room == 0x10E && Near(out.pos[0], 1500.0f));

        // Jitter: a late packet doesn't move the offset (the smallest one is kept).
        StateBuffer jitter;
        jitter.Push(Make(0, 0.0f), 10);
        jitter.Push(Make(33, 33.0f), 80); // 37 ms late
        jitter.Push(Make(66, 66.0f), 76);
        CHECK(jitter.Sample(76 + 0, 33, out));
        CHECK(Near(out.pos[0], 33.0f, 1.5f));

        // Capacity: the oldest states drop out.
        StateBuffer many;
        for (uint32_t i = 0; i < 100; i++)
            many.Push(Make(i * 10, static_cast<float>(i)), i * 10);
        CHECK(many.Count() == StateBuffer::kCapacity);
        CHECK(many.Latest().pos[0] == 99.0f);
        many.Reset();
        CHECK(many.Count() == 0);
    }

    void TestSessionDefaults()
    {
        auto none = ParseCoopSettings("[coop]\n");
        CHECK(!none.session);
        CHECK(none.game.character == PlayerCharacter::Keep);
        CHECK(none.game.partner == PartnerMode::Ai);
        CHECK(!none.game.blockZap && !none.game.background && !none.game.puppetNoDamage);
        CHECK(!none.game.enemies && !none.game.story && !none.game.leechSync);

        auto host = ParseCoopSettings("[coop]\nrole=host\n");
        CHECK(host.session);
        CHECK(host.game.character == PlayerCharacter::Rebecca);
        CHECK(host.game.partner == PartnerMode::Network);
        CHECK(host.game.blockZap && host.game.background && host.game.puppetNoDamage);
        CHECK(host.game.puppetMotion == 1);
        CHECK(host.game.sendHz == 30 && host.game.interpDelayMs == 100 && host.game.park);
        CHECK(host.game.enemies && host.game.story && host.game.leechSync);
        CHECK(!ParseCoopSettings("[coop]\nrole=host\nleech_sync=0\n").game.leechSync);
        CHECK(!none.lobbyInviteOnly && ParseCoopSettings("[coop]\nlobby=local\nlobby_invite_only=1\n").lobbyInviteOnly);
        CHECK(!ParseCoopSettings("[coop]\nlobby_invite_only=1\n").coopKeys);
        CHECK(none.invitePresence && !ParseCoopSettings("[coop]\ninvite_presence=0\n").invitePresence);
        CHECK(!ParseCoopSettings("[coop]\ninvite_presence=0\n").coopKeys);
        // Gone (players don't change them): invite_key= (F6), player_collision=, inventory_pause= are unknown keys.
        for (const char* gone : {"invite_key=F8", "player_collision=0", "inventory_pause=1"})
        {
            std::vector<std::string> goneWarnings;
            ParseCoopSettings(std::string("[coop]\n") + gone + "\n", &goneWarnings);
            CHECK(goneWarnings.size() == 1 && goneWarnings[0].rfind("unknown key", 0) == 0);
        }

        auto guest = ParseCoopSettings("[coop]\nrole=guest\npeer=127.0.0.1\n");
        CHECK(guest.session && guest.role == net::Role::Guest);
        CHECK(guest.game.character == PlayerCharacter::Billy);

        // Overrides win over the session defaults, wherever they are in the file.
        std::vector<std::string> warnings;
        auto over = ParseCoopSettings("[coop]\ncharacter=rebecca\nzap=1\nrole=guest\npartner=ai\nbackground=0\n"
                                 "puppet_damage=1\ninterp_delay=50\nsend_hz=20\npark=0\noverlay=0\n",
                                 &warnings);
        CHECK(warnings.empty());
        CHECK(over.game.character == PlayerCharacter::Rebecca);
        CHECK(!over.game.blockZap && !over.game.background && !over.game.puppetNoDamage && !over.game.park);
        CHECK(over.game.partner == PartnerMode::Ai && !over.game.overlay);
        CHECK(over.game.interpDelayMs == 50 && over.game.sendHz == 20);

        // The same from enhanced-debug.ini's [coop], before the command line's session.
        auto debugOver = ParseCoopSettings(DebugIniCoopSection("bot=1\n[coop]\nshared_death=0\nstory=0\n").text +
                                           CoopArgsToSettings(SplitCommandLine("re0hd.exe --host 127.0.0.1:27350 --name A")));
        CHECK(debugOver.session && debugOver.role == net::Role::Host && debugOver.bindAddress == "127.0.0.1");
        CHECK(!debugOver.game.sharedDeath && !debugOver.game.story && debugOver.game.enemies);
        // A player's game: no file, no command line. The fixed defaults (invites on).
        auto player = ParseCoopSettings(DebugIniCoopSection("").text + CoopArgsToSettings(SplitCommandLine("re0hd.exe")));
        CHECK(!player.session && !player.coopKeys && player.invites && !player.localLobby && player.invitePresence);


        // The experiment keys.
        auto exp = ParseCoopSettings("[coop]\npartner=puppet\npuppet_source=trail\npuppet_delay=45\npuppet_motion=copy\n"
                                "puppet_offset=-50,25\nstate_log=60\nflag_watch=1\n"
                                "character_on_load=0\n",
                                &warnings);
        CHECK(warnings.empty());
        CHECK(exp.game.partner == PartnerMode::Puppet && exp.game.source == PuppetSource::Trail);
        CHECK(exp.game.delay == 45 && exp.game.puppetMotion == 1);
        CHECK(exp.game.offsetX == -50.0f && exp.game.offsetZ == 25.0f);
        CHECK(exp.game.stateLog == 60 && exp.game.flagWatch && !exp.game.characterOnLoad);

        // Bad values warn and keep the default; unknown keys warn.
        warnings.clear();
        auto bad = ParseCoopSettings("[coop]\nsend_hz=0\ninterp_delay=abc\ncharacter=chris\npartner=x\nmystery=1\n", &warnings);
        CHECK(warnings.size() == 5);
        CHECK(bad.game.sendHz == 30 && bad.game.interpDelayMs == 100 && bad.game.character == PlayerCharacter::Keep);
    }

    // M16: which phases are a menu of the rule, and whether the other player is here.
    void TestMenuKind()
    {
        using namespace enhanced::coop::menu;
        CHECK(KindOf(5, 1, true) == Kind::SubScreen);
        CHECK(KindOf(11, 1, true) == Kind::Map);
        CHECK(KindOf(1, -1, true) == Kind::None);
        // 16 Dec 2026: a message or the typewriter's save screen over the room is a menu of the rule (the host's paused the
        // enemies for both players); its phase has no closing frames, so the sub-menu doesn't matter.
        CHECK(KindOf(2, 1, true) == Kind::Message);
        CHECK(KindOf(2, 1, false) == Kind::Message);
        CHECK(KindOf(6, 1, false) == Kind::Save);
        CHECK(KindOf(2, 13, false) == Kind::None); // a message of an event keeps the event's pause
        CHECK(KindOf(6, 17, false) == Kind::None); // the clear save's list (after the results) isn't over the room
        CHECK(KindOf(2, 1, false, true) == Kind::Pause && KindOf(6, 1, false, true) == Kind::Pause);
        CHECK(PauseModesOf(Kind::Message) == ((1u << 7) | (1u << 12)) && PauseModesOf(Kind::Save) == ((1u << 7) | (1u << 8)));
        CHECK(PauseModesOf(Kind::SubScreen) == PauseModesOf(Kind::Map) && PauseModesOf(Kind::None) == 0);
        CHECK((PauseModesOf(Kind::Message) | PauseModesOf(Kind::Save) | PauseModesOf(Kind::Map)) == kMenuModes);
        CHECK(KindOf(5, 13, true) == Kind::None);  // a sub-screen over an event keeps the event's pause
        CHECK(KindOf(11, 13, true) == Kind::None);
        CHECK(KindOf(5, -1, true) == Kind::None);  // no phase under it: not opened from the room
        CHECK(KindOf(14, 1, true) == Kind::None);
        CHECK(KindOf(5, 1, false) == Kind::None);  // closing: the sub-menu is gone, the phase fades out
        CHECK(KindOf(11, 1, false) == Kind::None);

        CHECK(OtherPlayerHere(true, 0x21, 0x21, false));
        CHECK(!OtherPlayerHere(true, 0x21, 0x22, false));  // another room
        CHECK(!OtherPlayerHere(false, 0x21, 0x21, false)); // no recent state (disconnected, stale)
        CHECK(!OtherPlayerHere(true, 0x21, 0x21, true));   // the other player spectates: nobody else plays here
        CHECK(!OtherPlayerHere(true, -1, -1, false));      // rooms unknown
        CHECK(!OtherPlayerHere(true, 0x21, -1, false));

        // Policies.
        CHECK(ShouldPause(Policy::Coop, false, Interrupt::None));
        CHECK(!ShouldPause(Policy::Coop, true, Interrupt::None));
        CHECK(ShouldPause(Policy::Always, true, Interrupt::None));
        CHECK(!ShouldPause(Policy::Never, false, Interrupt::None));
        CHECK(ShouldPause(Policy::Never, true, Interrupt::Death)); // an interrupt pauses until the menu is closed
        CHECK(ShouldPause(Policy::Coop, true, Interrupt::Grab));
        CHECK(!ShouldPause(Policy::Always, false, Interrupt::GameOver)); // the game over starts from the running menu

        // Interrupts: death first, then a hold, then the other player's game over.
        CHECK(InterruptOf(100, 0, 0, false) == Interrupt::None);
        CHECK(InterruptOf(0, 2, 1, false) == Interrupt::Death);
        CHECK(InterruptOf(-5, 0, 0, true) == Interrupt::Death);
        CHECK(InterruptOf(40, kThinkDying, 0, false) == Interrupt::Death);
        CHECK(InterruptOf(40, kThinkDamage, 0x10, false) == Interrupt::Grab);
        CHECK(InterruptOf(40, kThinkDamage, 4, false) == Interrupt::Grab);
        CHECK(InterruptOf(40, kThinkDamage, 6, false) == Interrupt::Grab); // the zombie's bite
        CHECK(InterruptOf(40, kThinkDamage, 1, false) == Interrupt::None); // a plain hit: the menu stays open
        CHECK(InterruptOf(40, 0, 0, true) == Interrupt::GameOver);
        CHECK(!IsGrabbed(1, 0x10) && IsGrabbed(2, 0x13) && !IsGrabbed(2, 0x14));
    }

    menu::Frame MenuFrame(menu::Kind k, bool otherHere, int hp = 100, int state = 0, int sub = 0, bool gameOver = false)
    {
        menu::Frame f;
        f.menu = k;
        f.otherHere = otherHere;
        f.hp = hp;
        f.thinkState = state;
        f.thinkSub = sub;
        f.gameOverPending = gameOver;
        return f;
    }

    // M16: the per-frame state machine, as the glue drives it.
    void TestMenuPause()
    {
        using namespace enhanced::coop::menu;
        // Alone: the inventory pauses, as in single-player; no messages are taken in.
        {
            MenuPause m;
            auto s = m.Update(MenuFrame(Kind::None, false), 0);
            CHECK(!s.setPause && !s.live && !s.opened && !s.closed);
            s = m.Update(MenuFrame(Kind::SubScreen, false), 10);
            CHECK(s.opened && s.setPause && s.pause && !s.live && !s.pauseChanged && !s.pressEsc);
            CHECK(m.Paused() && !m.Live());
            s = m.Update(MenuFrame(Kind::SubScreen, false), 20);
            CHECK(s.setPause && s.pause && !s.opened && !s.pauseChanged);
            s = m.Update(MenuFrame(Kind::None, false), 30);
            CHECK(s.closed && !s.setPause && m.Menu() == Kind::None && !m.Paused());
        }
        // The other player in the room: it runs on from the first frame (the enter's pause is undone).
        {
            MenuPause m;
            auto s = m.Update(MenuFrame(Kind::SubScreen, true), 0);
            CHECK(s.opened && s.setPause && !s.pause && s.live && s.pauseChanged);
            // The other player leaves: paused; comes back: running again. Each change once.
            s = m.Update(MenuFrame(Kind::SubScreen, false), 16);
            CHECK(s.pause && s.pauseChanged && !s.live);
            s = m.Update(MenuFrame(Kind::SubScreen, false), 33);
            CHECK(s.pause && !s.pauseChanged);
            s = m.Update(MenuFrame(Kind::SubScreen, true), 50);
            CHECK(!s.pause && s.pauseChanged && s.live);
            s = m.Update(MenuFrame(Kind::SubScreen, true), 66);
            CHECK(!s.pause && !s.pauseChanged && s.live && !s.pressEsc);
            // The inventory closes and the map opens (from the room again): a new menu.
            s = m.Update(MenuFrame(Kind::None, true), 80);
            CHECK(s.closed);
            s = m.Update(MenuFrame(Kind::Map, true), 96);
            CHECK(s.opened && !s.pause && s.live && m.Menu() == Kind::Map);
        }
        // Both players in menus in one room: each PC sees the other in the room, so neither pauses, every frame.
        {
            MenuPause a, b;
            for (uint32_t t = 0; t < 600; t += 16)
            {
                auto sa = a.Update(MenuFrame(Kind::SubScreen, true), t);
                auto sb = b.Update(MenuFrame(t < 300 ? Kind::Map : Kind::SubScreen, true), t);
                CHECK(!sa.pause && sa.live && !sb.pause && sb.live);
                CHECK(t == 0 || !sa.pauseChanged);
            }
        }
        // Death in a running inventory: paused, Esc now and every kCloseRetryMs until it is closed; then it is over.
        {
            MenuPause m;
            m.Update(MenuFrame(Kind::SubScreen, true, 30), 0);
            auto s = m.Update(MenuFrame(Kind::SubScreen, true, 30, 2, 1), 16); // a plain hit
            CHECK(s.live && !s.interrupted && !s.pressEsc);
            s = m.Update(MenuFrame(Kind::SubScreen, true, 0, 2, 1), 33);
            CHECK(s.interrupted && s.pause && s.pauseChanged && !s.live && s.pressEsc && m.Latched() == Interrupt::Death);
            s = m.Update(MenuFrame(Kind::SubScreen, true, 0, 3, 0), 200);
            CHECK(!s.interrupted && s.pause && !s.pressEsc && !s.pauseChanged);
            s = m.Update(MenuFrame(Kind::SubScreen, true, 0, 3, 0), 33 + MenuPause::kCloseRetryMs);
            CHECK(s.pause && s.pressEsc && m.ClosePresses() == 2);
            s = m.Update(MenuFrame(Kind::None, true, 0, 3, 0), 600);
            CHECK(s.closed && m.Latched() == Interrupt::None);
            // The next menu starts clean.
            s = m.Update(MenuFrame(Kind::SubScreen, true, 50), 5000);
            CHECK(s.opened && s.live && !s.pressEsc);
        }
        // A grab interrupts a running menu; the same grab doesn't interrupt a paused one (it can't happen there).
        {
            MenuPause m;
            m.Update(MenuFrame(Kind::SubScreen, true), 0);
            auto s = m.Update(MenuFrame(Kind::SubScreen, true, 80, 2, 0x10), 16);
            CHECK(s.interrupted && s.pause && s.pressEsc && m.Latched() == Interrupt::Grab);
            // The other player leaving doesn't unlatch it.
            s = m.Update(MenuFrame(Kind::SubScreen, false, 80, 2, 0x10), 33);
            CHECK(s.pause && m.Latched() == Interrupt::Grab);
            MenuPause p;
            s = p.Update(MenuFrame(Kind::SubScreen, false, 0, 3, 0), 0);
            CHECK(!s.interrupted && s.pause && !s.pressEsc);
        }
        // The other player's game over starts from any menu, paused or not: the menu runs (the game over takes it
        // down), and the Esc comes only as a fallback after kGameOverCloseMs.
        {
            MenuPause m;
            m.Update(MenuFrame(Kind::Map, false), 0);
            auto s = m.Update(MenuFrame(Kind::Map, false, 100, 0, 0, true), 16);
            CHECK(s.interrupted && s.startGameOver && !s.pause && s.live && !s.pressEsc && m.Latched() == Interrupt::GameOver);
            s = m.Update(MenuFrame(Kind::Map, false), 1000);
            CHECK(!s.startGameOver && !s.pause && !s.pressEsc && s.blockPad);
            s = m.Update(MenuFrame(Kind::Map, false), 16 + MenuPause::kGameOverCloseMs);
            CHECK(s.pressEsc && !s.pause && m.ClosePresses() == 1);
            s = m.Update(MenuFrame(Kind::Map, false), 16 + MenuPause::kGameOverCloseMs + MenuPause::kCloseRetryMs);
            CHECK(s.pressEsc && m.ClosePresses() == 2);
            MenuPause p;
            p.Update(MenuFrame(Kind::SubScreen, true), 0);
            s = p.Update(MenuFrame(Kind::SubScreen, true, 100, 0, 0, true), 16);
            CHECK(s.startGameOver && !s.pause && s.live);
            // The pause menu: closed at once (the room control doesn't change its phase while it is open).
            MenuPause q;
            q.Update(MenuFrame(Kind::Pause, true), 0);
            s = q.Update(MenuFrame(Kind::Pause, true, 100, 0, 0, true), 16);
            CHECK(s.startGameOver && !s.pause && s.pressEsc);
        }
        // A spectator's inventory or map (its controlled unit is the other player's character, and its Esc
        // is held back): closed at once, every kCloseRetryMs; it doesn't pause the game for it.
        {
            MenuPause m;
            auto f = MenuFrame(Kind::SubScreen, true);
            f.spectating = true;
            auto s = m.Update(f, 0);
            CHECK(s.opened && s.interrupted && s.pressEsc && !s.pause && s.live && m.Latched() == Interrupt::Spectating);
            s = m.Update(f, 100);
            CHECK(!s.pressEsc && !s.pause);
            s = m.Update(f, 1 + MenuPause::kCloseRetryMs);
            CHECK(s.pressEsc && m.ClosePresses() == 2);
            f.menu = Kind::None;
            CHECK(m.Update(f, 400).closed && m.Latched() == Interrupt::None);
            // Alone in the room (the watched player elsewhere is impossible, but paused anyway by the rule).
            MenuPause alone;
            f = MenuFrame(Kind::Map, false);
            f.spectating = true;
            s = alone.Update(f, 0);
            CHECK(s.interrupted && s.pressEsc && s.pause && alone.Latched() == Interrupt::Spectating);
            CHECK(InterruptOf(100, 0, 0, false, true) == Interrupt::Spectating && InterruptOf(100, 0, 0, false, false) == Interrupt::None);
        }
        // A spectator's pause menu stays open (it holds no bag or map; Quit Game and the Options are reachable), and runs
        // with the watched player in the room. The other player's game over still closes it.
        {
            MenuPause m;
            auto f = MenuFrame(Kind::Pause, true);
            f.spectating = true;
            auto s = m.Update(f, 0);
            CHECK(s.opened && !s.interrupted && !s.pressEsc && !s.pause && s.live && m.Latched() == Interrupt::None);
            s = m.Update(f, 1000);
            CHECK(!s.pressEsc && !s.interrupted);
            f.gameOverPending = true;
            s = m.Update(f, 1016);
            CHECK(s.interrupted && s.startGameOver && s.pressEsc && m.Latched() == Interrupt::GameOver);
        }
        // 16 Dec 2026: the menu player's character reads no input while a menu is open, running or paused, interrupted
        // or not (the Action that confirmed an item screen took the item again from the think: the crash at 0x60905F),
        // and reads it again from the frame the menu is closed.
        {
            MenuPause m;
            CHECK(!m.Update(MenuFrame(Kind::None, true), 0).blockPad);
            CHECK(m.Update(MenuFrame(Kind::SubScreen, true), 16).blockPad);  // running
            CHECK(m.Update(MenuFrame(Kind::SubScreen, false), 33).blockPad); // paused
            CHECK(m.Update(MenuFrame(Kind::SubScreen, true, 0, 3, 0), 50).blockPad); // interrupted (death), closing
            CHECK(!m.Update(MenuFrame(Kind::None, true), 66).blockPad);
            CHECK(m.Update(MenuFrame(Kind::Map, true), 80).blockPad);
            CHECK(!m.Update(MenuFrame(Kind::None, true), 96).blockPad);
        }
        // 16 Dec 2026: the pause menu over the room's main phase is a menu of the rule (it ran paused whatever the other
        // player did); over an event or the inventory's phases it is none (the event's pause stays).
        {
            CHECK(KindOf(kPhaseMain, 0, false, true) == Kind::Pause);
            CHECK(KindOf(13, 1, false, true) == Kind::None);
            CHECK(KindOf(kPhaseSubScreen, kPhaseMain, true, true) == Kind::Pause); // a focus loss in the inventory
            CHECK(KindOf(kPhaseMap, kPhaseMain, false, true) == Kind::Pause);
            CHECK(KindOf(kPhaseSubScreen, 13, true, true) == Kind::None);
            CHECK(KindOf(kPhaseMain, 0, false, false) == Kind::None);
            CHECK(KindOf(kPhaseSubScreen, kPhaseMain, true, false) == Kind::SubScreen);
            MenuPause m;
            auto s = m.Update(MenuFrame(Kind::Pause, true), 0);
            CHECK(s.opened && !s.pause && s.live && s.blockPad);
            s = m.Update(MenuFrame(Kind::Pause, false), 16);
            CHECK(s.pause && s.pauseChanged && s.blockPad);
            s = m.Update(MenuFrame(Kind::Pause, true), 33);
            CHECK(!s.pause && s.live);
            s = m.Update(MenuFrame(Kind::Pause, true, 80, 2, 6), 50); // grabbed while it runs: paused and closed
            CHECK(s.pause && s.pressEsc && m.Latched() == Interrupt::Grab);
        }
        // The bot's policies (CoopMenu): always / never.
        {
            MenuPause always(Policy::Always), never(Policy::Never);
            CHECK(always.Update(MenuFrame(Kind::SubScreen, true), 0).pause);
            auto s = never.Update(MenuFrame(Kind::SubScreen, false), 0);
            CHECK(!s.pause && s.live);
        }
    }
    // coop/unpark.h. The numbers are the tr0f join's (Billy's, Demo 26) on the guest: Rebecca (watched)
    // at (6683, 250, 11) facing +90 degrees, Billy parked below tr08, the script's ChPosSet 0x30000
    // putting him at (6877, 250, 181) on both PCs. The camera zones are modelled as the car's floor.
    void TestUnpark()
    {
        using namespace enhanced::coop::unpark;
        const float kHalfPi = 1.5707964f;
        auto inCar = [](const float* p) { return p[0] > 6000 && p[0] < 7800 && p[2] > -40 && p[2] < 240 && p[1] > 0 && p[1] < 500; };
        const float park[3] = {6229, 250 - 100000, 178};
        const float rebecca[3] = {6683.2f, 250, 11};
        // Beside: 120 units to the side the unpark has always used, (cos yaw, -sin yaw).
        {
            float b[3];
            Beside(rebecca, kHalfPi, b);
            CHECK(Near(b[0], 6683.2f, 0.01f) && Near(b[1], 250) && Near(b[2], -109, 0.01f));
            Beside(rebecca, 0, b);
            CHECK(Near(b[0], 6803.2f, 0.01f) && Near(b[2], 11, 0.01f));
        }
        // The crash: Billy still parked (no script op moved him) -> beside Rebecca is outside the car
        // (z -109) -> on Rebecca.
        {
            auto s = Choose(park, 0, park, true, rebecca, kHalfPi, inCar);
            CHECK(s.source == Source::OnOther && Near(s.pos[0], 6683.2f) && Near(s.pos[2], 11) && Near(s.yaw, kHalfPi));
            CHECK(inCar(s.pos));
        }
        // The fix: the script put him at the host's spot -> there, with the script's yaw.
        {
            const float scripted[3] = {6877, 250, 181};
            auto s = Choose(scripted, kHalfPi, park, true, rebecca, -kHalfPi, inCar);
            CHECK(s.source == Source::Script && Near(s.pos[0], 6877) && Near(s.pos[2], 181) && Near(s.yaw, kHalfPi));
        }
        // Facing the other way, beside her is in the car (z 131): beside, as before.
        {
            auto s = Choose(park, 0, park, true, rebecca, -kHalfPi, inCar);
            CHECK(s.source == Source::Beside && Near(s.pos[2], 131, 0.01f) && Near(s.yaw, -kHalfPi));
        }
        // A script spot outside every zone isn't taken; nor is anything when the park is unknown.
        {
            const float outside[3] = {9000, 250, 181};
            CHECK(Choose(outside, 0, park, true, rebecca, -kHalfPi, inCar).source == Source::Beside);
            const float scripted[3] = {6877, 250, 181};
            CHECK(Choose(scripted, 0, park, false, rebecca, -kHalfPi, inCar).source == Source::Beside);
        }
        // Small moves (a hidden unit settling between two spectating frames) aren't a script op.
        {
            const float settled[3] = {park[0] + 3, park[1] - 40, park[2]};
            CHECK(!MovedSincePark(settled, park));
            CHECK(Choose(settled, 0, park, true, rebecca, -kHalfPi, inCar).source == Source::Beside);
        }
        // No zone anywhere (or every check says no): on the watched character.
        CHECK(Choose(park, 0, park, true, rebecca, -kHalfPi, [](const float*) { return false; }).source == Source::OnOther);
        // The demo end's cut: the game's when valid, else the partner's, else 0.
        CHECK(SafeCameraCut(3, -1) == 3);
        CHECK(SafeCameraCut(19, 5) == 19);
        CHECK(SafeCameraCut(0xFFFFFFFFu, 5) == 5);
        CHECK(SafeCameraCut(0xFFFFFFFFu, -1) == 0);
        CHECK(SafeCameraCut(20, 20) == 0);
        CHECK(SafeCameraCut(25, 19) == 19);
    }
}

// Review finding 3: the ranges remote values are checked against before they reach the game.
void TestRemoteRanges()
{
    CHECK(ValidWeapon(0) && ValidWeapon(3) && ValidWeapon(24) && !ValidWeapon(25) && !ValidWeapon(0xFFFFFFFF));
    // Packed motions: 16 banks; 0xFFFF is none (never played as a motion).
    CHECK(MotionShapeOk(0x0309) && MotionShapeOk(0x0F00) && !MotionShapeOk(0x1000) && !MotionShapeOk(0xFFFF) && !MotionShapeOk(0x8001));
    CHECK(MotionBank(0x0309) == 3 && MotionBank(0x0F12) == 15);
    CHECK(MotionInBank(0x0309, 10) && !MotionInBank(0x0309, 9) && !MotionInBank(0x0300, 0));
    CHECK(ValidZombieVariant(0) && ValidZombieVariant(2) && !ValidZombieVariant(3) && !ValidZombieVariant(0xFF));
    CHECK(ValidSpiderSurface(0) && ValidSpiderSurface(2) && !ValidSpiderSurface(3) && !ValidSpiderSurface(0xFF));
    CHECK(ValidMotionSpeed(0.0f) && ValidMotionSpeed(1.0f) && ValidMotionSpeed(kMaxMotionSpeed) && !ValidMotionSpeed(-1.0f) &&
          !ValidMotionSpeed(kMaxMotionSpeed + 1.0f));
}

// The players' push (player_push.h): solid, pass through, give way.
namespace
{
    using enhanced::coop::push::Frame;
    using enhanced::coop::push::Mode;
    using enhanced::coop::push::Policy;
    using enhanced::coop::push::Why;

    // Local at (lx, 0), puppet at (px, 0), contact 50, frame n (33 ms each).
    Frame At(float lx, float px, uint32_t n)
    {
        Frame f;
        f.present = true;
        f.local[0] = lx;
        f.puppet[0] = px;
        f.contact = 50.0f;
        f.nowMs = 1000 + n * 33;
        return f;
    }
}

void TestPlayerPush()
{
    namespace push = enhanced::coop::push;
    // Absent: solid, nothing to do.
    {
        Policy p;
        Frame f;
        CHECK(p.Update(f) == Mode::Solid && p.Step()[0] == 0.0f);
    }
    // Walking into a standing puppet: solid all the way (the game's push-out blocks); shallow overlaps stay solid.
    {
        Policy p;
        CHECK(p.Update(At(0, 200, 0)) == Mode::Solid);
        uint32_t n = 1;
        for (float x = 10; x <= 160; x += 10, ++n)
            CHECK(p.Update(At(x, 200, n)) == Mode::Solid);
        CHECK(p.Update(At(165, 200, n++)) == Mode::Solid); // 35 apart, overlapping by 15 (the both-walking case)
        CHECK(p.Update(At(175, 200, n++)) == Mode::Solid); // 25 apart: deep, but no jump: the push-out separates them
    }
    // This player's character jumps onto the puppet (a door, a warp, a teleport): pass through until apart.
    {
        Policy p;
        CHECK(p.Update(At(0, 300, 0)) == Mode::Solid);
        CHECK(p.Update(At(290, 300, 1)) == Mode::Ghost && p.LastWhy() == Why::Arrived);
        CHECK(p.Update(At(320, 300, 2)) == Mode::Ghost);  // 20 apart
        CHECK(p.Update(At(352, 300, 3)) == Mode::Ghost);  // 52: touching + 2, not yet apart
        CHECK(p.Update(At(357, 300, 4)) == Mode::Solid && p.LastWhy() == Why::Apart);
    }
    // Arrived through a door: the first frame with the puppet in the room, flagged by the caller.
    {
        Policy p;
        Frame f = At(100, 110, 0);
        f.localArrived = true;
        CHECK(p.Update(f) == Mode::Ghost && p.LastWhy() == Why::Arrived);
        // Not overlapping when it arrives: solid.
        Policy q;
        Frame g = At(100, 300, 0);
        g.localArrived = true;
        CHECK(q.Update(g) == Mode::Solid);
    }
    // The puppet arrives on this player's character (it came through the door this player stands in):
    // this player steps away from it, then it is solid.
    {
        Policy p;
        CHECK(p.Update(At(100, 500, 0)) == Mode::Solid);
        CHECK(p.Update(At(100, 80, 1)) == Mode::GiveWay && p.LastWhy() == Why::PuppetJump);
        CHECK(Near(p.Step()[0], push::kGiveWayStep) && Near(p.Step()[1], 0.0f)); // away from it (+x)
        float x = 100;
        uint32_t n = 2;
        while (p.Current() == Mode::GiveWay && n < 40)
        {
            x += p.Step()[0];
            p.Update(At(x, 80, n++));
        }
        CHECK(p.Current() == Mode::Solid && p.LastWhy() == Why::Apart && x >= 80.0f + 50.0f + push::kApartMargin && n < 12);
    }
    // ... appearing on the same spot (the first frame it is in the room): forward, along this player's yaw.
    {
        Policy p;
        Frame f = At(100, 100, 0);
        f.localYaw = 1.5707963f; // facing +x
        CHECK(p.Update(f) == Mode::GiveWay);
        CHECK(Near(p.Step()[0], push::kGiveWayStep) && Near(p.Step()[1], 0.0f, 1e-3f));
        f.localYaw = 0.0f;       // facing +z
        f.nowMs += 33;
        CHECK(p.Update(f) == Mode::GiveWay && Near(p.Step()[1], push::kGiveWayStep));
    }
    // ... against a wall (no progress): pass through until apart.
    {
        Policy p;
        CHECK(p.Update(At(100, 500, 0)) == Mode::Solid);
        CHECK(p.Update(At(100, 90, 1)) == Mode::GiveWay);
        uint32_t n = 2;
        for (; n < 30 && p.Current() == Mode::GiveWay; ++n)
            p.Update(At(100.5f, 90, n));
        CHECK(p.Current() == Mode::Ghost && p.LastWhy() == Why::NoProgress);
        CHECK((n - 2) * 33 >= push::kNoProgressMs && (n - 2) * 33 < push::kNoProgressMs + 70);
        CHECK(p.Update(At(144, 90, n)) == Mode::Ghost);  // 54 apart: touching + 4, apart is touching + 6
        CHECK(p.Update(At(150, 90, n + 1)) == Mode::Solid);
    }
    // Centres on top of each other without a puppet jump (the push would have no direction): pass through.
    {
        Policy p;
        CHECK(p.Update(At(100, 300, 0)) == Mode::Solid);
        CHECK(p.Update(At(100, 102, 1)) == Mode::GiveWay); // a puppet jump: give way, not this
        Policy a;
        Frame f = At(100, 101, 0);
        f.localArrived = true;                             // this player came in on it: pass through
        CHECK(a.Update(f) == Mode::Ghost && a.LastWhy() == Why::Arrived);
        Policy q;
        CHECK(q.Update(At(100, 170, 0)) == Mode::Solid);
        CHECK(q.Update(At(100, 140, 1)) == Mode::Solid);
        CHECK(q.Update(At(100, 102, 2)) == Mode::Ghost && q.LastWhy() == Why::Degenerate);
    }
    // A grab or damage state on either: pass through until it ends and they are apart.
    {
        Policy p;
        CHECK(p.Update(At(100, 160, 0)) == Mode::Solid);
        Frame f = At(100, 140, 1);
        f.held = true;
        CHECK(p.Update(f) == Mode::Ghost && p.LastWhy() == Why::Held);
        f = At(100, 120, 2);
        f.held = true;
        CHECK(p.Update(f) == Mode::Ghost);
        CHECK(p.Update(At(100, 120, 3)) == Mode::Ghost);   // released, still overlapping
        CHECK(p.Update(At(100, 160, 4)) == Mode::Solid);
        f = At(100, 400, 5);                                 // held while far apart: no push to keep off anyway
        f.held = true;
        CHECK(p.Update(f) == Mode::Ghost);
        CHECK(p.Update(At(100, 400, 6)) == Mode::Solid);
    }
    // A doorway: pushing into a puppet that doesn't move; pass through after kStallMs.
    {
        // Walked up to it (no jump), 48 apart.
        uint32_t n = 0;
        auto approach = [&](Policy& pol) {
            for (float x = 0; x <= 100; x += 10)
                CHECK(pol.Update(At(x, 148, n++)) == Mode::Solid);
        };
        Policy p;
        approach(p);
        auto pushing = [&](float px) {
            Frame f = At(100, px, n++);
            f.move[0] = 10.0f; // into it (+x, the puppet is at +x)
            return p.Update(f);
        };
        uint32_t start = n;
        while (p.Current() == Mode::Solid && n < 200)
            pushing(148);
        CHECK(p.Current() == Mode::Ghost && p.LastWhy() == Why::Stall);
        uint32_t ms = (n - start - 1) * 33;
        CHECK(ms >= push::kStallMs && ms < push::kStallMs + 70);
        // A puppet that gives way (the stander is pushed a little each frame) never stalls.
        Policy q;
        approach(q);
        float px = 148;
        for (int i = 0; i < 200; ++i)
        {
            px += 3.0f;
            Frame f = At(px - 48, px, n++);
            f.move[0] = 10.0f;
            CHECK(q.Update(f) == Mode::Solid);
        }
        // Moving away from it, or standing still in contact: no stall.
        Policy r;
        approach(r);
        for (int i = 0; i < 200; ++i)
        {
            Frame f = At(100, 148, n++);
            f.move[0] = i % 2 ? -10.0f : 0.0f;
            CHECK(r.Update(f) == Mode::Solid);
        }
    }
    // The puppet leaves the room (parked) and comes back: a new arrival.
    {
        Policy p;
        CHECK(p.Update(At(100, 120, 0)) == Mode::GiveWay); // first frame present, overlapping: it arrived
        Frame gone;
        CHECK(p.Update(gone) == Mode::Solid && p.LastWhy() == Why::Absent);
        CHECK(p.Update(At(100, 400, 2)) == Mode::Solid);
    }
}

// The puppet's damage and grab bits and grab phase (puppet_held.h) follow the remote player's state.
void TestPuppetHeld()
{
    using enhanced::coop::held::Action;
    using enhanced::coop::held::Frame;
    using enhanced::coop::held::kConfirmMs;
    using enhanced::coop::held::kHeldBits;
    using enhanced::coop::held::kHeldStatus;
    using enhanced::coop::held::Mirror;
    using enhanced::coop::held::Why;
    // The puppet's bits and phase after the loader applies an action, as DrivePuppet does.
    struct Puppet
    {
        uint32_t bits = 0, phase = 0, status = 0;
        bool attacker = false;
        void Apply(const Action& a)
        {
            if (a.setBits)
                bits |= kHeldBits;
            if (a.clearBits)
                bits &= ~kHeldBits;
            if (a.release)
            {
                phase = 0;
                status &= ~kHeldStatus;
                attacker = false;
            }
        }
    };
    auto step = [](Mirror& m, Puppet& p, bool remote, uint32_t ms) {
        Frame f;
        f.remoteHeld = remote;
        f.bits = p.bits;
        f.phase = p.phase;
        f.nowMs = ms;
        Action a = m.Update(f);
        p.Apply(a);
        return a;
    };
    // The bug: a zombie here grabbed the puppet (the damage entry set 0x300, the zombie wrote phases),
    // the remote player was grabbed and released. The bits, the status and the phase go back with the release.
    {
        Mirror m;
        Puppet p;
        uint32_t t = 0;
        CHECK(!step(m, p, false, t += 33).held && p.bits == 0);
        p.bits |= 0x300 | 1; // the damage entry ran on the puppet (bit 0x1: the player push's, kept)
        p.status |= 0x180 | 0x2000; // and its damage state's start (0x2000: not ours, kept)
        p.attacker = true;
        p.phase = 0;
        Action a = step(m, p, false, t += 33);
        CHECK(a.held && a.changed && m.LastWhy() == Why::LocalHit && !a.setBits && !a.clearBits && p.bits == 0x301);
        p.phase = 1; // the zombie's grab phases
        CHECK(step(m, p, false, t += 33).held);
        a = step(m, p, true, t += 33); // the remote state shows the grab
        CHECK(a.held && !a.changed && p.bits == 0x301);
        for (int i = 0; i < 100; ++i)
        {
            p.phase = 1 + i / 30;
            CHECK(step(m, p, true, t += 33).held);
        }
        a = step(m, p, false, t += 33); // released on the remote PC
        CHECK(!a.held && a.changed && m.LastWhy() == Why::Released && a.clearBits && a.release);
        CHECK(p.bits == 1 && p.phase == 0 && p.status == 0x2000 && !p.attacker);
        a = step(m, p, false, t += 33);
        CHECK(!a.held && !a.changed && !a.clearBits && !a.release);
        // Grabbed again: the same again (the bug left 0x300 set, so no zombie attacked a second time).
        for (int round = 0; round < 3; ++round)
        {
            p.bits |= 0x300;
            p.status |= 0x180;
            CHECK(step(m, p, false, t += 33).held);
            p.phase = 2;
            for (int i = 0; i < 40; ++i)
                CHECK(step(m, p, i > 3, t += 33).held);
            CHECK(!step(m, p, false, t += 33).held && p.bits == 1 && p.phase == 0 && p.status == 0x2000);
        }
    }
    // The remote player is hit or grabbed by something this PC doesn't run (a child enemy, the other PC's
    // own hit): the bits are set while the remote state says so, no grab phase is invented.
    {
        Mirror m;
        Puppet p;
        step(m, p, false, 0);
        Action a = step(m, p, true, 33);
        CHECK(a.held && a.changed && a.setBits && m.LastWhy() == Why::Remote && p.bits == kHeldBits && p.phase == 0);
        // The game's own bit changes in between (0x200 cleared mid-state) are put back while held.
        p.bits &= ~0x200u;
        a = step(m, p, true, 66);
        CHECK(a.setBits && p.bits == kHeldBits);
        a = step(m, p, false, 99);
        CHECK(a.clearBits && a.release && p.bits == 0 && p.phase == 0);
    }
    // A local hit the remote state never shows (dropped on the other PC): held for kConfirmMs, then free.
    {
        Mirror m;
        Puppet p;
        step(m, p, false, 1000);
        p.bits |= 0x100;
        Action a = step(m, p, false, 1033);
        CHECK(a.held && a.setBits && p.bits == kHeldBits); // both bits, as a grab sets them
        uint32_t t = 1033;
        while (step(m, p, false, t += 33).held && t < 5000)
        {
        }
        CHECK(t - 1033 >= kConfirmMs && t - 1033 < kConfirmMs + 40);
        CHECK(m.LastWhy() == Why::Expired && p.bits == 0);
    }
    // A grab phase written while free (the damage entry's bits went unseen) counts as a local hit too.
    {
        Mirror m;
        Puppet p;
        step(m, p, false, 0);
        p.phase = 1;
        Action a = step(m, p, false, 33);
        CHECK(a.held && a.setBits && m.LastWhy() == Why::LocalHit);
        a = step(m, p, true, 66);
        a = step(m, p, false, 99);
        CHECK(!a.held && a.release && p.phase == 0 && p.bits == 0);
    }
    // The remote player dying keeps it held; a hit while the remote is already held needs no confirmation.
    {
        Mirror m;
        Puppet p;
        step(m, p, true, 0);
        CHECK(p.bits == kHeldBits);
        p.phase = 3;
        CHECK(step(m, p, true, 33).held);
        Action a = step(m, p, false, 66);
        CHECK(!a.held && a.release && p.phase == 0 && p.bits == 0);
        // No pending hit left over: the next frame stays free.
        CHECK(!step(m, p, false, 99).held);
    }
    // The first frame (driven again, after the AI or a capture): stale bits and phase are read, not taken
    // as a hit, and cleared.
    {
        Mirror m;
        Puppet p;
        p.bits = 0x301;
        p.phase = 1;
        Action a = step(m, p, false, 0);
        CHECK(!a.held && !a.changed && a.clearBits && a.release && p.bits == 1 && p.phase == 0);
        CHECK(!step(m, p, false, 33).held);
        // Reset: the same again.
        m.Reset();
        p.bits = 0x300;
        a = step(m, p, false, 66);
        CHECK(!a.held && a.clearBits && p.bits == 0);
        // A capture cleared the bits of a held puppet: the next frame sets them again.
        Mirror h;
        Puppet q;
        step(h, q, true, 0);
        q.bits = 0;
        CHECK(step(h, q, true, 33).setBits && q.bits == kHeldBits);
    }
}

    // puppet_struggle.h: the remote player's presses become the puppet's struggles on the owner's PC.
    void TestPuppetStruggle()
    {
        using namespace enhanced::coop::struggle;
        Relay r;
        CHECK(!r.Take(0));
        r.OnRemote(500, true, 0); // the first state only sets the base: no presses yet
        CHECK(r.Pending() == 0 && !r.Take(0));
        r.OnRemote(502, true, 30); // two presses
        CHECK(r.Take(31) && r.Take(32) && !r.Take(33));
        CHECK(r.Received() == 2 && r.Taken() == 2);
        r.OnRemote(503, true, 60);
        CHECK(!r.Take(60 + kFreshMs + 1)); // too old: dropped
        CHECK(!r.Take(470));
        r.OnRemote(505, true, 500);
        r.OnRemote(506, false, 530); // free again: the waiting presses belong to the hold that ended
        CHECK(r.Pending() == 0 && !r.Take(531));
        r.Reset();
        r.OnRemote(0xFFFF, true, 600); // the counter wraps
        r.OnRemote(1, true, 630);
        CHECK(r.Pending() == 2);
        r.OnRemote(1000, true, 660); // a long gap: capped
        CHECK(r.Pending() == kMaxPending);
        r.Reset();
        r.OnRemote(7, true, 700);
        CHECK(r.Pending() == 0);
        // Weights: a gamepad's, the Cerberus pin's halving in Danger.
        CHECK(PuppetWeight(false, 1.5f, false, 2) == 1.0f);
        CHECK(PuppetWeight(true, 1.5f, false, 0) == 1.5f);
        CHECK(PuppetWeight(true, 1.5f, true, 2) == 0.75f);
        CHECK(PuppetWeight(false, 1.5f, true, 1) == 1.0f);
    }

// spectate.h: the spectator's freeze, the switch-character button's watch.
void TestSpectateFreeze()
{
    using namespace enhanced::coop::spectate;
    FreezeFrame f;
    f.spectating = true;
    f.connected = true;
    f.mainPhase = true;
    f.sinceStateMs = 30;
    CHECK(FreezeWanted(f) == FreezeWhy::None); // the other player moves
    f.remoteFrozen = true;
    CHECK(FreezeWanted(f) == FreezeWhy::Frozen); // its inventory, a door, a message
    f.remoteFrozen = false;
    f.sinceStateMs = kStaleMs - 1;
    CHECK(FreezeWanted(f) == FreezeWhy::None); // a late packet isn't a stop
    f.sinceStateMs = kStaleMs;
    CHECK(FreezeWanted(f) == FreezeWhy::Stale); // its game loads
    f.sinceStateMs = 30;
    f.remoteElsewhere = true;
    CHECK(FreezeWanted(f) == FreezeWhy::Elsewhere); // it went through a door; this PC follows next
    f.remoteFrozen = true;
    CHECK(FreezeWanted(f) == FreezeWhy::Frozen); // the first reason wins (the log names it)
    // Never: a player who plays, no connection, or this PC's own event, door or load.
    FreezeFrame p = f;
    p.spectating = false;
    CHECK(FreezeWanted(p) == FreezeWhy::None);
    p = f;
    p.connected = false;
    CHECK(FreezeWanted(p) == FreezeWhy::None);
    p = f;
    p.mainPhase = false;
    CHECK(FreezeWanted(p) == FreezeWhy::None);
    CHECK(std::string(FreezeWhyText(FreezeWhy::Stale)).find("loading") != std::string::npos);
}

// spectate.h Away: the button's watch and SpectateStart, in one room (Camera), apart (Follow, any number of rooms),
// back (Return), the other player coming to our character's room, refusals and stops.
// The veil (veil.h): the change waits for the frozen frame, the fade-in for the blur's time and a settled room.
void TestVeil()
{
    namespace vl = enhanced::coop::veil;
    auto frame = [](uint32_t ms, uint32_t state, bool blurDone = false, bool settled = true, bool filter = true) {
        vl::Frame f;
        f.nowMs = ms;
        f.filter = filter;
        f.filterState = state;
        f.blurDone = blurDone;
        f.settled = settled;
        return f;
    };
    {
        // A change: start, the frozen frame two frames later (apply), the blur's time (fade-in), off (done).
        vl::Veil v;
        CHECK(v.Current() == vl::Stage::Idle && !v.Covering());
        CHECK(v.Begin(1000));
        CHECK(v.Covering() && v.Pending());
        auto s = v.Update(frame(1000, 0));
        CHECK(s.start && !s.apply);
        s = v.Update(frame(1033, 2));
        CHECK(!s.start && !s.apply && v.Current() == vl::Stage::Out);
        s = v.Update(frame(1066, 3));
        CHECK(s.apply && !s.unveiled && v.Current() == vl::Stage::Black && !v.Pending());
        s = v.Update(frame(1100, 3, false));
        CHECK(!s.fadeIn);
        s = v.Update(frame(1600, 3, true, false)); // a load: not settled
        CHECK(!s.fadeIn);
        s = v.Update(frame(1700, 3, true, true));
        CHECK(s.fadeIn && v.Current() == vl::Stage::In && !v.Covering());
        s = v.Update(frame(1800, 4));
        CHECK(!s.done);
        s = v.Update(frame(2100, 0));
        CHECK(s.done && v.Current() == vl::Stage::Idle);
    }
    {
        // A second change while waiting for the frozen frame waits too; one while it shows runs at once.
        vl::Veil v;
        CHECK(v.Begin(0));
        v.Update(frame(0, 0));
        CHECK(v.Begin(10));
        auto s = v.Update(frame(66, 3));
        CHECK(s.apply);
        CHECK(!v.Begin(100));
        CHECK(v.Current() == vl::Stage::Black);
        s = v.Update(frame(700, 3, true));
        CHECK(s.fadeIn);
        CHECK(!v.Begin(800)); // the fade-in is on: at once (seen)
    }
    {
        // No filter: the change runs at once (unveiled), no sound or filter start.
        vl::Veil v;
        CHECK(v.Begin(0));
        auto s = v.Update(frame(0, 0, false, true, false));
        CHECK(!s.start && s.apply && s.unveiled && s.done && v.Current() == vl::Stage::Idle);
    }
    {
        // The frozen frame never comes: the change runs after kOutMs anyway.
        vl::Veil v;
        v.Begin(0);
        CHECK(v.Update(frame(0, 0)).start);
        CHECK(!v.Update(frame(vl::kOutMs - 1, 1)).apply);
        auto s = v.Update(frame(vl::kOutMs, 1));
        CHECK(s.apply && s.unveiled && s.done);
    }
    {
        // A handshake's cover: the frozen frame stays until the change (Begin) comes, even past the blur's time.
        vl::Veil v;
        v.Cover(0);
        CHECK(v.Covering() && !v.Pending());
        CHECK(v.Update(frame(0, 0)).start);
        auto s = v.Update(frame(66, 3));
        CHECK(!s.apply && v.Current() == vl::Stage::Black);
        s = v.Update(frame(2000, 3, true));
        CHECK(!s.fadeIn); // no change yet
        CHECK(!v.Begin(2100)); // the commit: runs at once, hidden
        s = v.Update(frame(2133, 3, true));
        CHECK(s.fadeIn);
    }
    {
        // A cover whose change comes before the frozen frame: it waits for it.
        vl::Veil v;
        v.Cover(0);
        v.Update(frame(0, 0));
        CHECK(v.Begin(33));
        auto s = v.Update(frame(66, 3));
        CHECK(s.apply);
    }
    {
        // A cover cancelled (no swap): fades in once the frozen frame shows and the room is settled, blur or not.
        vl::Veil v;
        v.Cover(0);
        v.Update(frame(0, 0));
        v.Cancel();
        auto s = v.Update(frame(66, 3));
        CHECK(!s.apply && !s.fadeIn);
        s = v.Update(frame(100, 3, false));
        CHECK(s.fadeIn);
    }
    {
        // A load resets the filter under the frozen frame: lost, no fade-in.
        vl::Veil v;
        v.Begin(0);
        v.Update(frame(0, 0));
        v.Update(frame(66, 3));
        auto s = v.Update(frame(500, 0, false, false));
        CHECK(s.lost && s.done && !s.fadeIn && v.Current() == vl::Stage::Idle);
    }
    {
        // A room that never settles: the fade-in after kBlackMaxMs.
        vl::Veil v;
        v.Begin(0);
        v.Update(frame(0, 0));
        v.Update(frame(66, 3));
        CHECK(!v.Update(frame(66 + vl::kBlackMaxMs - 1, 3, true, false)).fadeIn);
        CHECK(v.Update(frame(66 + vl::kBlackMaxMs, 3, true, false)).fadeIn);
        // A filter that never reports off: done after kInMaxMs.
        CHECK(!v.Update(frame(66 + vl::kBlackMaxMs + vl::kInMaxMs - 1, 4)).done);
        CHECK(v.Update(frame(66 + vl::kBlackMaxMs + vl::kInMaxMs, 4)).done);
    }
    CHECK(std::strcmp(vl::StageText(vl::Stage::Black), "black") == 0);
}

void TestSpectateAway()
{
    using namespace enhanced::coop::spectate;
    AwayFrame base;
    base.session = true;
    base.mainPhase = true;
    base.otherConnected = true;
    base.otherHere = true;
    base.cameraTarget = kCameraControlled;
    Away a;
    // Nothing without the button or a caller.
    AwayStep s = a.Update(base);
    CHECK(!s.cameraOn && !s.followStart && s.refused == Refusal::None && a.Mode() == AwayMode::Off && !a.Watching());
    // The button in one room: Camera; the button again: back, the camera put back.
    AwayFrame f = base;
    f.pressed = true;
    s = a.Update(f);
    CHECK(s.cameraOn && a.Mode() == AwayMode::Camera && a.Watching() && !a.Spectating());
    f = base;
    f.cameraTarget = kCameraPartner;
    s = a.Update(f);
    CHECK(!s.cameraOn && !s.cameraOff && a.Mode() == AwayMode::Camera);
    f.pressed = true;
    s = a.Update(f);
    CHECK(s.cameraOff && s.why == StopWhy::Pressed && a.Mode() == AwayMode::Off && !a.Watching());
    // Refused at the press: no one, the other spectates, a script's camera, our character hurt. Out of the main phase, or a
    // split's spectator: nothing at all.
    struct RefCase
    {
        void (*change)(AwayFrame&);
        Refusal want;
    };
    const RefCase refs[] = {
        {[](AwayFrame& g) { g.otherConnected = false; }, Refusal::NoOne},
        {[](AwayFrame& g) { g.otherSpectating = true; }, Refusal::NotPlaying},
        {[](AwayFrame& g) { g.cameraTarget = 2; }, Refusal::Busy},
        {[](AwayFrame& g) { g.ownHurt = true; }, Refusal::Busy},
        {[](AwayFrame& g) { g.mainPhase = false; }, Refusal::None},
        {[](AwayFrame& g) { g.storySpectating = true; }, Refusal::None},
    };
    for (const auto& r : refs)
    {
        AwayFrame g = base;
        g.pressed = true;
        r.change(g);
        s = a.Update(g);
        CHECK(s.refused == r.want && !s.cameraOn && !s.followStart && a.Mode() == AwayMode::Off && !a.Watching());
    }
    // Apart at the press: Follow at once (no "another room" refusal any more), through any number of rooms; the button
    // again: Return (this PC shows another room), then back once it is in our character's room.
    f = base;
    f.otherHere = false;
    f.pressed = true;
    s = a.Update(f);
    CHECK(s.followStart && !s.cameraOn && a.Mode() == AwayMode::Follow && a.Spectating() && a.Following());
    AwayFrame follow = base;
    follow.otherHere = false;
    for (int door = 0; door < 5; door++)
    {
        AwayFrame g = follow;
        g.mainPhase = door % 2 == 0; // the follow's doors and loads (not the main phase) don't end it
        s = a.Update(g);
        CHECK(!s.followEnd && !s.returnStart && a.Mode() == AwayMode::Follow);
    }
    f = follow;
    f.pressed = true;
    s = a.Update(f);
    CHECK(s.returnStart && s.why == StopWhy::Pressed && a.Mode() == AwayMode::Return && a.Spectating() && !a.Following());
    f = follow;
    f.mainPhase = false; // the warp's load
    f.inOwnRoom = true;
    CHECK(!a.Update(f).followEnd && a.Mode() == AwayMode::Return);
    f.mainPhase = true;
    s = a.Update(f);
    CHECK(s.followEnd && a.Mode() == AwayMode::Off && !a.Spectating());
    // Stopped while this PC already shows our character's room: back at once, no warp.
    f = base;
    f.otherHere = false;
    f.pressed = true;
    CHECK(a.Update(f).followStart);
    f = follow;
    f.inOwnRoom = true;
    f.pressed = true;
    s = a.Update(f);
    CHECK(s.followEnd && !s.returnStart && a.Mode() == AwayMode::Off);
    // In one room, the other player leaves: Camera goes to Follow (the camera put back first).
    f = base;
    f.pressed = true;
    CHECK(a.Update(f).cameraOn);
    f = base;
    f.cameraTarget = kCameraPartner;
    f.otherHere = false;
    s = a.Update(f);
    CHECK(s.cameraOff && s.followStart && a.Mode() == AwayMode::Follow && a.Watching());
    // ... and comes back into the room our character is in, this PC with it: the follow ends there, the watch goes on in
    // that room (Camera from the next frame).
    f = follow;
    f.inOwnRoom = true;
    f.otherInOwnRoom = true;
    s = a.Update(f);
    CHECK(s.followEnd && a.Mode() == AwayMode::Off && a.Watching());
    // The follow's end is still being done (the veil, our character's way back): nothing starts meanwhile, even with
    // the other player's character still the one this PC shows ("not here").
    AwayFrame settle = base;
    settle.settling = true;
    settle.otherHere = false;
    s = a.Update(settle);
    CHECK(!s.followStart && !s.cameraOn && a.Mode() == AwayMode::Off && a.Watching());
    s = a.Update(base);
    CHECK(s.cameraOn && a.Mode() == AwayMode::Camera);
    // Camera ends by itself (cameraOff each time: the glue puts the camera back only while it is still the partner's);
    // the button's watch ends with these (a caller's would start again).
    AwayFrame on = base;
    on.cameraTarget = kCameraPartner;
    struct StopCase
    {
        void (*change)(AwayFrame&);
        StopWhy why;
        bool cameraOff;
    };
    const StopCase stops[] = {
        {[](AwayFrame& g) { g.otherSpectating = true; }, StopWhy::Left, true},
        {[](AwayFrame& g) { g.otherConnected = false; }, StopWhy::Left, true},
        {[](AwayFrame& g) { g.ownHurt = true; }, StopWhy::Hurt, true},
        {[](AwayFrame& g) { g.mainPhase = false; }, StopWhy::Phase, true},
        {[](AwayFrame& g) { g.cameraTarget = 2; }, StopWhy::Camera, true},
        {[](AwayFrame& g) { g.session = false; }, StopWhy::Session, true},
        {[](AwayFrame& g) { g.storySpectating = true; }, StopWhy::Session, true},
    };
    for (const auto& c : stops)
    {
        a.Reset();
        AwayFrame g = base;
        g.pressed = true;
        CHECK(a.Update(g).cameraOn);
        g = on;
        c.change(g);
        s = a.Update(g);
        CHECK(s.cameraOff == c.cameraOff && s.why == c.why && a.Mode() == AwayMode::Off && !a.Watching());
        CHECK(std::string(StopWhyText(c.why)) != "-");
    }
    // The camera change comes a few frames after the step (the veil): our own target meanwhile isn't a script's.
    a.Reset();
    f = base;
    f.pressed = true;
    CHECK(a.Update(f).cameraOn);
    s = a.Update(base);
    CHECK(!s.cameraOff && s.why == StopWhy::None && a.Mode() == AwayMode::Camera && a.Watching());
    CHECK(CameraTaken(2) && !CameraTaken(kCameraControlled) && !CameraTaken(kCameraPartner));
    // A caller's spectate watched only here (stayHere, a reunite wait at a Check door): no follow; the camera watch while
    // the other player is in this room, back to our character when it leaves, again when it comes back.
    a.Reset();
    f = base;
    f.called = true;
    f.stayHere = true;
    f.otherHere = false;
    s = a.Update(f);
    CHECK(!s.followStart && !s.cameraOn && a.Mode() == AwayMode::Off);
    f.otherHere = true;
    CHECK(a.Update(f).cameraOn && a.Mode() == AwayMode::Camera);
    f.cameraTarget = kCameraPartner;
    f.otherHere = false;
    s = a.Update(f);
    CHECK(s.cameraOff && !s.followStart && s.why == StopWhy::Left && a.Mode() == AwayMode::Off);
    f.cameraTarget = kCameraControlled;
    f.otherHere = true;
    CHECK(a.Update(f).cameraOn);
    // Follow ends when the other player stops playing or drops: Return.
    a.Reset();
    f = base;
    f.otherHere = false;
    f.pressed = true;
    CHECK(a.Update(f).followStart);
    f = follow;
    f.otherSpectating = true;
    s = a.Update(f);
    CHECK(s.returnStart && a.Mode() == AwayMode::Return && !a.Watching());
    // A caller (SpectateStart): starts when it can (waits through a hurt or a script camera), the button does nothing
    // during it, it follows, and its stop returns. Its Camera survives our hit: it starts again.
    a.Reset();
    AwayFrame c = base;
    c.called = true;
    c.otherHere = false;
    c.ownHurt = true;
    CHECK(!a.Update(c).followStart && a.Mode() == AwayMode::Off);
    c.ownHurt = false;
    s = a.Update(c);
    CHECK(s.followStart && a.Mode() == AwayMode::Follow && !a.Watching());
    c = follow;
    c.called = true;
    c.pressed = true;
    s = a.Update(c);
    CHECK(!s.returnStart && s.refused == Refusal::None && a.Mode() == AwayMode::Follow && !a.Watching());
    c.pressed = false;
    c.inOwnRoom = true;
    c.otherInOwnRoom = true; // the other player came: back in our room, the camera watch next
    CHECK(a.Update(c).followEnd);
    c = base;
    c.called = true;
    CHECK(a.Update(c).cameraOn && a.Mode() == AwayMode::Camera);
    c.cameraTarget = kCameraPartner;
    c.ownHurt = true;
    s = a.Update(c);
    CHECK(s.cameraOff && s.why == StopWhy::Hurt && a.Mode() == AwayMode::Off);
    c.ownHurt = false;
    c.cameraTarget = kCameraControlled;
    CHECK(a.Update(c).cameraOn); // again
    c.cameraTarget = kCameraPartner;
    c.called = false;
    s = a.Update(c);
    CHECK(s.cameraOff && s.why == StopWhy::Called && a.Mode() == AwayMode::Off);
    // A caller's stop while following: Return.
    c = base;
    c.called = true;
    c.otherHere = false;
    CHECK(a.Update(c).followStart);
    c = follow;
    s = a.Update(c);
    CHECK(s.returnStart && s.why == StopWhy::Called && a.Mode() == AwayMode::Return);
    // The label a caller gives.
    CHECK(LabelFormatOk("Waiting for %s to reunite") && LabelFormatOk("Waiting") && LabelFormatOk("Spectating %s"));
    CHECK(!LabelFormatOk(nullptr) && !LabelFormatOk("") && !LabelFormatOk("%s and %s") && !LabelFormatOk("%d") && !LabelFormatOk("100%"));
    CHECK(!LabelFormatOk("a\nb") && !LabelFormatOk("0123456789012345678901234567890123456789x"));
    a.Reset();
    CHECK(a.Mode() == AwayMode::Off && !a.Watching());
}

// Hold to swap (swap.h): the button's short press and hold (2 s), the request that stays after the release, the
// press that cancels it, the spent request.
void TestSwapHold()
{
    using namespace enhanced::coop::swap;
    CHECK(kHoldMs == 2000);
    Hold h;
    // A short press: the watch's toggle on the release, no request.
    CHECK(!h.Update(true, true, 1000).shortPress);
    CHECK(!h.Update(true, true, 1200).requestStart);
    auto s = h.Update(false, true, 1300);
    CHECK(s.shortPress && !s.requestStart && !s.requestEnd && h.Current() == Hold::Stage::Idle);
    // Held for 2 s: one requestStart at 2000 ms, none before; the release keeps the request (no shortPress, no end).
    h.Update(true, true, 2000);
    CHECK(!h.Update(true, true, 3999).requestStart);
    s = h.Update(true, true, 4000);
    CHECK(s.requestStart && h.Requesting() && h.Current() == Hold::Stage::Requesting);
    CHECK(!h.Update(true, true, 4100).requestStart);
    CHECK(h.HeldMs(4100) == 2100);
    s = h.Update(false, true, 4200);
    CHECK(!s.requestEnd && !s.shortPress && h.Requesting() && h.Current() == Hold::Stage::Waiting);
    s = h.Update(false, true, 9000); // it waits as long as it takes
    CHECK(!s.requestEnd && h.Requesting());
    // Pressed again: cancelled at once, the press toggles nothing, and holding it on asks nothing.
    s = h.Update(true, true, 9100);
    CHECK(s.requestEnd && !s.shortPress && !h.Requesting() && h.Current() == Hold::Stage::Spent);
    CHECK(!h.Update(true, true, 12000).requestStart);
    s = h.Update(false, true, 12100);
    CHECK(!s.shortPress && h.Current() == Hold::Stage::Idle);
    // Cancel then hold again: a new request 2 s after the new press.
    h.Update(true, true, 13000);
    CHECK(!h.Update(true, true, 14999).requestStart);
    CHECK(h.Update(true, true, 15000).requestStart);
    // Answered (swapped or refused): spent until the button is let go, even held for long.
    CHECK(h.Spend());
    CHECK(h.Current() == Hold::Stage::Spent && !h.Requesting());
    s = h.Update(true, true, 20000);
    CHECK(!s.requestStart && !s.shortPress && !s.requestEnd && h.Current() == Hold::Stage::Spent);
    s = h.Update(true, false, 21000); // out of the game while still held: still spent
    CHECK(h.Current() == Hold::Stage::Spent);
    s = h.Update(false, true, 22000); // let go: no short press for the spent hold
    CHECK(!s.shortPress && !s.requestEnd && h.Current() == Hold::Stage::Idle);
    CHECK(h.Update(true, true, 23000).requestStart == false);
    CHECK(h.Update(true, true, 25000).requestStart);
    // Answered after the release (waiting): spent, idle at once (the button is up).
    h.Update(false, true, 25100);
    CHECK(h.Spend() && h.Current() == Hold::Stage::Spent);
    CHECK(h.Update(false, true, 25200).shortPress == false && h.Current() == Hold::Stage::Idle);
    // Out of the game (the title, no session) ends a request, held or waiting, and forgets a press.
    h.Update(true, true, 26000);
    CHECK(h.Update(true, true, 28000).requestStart);
    s = h.Update(true, false, 28100);
    CHECK(s.requestEnd && h.Current() == Hold::Stage::Idle);
    h.Update(false, true, 28200);
    h.Update(true, true, 29000);
    h.Update(true, true, 31000);
    h.Update(false, true, 31100);
    CHECK(h.Current() == Hold::Stage::Waiting);
    s = h.Update(false, false, 31200);
    CHECK(s.requestEnd && h.Current() == Hold::Stage::Idle);
    h.Update(true, true, 32000);
    s = h.Update(true, false, 32100);
    CHECK(!s.shortPress && !s.requestEnd);
    s = h.Update(false, true, 32200);
    CHECK(!s.shortPress);
    // Spend on an idle button does nothing.
    Hold idle;
    CHECK(!idle.Spend() && idle.Current() == Hold::Stage::Idle);
}

// The refusal rules: every case, in the order the box names them.
void TestSwapEvaluate()
{
    using namespace enhanced::coop::swap;
    Conditions ok;
    ok.connected = true;
    ok.mainPhase = true;
    CHECK(Evaluate(ok) == Refusal::None);
    struct Case
    {
        void (*change)(Conditions&);
        Refusal want;
    };
    const Case cases[] = {
        {[](Conditions& c) { c.connected = false; }, Refusal::NoSession},
        {[](Conditions& c) { c.spectating = true; }, Refusal::Spectating},
        {[](Conditions& c) { c.otherSpectating = true; }, Refusal::OtherSpectating},
        {[](Conditions& c) { c.event = true; }, Refusal::Event},
        {[](Conditions& c) { c.storyForced = true; }, Refusal::Story},
        {[](Conditions& c) { c.door = true; }, Refusal::Door},
        {[](Conditions& c) { c.menu = true; }, Refusal::Menu},
        {[](Conditions& c) { c.mainPhase = false; }, Refusal::Menu},
        {[](Conditions& c) { c.hurt = true; }, Refusal::Hurt},
        {[](Conditions& c) { c.otherHurt = true; }, Refusal::Hurt},
        {[](Conditions& c) { c.otherBusy = true; }, Refusal::Door},
        {[](Conditions& c) { c.syncBusy = true; }, Refusal::Busy},
        // Spectating outranks the rest (before Billy joins there is an event now and then too).
        {[](Conditions& c) { c.spectating = true; c.event = true; c.hurt = true; }, Refusal::Spectating},
        // A split that lets the roles change hands (the Centurion's cage): the spectator may swap, the split's roles
        // don't refuse; the rest still does.
        {[](Conditions& c) { c.spectating = true; c.storyForced = true; c.handOver = true; }, Refusal::None},
        {[](Conditions& c) { c.otherSpectating = true; c.storyForced = true; c.handOver = true; }, Refusal::None},
        {[](Conditions& c) { c.spectating = true; c.storyForced = true; c.handOver = true; c.event = true; }, Refusal::Event},
        {[](Conditions& c) { c.otherSpectating = true; c.storyForced = true; c.handOver = true; c.menu = true; }, Refusal::Menu},
        {[](Conditions& c) { c.spectating = true; c.storyForced = true; }, Refusal::Spectating},
    };
    for (const auto& c : cases)
    {
        Conditions k = ok;
        c.change(k);
        CHECK(Evaluate(k) == c.want);
        CHECK(std::strcmp(RefusalText(c.want), "-") != 0 || c.want == Refusal::None);
    }
    // Which refusals wait (no box, the requests stay) and which end them.
    for (Refusal r : {Refusal::Event, Refusal::Door, Refusal::Menu, Refusal::Hurt, Refusal::Busy, Refusal::Timeout})
        CHECK(Waits(r));
    for (Refusal r : {Refusal::None, Refusal::NoSession, Refusal::Spectating, Refusal::OtherSpectating, Refusal::Story, Refusal::Released,
                      Refusal::Version})
        CHECK(!Waits(r));
}

// The handshake: both orders, refusals on either side, the race with a release, timeouts, the wire format.
void TestSwapHandshake()
{
    using namespace enhanced::coop::swap;
    Handover hostChar;
    hostChar.character = 1;
    hostChar.hp = 120;
    hostChar.room = 0x107;
    hostChar.pos[0] = 7000.5f;
    hostChar.pos[1] = 250.0f;
    hostChar.pos[2] = -130.25f;
    hostChar.yaw = 1.5f;
    hostChar.status = 1;
    hostChar.weapon = 0x11;
    Handover guestChar = hostChar;
    guestChar.character = 2;
    guestChar.room = 0x121;
    guestChar.hp = 250;

    auto roundTrip = [](SwapMessage type, const Step& s, const Handover& h) {
        Message m;
        m.serial = s.serial;
        m.refusal = s.refusal;
        m.handover = h;
        auto bytes = Encode(type, m);
        Message d;
        bool ok = Decode(type, bytes.data(), bytes.size(), d);
        CHECK(ok);
        return d;
    };

    // Host asks first, the guest later (and the other order: the Go only comes once both ask, whoever was first).
    for (int order = 0; order < 2; order++)
    {
        Coordinator host(true), guest(false);
        uint32_t t = 1000;
        CHECK(!host.Frame(order == 0, order == 1, Refusal::None, t).sendGo);
        auto go = host.Frame(true, true, Refusal::None, t + 500);
        CHECK(go.sendGo && go.hold && go.refusal == Refusal::None && host.Current() == Stage::HostAsked);
        CHECK(!host.Frame(true, true, Refusal::None, t + 600).sendGo); // one Go at a time
        auto ready = guest.OnGo(roundTrip(SwapMessage::Go, go, {}), true, Refusal::None, t + 520);
        CHECK(ready.sendReady && ready.hold && ready.refusal == Refusal::None && guest.Current() == Stage::GuestReady);
        auto commit = host.OnReady(roundTrip(SwapMessage::Ready, ready, guestChar), Refusal::None);
        CHECK(commit.sendCommit && commit.commit && commit.release && !commit.refused);
        CHECK(commit.peer.character == 2 && commit.peer.room == 0x121 && commit.peer.hp == 250 && commit.peer.pos[2] == -130.25f);
        auto done = guest.OnCommit(roundTrip(SwapMessage::Commit, commit, hostChar));
        CHECK(done.commit && done.release && done.peer.character == 1 && done.peer.room == 0x107 && done.peer.status == 1);
        CHECK(done.peer.weapon == 0x11 && done.peer.yaw == 1.5f && done.peer.pos[0] == 7000.5f);
        CHECK(host.Current() == Stage::Idle && guest.Current() == Stage::Idle);
        // A duplicate or stale Commit / Ready does nothing.
        CHECK(!guest.OnCommit(roundTrip(SwapMessage::Commit, commit, hostChar)).commit);
        CHECK(!host.OnReady(roundTrip(SwapMessage::Ready, ready, guestChar), Refusal::None).commit);
    }

    // The host can't for good (the split's roles): the Go carries the refusal, both requests end, nobody holds.
    {
        Coordinator host(true), guest(false);
        auto go = host.Frame(true, true, Refusal::Story, 100);
        CHECK(go.sendGo && go.refused && !go.waiting && !go.hold && go.refusal == Refusal::Story && host.Current() == Stage::Idle);
        auto g = guest.OnGo(roundTrip(SwapMessage::Go, go, {}), true, Refusal::None, 120);
        CHECK(!g.sendReady && g.refused && g.refusal == Refusal::Story && guest.Current() == Stage::Idle);
    }
    // The host can't now (a menu here, or the other player's menu in its state): no Go, nothing shown, the requests
    // stay; the Go goes once it can.
    {
        Coordinator host(true), guest(false);
        auto w = host.Frame(true, true, Refusal::Menu, 100);
        CHECK(!w.sendGo && w.waiting && !w.refused && !w.hold && w.refusal == Refusal::Menu && host.Current() == Stage::Idle);
        CHECK(host.Frame(true, true, Refusal::Door, 5000).waiting);
        auto go = host.Frame(true, true, Refusal::None, 9000);
        CHECK(go.sendGo && go.hold && host.Current() == Stage::HostAsked);
        auto ready = guest.OnGo(roundTrip(SwapMessage::Go, go, {}), true, Refusal::None, 9020);
        CHECK(host.OnReady(roundTrip(SwapMessage::Ready, ready, guestChar), Refusal::None, 9040).commit);
    }
    // The guest can't now (hurt): the Ready says so, the host releases, shows nothing and asks again after kRetryMs.
    {
        Coordinator host(true), guest(false);
        auto go = host.Frame(true, true, Refusal::None, 100);
        auto ready = guest.OnGo(roundTrip(SwapMessage::Go, go, {}), true, Refusal::Hurt, 120);
        CHECK(ready.sendReady && !ready.refused && ready.waiting && !ready.hold && ready.refusal == Refusal::Hurt);
        auto r = host.OnReady(roundTrip(SwapMessage::Ready, ready, {}), Refusal::None, 140);
        CHECK(!r.refused && r.waiting && r.release && !r.commit && r.refusal == Refusal::Hurt && !r.sendCommit);
        CHECK(!host.Frame(true, true, Refusal::None, 140 + kRetryMs - 1).sendGo);
        auto again = host.Frame(true, true, Refusal::None, 140 + kRetryMs);
        CHECK(again.sendGo && again.serial != go.serial);
        auto ready2 = guest.OnGo(roundTrip(SwapMessage::Go, again, {}), true, Refusal::None, 700);
        CHECK(host.OnReady(roundTrip(SwapMessage::Ready, ready2, guestChar), Refusal::None, 720).commit);
    }
    // The guest can't for good (it spectates in a split that doesn't hand over): both requests end, shown.
    {
        Coordinator host(true), guest(false);
        auto go = host.Frame(true, true, Refusal::None, 100);
        auto ready = guest.OnGo(roundTrip(SwapMessage::Go, go, {}), true, Refusal::Spectating, 120);
        CHECK(ready.sendReady && ready.refused && !ready.waiting && ready.refusal == Refusal::Spectating);
        auto r = host.OnReady(roundTrip(SwapMessage::Ready, ready, {}), Refusal::None, 140);
        CHECK(r.refused && !r.waiting && r.release && r.refusal == Refusal::Spectating);
    }
    // The host became unable between its Go and the Ready (a door): a refusing Commit; both release and wait.
    {
        Coordinator host(true), guest(false);
        auto go = host.Frame(true, true, Refusal::None, 100);
        auto ready = guest.OnGo(roundTrip(SwapMessage::Go, go, {}), true, Refusal::None, 120);
        auto c = host.OnReady(roundTrip(SwapMessage::Ready, ready, guestChar), Refusal::Door, 140);
        CHECK(c.sendCommit && !c.refused && c.waiting && !c.commit && c.release && c.refusal == Refusal::Door);
        auto d = guest.OnCommit(roundTrip(SwapMessage::Commit, c, {}));
        CHECK(!d.refused && d.waiting && d.release && !d.commit && d.refusal == Refusal::Door);
        CHECK(host.Frame(true, true, Refusal::None, 140 + kRetryMs).sendGo);
    }
    // The guest let go just before the Go: Released, nothing shown, the host keeps its request but asks again only
    // after the other player's request was seen to end.
    {
        Coordinator host(true), guest(false);
        auto go = host.Frame(true, true, Refusal::None, 100);
        auto ready = guest.OnGo(roundTrip(SwapMessage::Go, go, {}), false, Refusal::None, 120);
        CHECK(ready.sendReady && !ready.refused && ready.refusal == Refusal::Released && guest.Current() == Stage::Idle);
        auto r = host.OnReady(roundTrip(SwapMessage::Ready, ready, {}), Refusal::None);
        CHECK(!r.refused && !r.commit && r.release && r.refusal == Refusal::Released);
        CHECK(!host.Frame(true, true, Refusal::None, 200).sendGo); // the stale "wants" of its last state
        CHECK(!host.Frame(true, false, Refusal::None, 300).sendGo);
        CHECK(host.Frame(true, true, Refusal::None, 400).sendGo); // asked again
    }
    // No Ready: the host gives up after kGoTimeoutMs and tells the guest.
    {
        Coordinator host(true);
        host.Frame(true, true, Refusal::None, 100);
        CHECK(!host.Frame(true, true, Refusal::None, 100 + kGoTimeoutMs - 1).refused);
        auto t = host.Frame(true, true, Refusal::None, 100 + kGoTimeoutMs);
        CHECK(!t.refused && t.waiting && t.release && t.sendCommit && t.refusal == Refusal::Timeout && host.Current() == Stage::Idle);
        CHECK(!host.Frame(true, true, Refusal::None, 100 + kGoTimeoutMs + 1).sendGo);
        CHECK(host.Frame(true, true, Refusal::None, 100 + kGoTimeoutMs + kRetryMs).sendGo); // asked again
    }
    // No Commit: the guest lets go of its characters after kCommitTimeoutMs.
    {
        Coordinator host(true), guest(false);
        auto go = host.Frame(true, true, Refusal::None, 100);
        guest.OnGo(roundTrip(SwapMessage::Go, go, {}), true, Refusal::None, 120);
        CHECK(!guest.Frame(true, true, Refusal::None, 120 + kCommitTimeoutMs - 1).release);
        auto t = guest.Frame(true, true, Refusal::None, 120 + kCommitTimeoutMs);
        CHECK(t.release && t.waiting && !t.refused && guest.Current() == Stage::Idle);
    }
    // The guest never sends a Go; the host ignores Go / Commit; Reset forgets a handshake.
    {
        Coordinator host(true), guest(false);
        CHECK(!guest.Frame(true, true, Refusal::None, 100).sendGo);
        Message m;
        m.serial = 1;
        CHECK(!host.OnGo(m, true, Refusal::None, 100).sendReady);
        CHECK(!host.OnCommit(m).commit);
        host.Frame(true, true, Refusal::None, 100);
        CHECK(host.Reset() && host.Current() == Stage::Idle && !host.Reset());
    }
    // Wire: sizes, a refusal without a handover, bad payloads.
    {
        Message m;
        m.serial = 7;
        m.handover = hostChar;
        CHECK(Encode(SwapMessage::Go, m).size() == 4);
        CHECK(Encode(SwapMessage::Ready, m).size() == 4 + kHandoverSize);
        m.refusal = Refusal::Menu;
        auto refused = Encode(SwapMessage::Commit, m);
        CHECK(refused.size() == 4);
        Message d;
        CHECK(Decode(SwapMessage::Commit, refused.data(), refused.size(), d) && d.refusal == Refusal::Menu && d.serial == 7);
        auto bad = refused;
        bad[2] = kLastRefusal + 1;
        CHECK(!Decode(SwapMessage::Commit, bad.data(), bad.size(), d));
        bad = refused;
        bad[0] = bad[1] = 0; // serial 0
        CHECK(!Decode(SwapMessage::Commit, bad.data(), bad.size(), d));
        m.refusal = Refusal::None;
        auto full = Encode(SwapMessage::Ready, m);
        CHECK(!Decode(SwapMessage::Ready, full.data(), full.size() - 1, d)); // short
        auto noHandover = Encode(SwapMessage::Go, m);
        CHECK(!Decode(SwapMessage::Ready, noHandover.data(), noHandover.size(), d)); // Ready without its handover
        auto wrong = full;
        wrong[4] = 3; // character 3
        CHECK(!Decode(SwapMessage::Ready, wrong.data(), wrong.size(), d));
        wrong = full;
        float nan = std::nanf("");
        std::memcpy(&wrong[4 + 0x08], &nan, 4);
        CHECK(!Decode(SwapMessage::Ready, wrong.data(), wrong.size(), d));
        CHECK(IsSwapMessage(0x196) && IsSwapMessage(0x198) && !IsSwapMessage(0x195) && !IsSwapMessage(0x199));
    }
}

// The labels: the pulse's range and period, the fades, the name as drawn.
void TestSwapLabels()
{
    using namespace enhanced::coop::swap;
    CHECK(Near(PulseAlpha(0), 1.0f));
    CHECK(Near(PulseAlpha(kPulseMs / 2), kPulseLow));
    CHECK(Near(PulseAlpha(kPulseMs), 1.0f));
    for (uint32_t t = 0; t < 2 * kPulseMs; t += 37)
        CHECK(PulseAlpha(t) >= kPulseLow - 1e-4f && PulseAlpha(t) <= 1.0f + 1e-4f);
    // Half to full, slowly (Ted, 16 Dec 2026): never below 0.5 once faded in.
    CHECK(kPulseMs >= 2000 && kPulseMs <= 3500 && Near(kPulseLow, 0.5f));
    float lo = 1.0f, hi = 0.0f;
    for (uint32_t t = 0; t < 3 * kPulseMs; t += 16)
        lo = PulseAlpha(t) < lo ? PulseAlpha(t) : lo, hi = PulseAlpha(t) > hi ? PulseAlpha(t) : hi;
    CHECK(lo >= 0.5f - 1e-4f && Near(lo, 0.5f, 0.01f) && Near(hi, 1.0f, 0.01f));

    // The label is wanted the whole time this player has no character of its own.
    LabelInputs in;
    CHECK(!LabelWanted(in));
    in.session = true;
    CHECK(!LabelWanted(in));
    in.storyOn = true;
    in.storySpectating = true;
    CHECK(LabelWanted(in));
    in.flagsSpectating = false; // the story's roles decide while it exists (the other player's directive)
    CHECK(LabelWanted(in));
    in.storySpectating = false;
    in.flagsSpectating = true;
    CHECK(!LabelWanted(in));
    // Between story sessions (a resync, the join load): the flags' split roles keep it up.
    in.storyOn = false;
    in.storySpectating = false;
    in.flagsSpectating = true;
    CHECK(LabelWanted(in));
    in.flagsSpectating = false;
    CHECK(!LabelWanted(in));
    // The voluntary watch, story or not.
    in.watching = true;
    CHECK(LabelWanted(in));
    in.storyOn = true;
    CHECK(LabelWanted(in));
    // No session (disconnected, or the session ended): never.
    in.session = false;
    in.storySpectating = in.flagsSpectating = true;
    CHECK(!LabelWanted(in));

    Fade f;
    CHECK(f.Update(false, 1000) == 0.0f && !f.Visible());
    f.Update(true, 1100);
    CHECK(f.Alpha() > 0.0f && f.Alpha() < 1.0f); // 100 ms of a 350 ms fade in (first step 0: no last time)
    for (uint32_t t = 1100; t <= 1600; t += 16)
        f.Update(true, t);
    CHECK(Near(f.Alpha(), 1.0f));
    f.Update(false, 1796); // the last update was at 1596: 350 ms of the 700 ms fade out
    f.Update(false, 1946);
    CHECK(Near(f.Alpha(), 0.5f, 0.02f));
    f.Update(false, 2200);
    f.Update(false, 2400);
    CHECK(f.Alpha() == 0.0f && !f.Visible());
    // A stall of seconds (a load) counts as 250 ms.
    f.Update(true, 2416);
    f.Update(true, 9000);
    CHECK(Near(f.Alpha(), 250.0f / kFadeInMs + 16.0f / kFadeInMs, 0.02f));

    char out[32];
    ScreenName("IntelOrca", out, sizeof(out));
    CHECK(std::strcmp(out, "IntelOrca") == 0);
    ScreenName("  ", out, sizeof(out));
    CHECK(out[0] == '\0');
    ScreenName("\xE3\x83\x86\xE3\x83\x89", out, sizeof(out)); // all non-ASCII: the character's name instead
    CHECK(out[0] == '\0');
    ScreenName("Ted \xC3\xA9 B\t", out, sizeof(out));
    CHECK(std::strcmp(out, "Ted ? B") == 0);
    ScreenName("A-very-long-name-that-goes-on-and-on", out, sizeof(out));
    CHECK(std::strlen(out) == 24);
    ScreenName(nullptr, out, sizeof(out));
    CHECK(out[0] == '\0');
}

// The partner AI routines that read their unit's target unchecked (puppet_held.h).
void TestAiRoutineNeedsTarget()
{
    using enhanced::coop::held::AiRoutineNeedsTarget;
    CHECK(AiRoutineNeedsTarget(4)); // the escape: getSubThinkParam(unit, null) asserts
    CHECK(AiRoutineNeedsTarget(5)); // the fight: reads the target at step 6
    for (int32_t r : {0, 1, 2, 3, 6, 7, 8, 12, 18, 20})
        CHECK(!AiRoutineNeedsTarget(r));
}

void TestWeaponLoad()
{
    using enhanced::coop::WeaponLoad;
    using Step = WeaponLoad::Step;
    WeaponLoad w;
    uint32_t weapon = 99, frames = 99;
    int asked = 0;
    auto no = [&] { asked++; return false; };
    auto yes = [&] { asked++; return true; };
    // Nothing waits: isLoadEnd isn't asked.
    CHECK(w.Tick(yes, weapon, frames) == Step::Idle && asked == 0 && !w.Waiting());
    // Already loaded: worn in the frame it starts.
    w.Start(14);
    CHECK(w.Waiting() && w.Weapon() == 14);
    CHECK(w.Tick(yes, weapon, frames) == Step::Wear && weapon == 14 && frames == 0 && !w.Waiting());
    CHECK(w.Tick(yes, weapon, frames) == Step::Idle);
    // Loading: waits, then worn with the frames it waited.
    w.Start(5);
    CHECK(w.Tick(no, weapon, frames) == Step::Wait);
    CHECK(w.Tick(no, weapon, frames) == Step::Wait);
    CHECK(w.Tick(yes, weapon, frames) == Step::Wear && weapon == 5 && frames == 2);
    // A newer weapon replaces the one that waits, and starts its count again.
    w.Start(6);
    CHECK(w.Tick(no, weapon, frames) == Step::Wait);
    w.Start(7);
    CHECK(w.Tick(yes, weapon, frames) == Step::Wear && weapon == 7 && frames == 0);
    // Cancelled (the remote went back to the weapon in the hand): nothing is worn.
    w.Start(8);
    w.Cancel();
    CHECK(w.Tick(yes, weapon, frames) == Step::Idle && !w.Waiting());
    // Never loaded: worn anyway after kMaxFrames.
    w.Start(9);
    Step last = Step::Idle;
    uint32_t n = 0;
    while ((last = w.Tick(no, weapon, frames)) == Step::Wait)
        n++;
    CHECK(last == Step::WearLate && weapon == 9 && frames == WeaponLoad::kMaxFrames && n == WeaponLoad::kMaxFrames - 1);
}

// The test wear's bag slot (CoopTest 41 equips the item where the bag has it).
void TestBagSlotOf()
{
    using enhanced::coop::BagSlotOf;
    const int32_t billy[6] = {3, 2, 32, 0, 0, 0};
    CHECK(BagSlotOf(billy, 3) == 0 && BagSlotOf(billy, 32) == 2 && BagSlotOf(billy, 11) == -1);
    const int32_t smg[6] = {3, 2, 11, 180, 11, 180}; // two-slot items: the filler after each; the first one counts
    CHECK(BagSlotOf(smg, 11) == 2);
    CHECK(BagSlotOf(smg, 180) == -1 && BagSlotOf(smg, 0) == -1 && BagSlotOf(billy, 0) == -1);
}

int main()
{
    TestRemoteRanges();
    TestPlayerStateLayout();
    TestLerpAngle();
    TestPuppetFade();
    TestStateBuffer();
    TestSessionDefaults();
    TestMenuKind();
    TestMenuPause();
    TestUnpark();
    TestPlayerPush();
    TestPuppetHeld();
    TestAiRoutineNeedsTarget();
    TestPuppetStruggle();
    TestSpectateFreeze();
    TestSpectateAway();
    TestVeil();
    TestSwapHold();
    TestSwapEvaluate();
    TestSwapHandshake();
    TestSwapLabels();
    TestWeaponLoad();
    TestBagSlotOf();
    if (g_failures != 0)
    {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("coop_game_test: all passed\n");
    return 0;
}
