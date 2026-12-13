// Co-op game side, pure parts: the PlayerState message and its interpolation buffer
// (coop/game_format.h), and the session defaults and overrides of biorand-coop.ini (coop/config.h).

#include "coop/config.h"
#include "coop/game_format.h"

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

using namespace biorand::coop;
using namespace biorand::coop::game;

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
        s.thinkState = 1;
        s.thinkSub = 2;
        s.aimDir = 1;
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

        PlayerState d;
        CHECK(DecodePlayerState(buf, n, d));
        CHECK(d.timeMs == s.timeMs && d.room == s.room && d.cameraCut == 3);
        CHECK(d.pos[0] == 1.0f && d.pos[1] == 300.0f && d.pos[2] == -2.5f);
        CHECK(d.motion0 == 0x0300 && d.motion1 == 0xFFFF && d.frame0 == 4.5f);
        CHECK(d.weapon == 0x11 && d.hp == 132 && d.maxHp == 150 && d.status == 0x4001);
        CHECK(d.thinkState == 1 && d.thinkSub == 2 && d.aimDir == 1 && d.condition == 1);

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
        auto none = ParseCoopIni("[coop]\n");
        CHECK(!none.session);
        CHECK(none.game.character == PlayerCharacter::Keep);
        CHECK(none.game.partner == PartnerMode::Ai);
        CHECK(!none.game.blockZap && !none.game.background && !none.game.puppetNoDamage);
        CHECK(!none.game.enemies && !none.game.story && !none.game.leechSync);

        auto host = ParseCoopIni("[coop]\nrole=host\n");
        CHECK(host.session);
        CHECK(host.game.character == PlayerCharacter::Rebecca);
        CHECK(host.game.partner == PartnerMode::Network);
        CHECK(host.game.blockZap && host.game.background && host.game.puppetNoDamage);
        CHECK(host.game.puppetMotion == 1);
        CHECK(host.game.sendHz == 30 && host.game.interpDelayMs == 100 && host.game.park);
        CHECK(host.game.enemies && host.game.story && host.game.leechSync);
        CHECK(!ParseCoopIni("[coop]\nrole=host\nleech_sync=0\n").game.leechSync);

        auto guest = ParseCoopIni("[coop]\nrole=guest\npeer=127.0.0.1\n");
        CHECK(guest.session && guest.role == net::Role::Guest);
        CHECK(guest.game.character == PlayerCharacter::Billy);

        // Overrides win over the session defaults, wherever they are in the file.
        std::vector<std::string> warnings;
        auto over = ParseCoopIni("[coop]\ncharacter=rebecca\nzap=1\nrole=guest\npartner=ai\nbackground=0\n"
                                 "puppet_damage=1\ninterp_delay=50\nsend_hz=20\npark=0\noverlay=0\n",
                                 &warnings);
        CHECK(warnings.empty());
        CHECK(over.game.character == PlayerCharacter::Rebecca);
        CHECK(!over.game.blockZap && !over.game.background && !over.game.puppetNoDamage && !over.game.park);
        CHECK(over.game.partner == PartnerMode::Ai && !over.game.overlay);
        CHECK(over.game.interpDelayMs == 50 && over.game.sendHz == 20);

        // The experiment keys.
        auto exp = ParseCoopIni("[coop]\npartner=puppet\npuppet_source=trail\npuppet_delay=45\npuppet_motion=copy\n"
                                "puppet_offset=-50,25\nstate_log=60\nflag_watch=1\ninventory_pause=0\n"
                                "character_on_load=0\n",
                                &warnings);
        CHECK(warnings.empty());
        CHECK(exp.game.partner == PartnerMode::Puppet && exp.game.source == PuppetSource::Trail);
        CHECK(exp.game.delay == 45 && exp.game.puppetMotion == 1);
        CHECK(exp.game.offsetX == -50.0f && exp.game.offsetZ == 25.0f);
        CHECK(exp.game.stateLog == 60 && exp.game.flagWatch && exp.game.inventoryNoPause && !exp.game.characterOnLoad);

        // Bad values warn and keep the default; unknown keys warn.
        warnings.clear();
        auto bad = ParseCoopIni("[coop]\nsend_hz=0\ninterp_delay=abc\ncharacter=chris\npartner=x\nmystery=1\n", &warnings);
        CHECK(warnings.size() == 5);
        CHECK(bad.game.sendHz == 30 && bad.game.interpDelayMs == 100 && bad.game.character == PlayerCharacter::Keep);
    }
}

int main()
{
    TestPlayerStateLayout();
    TestLerpAngle();
    TestStateBuffer();
    TestSessionDefaults();
    if (g_failures != 0)
    {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("coop_game_test: all passed\n");
    return 0;
}
