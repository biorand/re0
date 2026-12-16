#include "enhanced/bot_format.h"

#include <cstdio>
#include <cstring>
#include <limits>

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

using namespace enhanced::bot;

void TestStructSizesAndOffsets()
{
    CHECK(sizeof(MessageHeader) == 16);
    CHECK(sizeof(SnapshotRequest) == 8);
    CHECK(sizeof(Ack) == 80);
    CHECK(sizeof(InputCommand) == 280);
    CHECK(sizeof(DebugAction) == 48);
    CHECK(sizeof(ItemSlot) == 8);
    CHECK(sizeof(BagState) == 68);
    CHECK(sizeof(PlayerUnit) == 56);
    CHECK(sizeof(UiState) == 64);
    CHECK(sizeof(CharaUnit) == 36);
    CHECK(sizeof(PickupItem) == 36);
    CHECK(sizeof(Snapshot) == 3564);

    CHECK(offsetof(MessageHeader, magic) == 0);
    CHECK(offsetof(MessageHeader, version) == 4);
    CHECK(offsetof(MessageHeader, type) == 6);
    CHECK(offsetof(MessageHeader, seq) == 8);
    CHECK(offsetof(MessageHeader, payloadSize) == 12);

    CHECK(offsetof(InputCommand, keys) == 8);
    CHECK(offsetof(InputCommand, padButtons) == 264);
    CHECK(offsetof(InputCommand, thumbLX) == 268);
    CHECK(offsetof(InputCommand, reserved) == 276);

    CHECK(offsetof(DebugAction, f0) == 24);
    CHECK(offsetof(DebugAction, reserved0) == 40);

    CHECK(offsetof(Snapshot, version) == 0);
    CHECK(offsetof(Snapshot, frameNumber) == 4);
    CHECK(offsetof(Snapshot, tickMs) == 8);
    CHECK(offsetof(Snapshot, stageIndex) == 32);
    CHECK(offsetof(Snapshot, baseRoomId) == 76);
    CHECK(offsetof(Snapshot, sceneCode) == 80);
    CHECK(offsetof(Snapshot, units) == 88);
    CHECK(offsetof(Snapshot, bags) == 200);
    CHECK(offsetof(Snapshot, ui) == 336);
    CHECK(offsetof(Snapshot, flagWords) == 400);
    CHECK(offsetof(Snapshot, charas) == 684);
    CHECK(offsetof(Snapshot, pickups) == 2412);
}

void TestHeaderValidation()
{
    MessageHeader hdr{kMagic, kProtocolVersion, static_cast<uint16_t>(MessageType::Ping), 1, 0};
    CHECK(ValidateRequestHeader(hdr));

    hdr.type = static_cast<uint16_t>(MessageType::GetSnapshot);
    hdr.payloadSize = 0;
    CHECK(ValidateRequestHeader(hdr));
    hdr.payloadSize = sizeof(SnapshotRequest);
    CHECK(ValidateRequestHeader(hdr));
    hdr.payloadSize = 4;
    CHECK(!ValidateRequestHeader(hdr));

    hdr.type = static_cast<uint16_t>(MessageType::WaitNextFrame);
    hdr.payloadSize = sizeof(SnapshotRequest);
    CHECK(ValidateRequestHeader(hdr));
    hdr.payloadSize = 0;
    CHECK(!ValidateRequestHeader(hdr));

    hdr.type = static_cast<uint16_t>(MessageType::SetInput);
    hdr.payloadSize = sizeof(InputCommand);
    CHECK(ValidateRequestHeader(hdr));
    hdr.payloadSize = sizeof(InputCommand) - 1;
    CHECK(!ValidateRequestHeader(hdr));

    hdr.type = static_cast<uint16_t>(MessageType::DebugAction);
    hdr.payloadSize = sizeof(DebugAction);
    CHECK(ValidateRequestHeader(hdr));

    MessageHeader badMagic = hdr;
    badMagic.magic = 0x12345678u;
    CHECK(!ValidateRequestHeader(badMagic));

    MessageHeader badVer = hdr;
    badVer.version = kProtocolVersion + 1;
    CHECK(!ValidateRequestHeader(badVer));

    MessageHeader badType = hdr;
    badType.type = static_cast<uint16_t>(MessageType::SnapshotReply);
    badType.payloadSize = sizeof(Snapshot);
    CHECK(!ValidateRequestHeader(badType));
}

void TestInputValidation()
{
    InputCommand cmd{};
    uint32_t ttl = 99;
    CHECK(ValidateInputCommand(cmd, ttl));
    CHECK(ttl == kDefaultInputTtlFrames);

    cmd.ttlFrames = 12;
    CHECK(ValidateInputCommand(cmd, ttl));
    CHECK(ttl == 12);

    cmd.ttlFrames = kMaxInputTtlFrames + 1;
    CHECK(!ValidateInputCommand(cmd, ttl));

    cmd.flags = kInputClear;
    cmd.ttlFrames = kMaxInputTtlFrames + 50;
    CHECK(ValidateInputCommand(cmd, ttl));
    CHECK(ttl == 0);
}

void TestDebugActionValidation()
{
    DebugAction act{};
    act.kind = static_cast<uint32_t>(DebugActionKind::WarpRoom);
    act.i0 = 0x00AE;
    act.i1 = 0;
    CHECK(ValidateDebugAction(act, false));
    act.i0 = 0x00AF;
    CHECK(!ValidateDebugAction(act, false));
    act.i0 = -1;
    CHECK(!ValidateDebugAction(act, false));

    act = {};
    act.kind = static_cast<uint32_t>(DebugActionKind::Teleport);
    act.i0 = 0;
    act.f0 = 100.0f;
    act.f1 = 0.0f;
    act.f2 = -250.0f;
    CHECK(ValidateDebugAction(act, false));
    act.f0 = std::numeric_limits<float>::quiet_NaN();
    CHECK(!ValidateDebugAction(act, false));

    act = {};
    act.kind = static_cast<uint32_t>(DebugActionKind::SetFlag);
    act.i0 = 2271;
    act.i1 = 1;
    CHECK(ValidateDebugAction(act, false));
    act.i0 = 2272;
    CHECK(!ValidateDebugAction(act, false));

    act = {};
    act.kind = static_cast<uint32_t>(DebugActionKind::SetSpeedMultiplier);
    act.f0 = 2.0f;
    CHECK(!ValidateDebugAction(act, false));
    CHECK(ValidateDebugAction(act, true));
    act.f0 = 0.1f;
    CHECK(!ValidateDebugAction(act, true));
    act.f0 = 10.0f;
    CHECK(!ValidateDebugAction(act, true));

    act = {};
    act.kind = static_cast<uint32_t>(DebugActionKind::OpenItemBox);
    CHECK(act.kind == 16); // 15 is CoopTest on the co-op branches
    CHECK(ValidateDebugAction(act, false));

    // CoopTest 42: the F5 debug menu open or closed (tests without the keyboard focus).
    act = {};
    act.kind = static_cast<uint32_t>(DebugActionKind::CoopTest);
    act.i0 = 42;
    act.i1 = 1;
    CHECK(ValidateDebugAction(act, false));
    act.i1 = 0;
    CHECK(ValidateDebugAction(act, false));
    act.i1 = 2;
    CHECK(!ValidateDebugAction(act, false));
    act.i0 = 43; // a key through the story's injection
    act.i1 = 0x1C;
    CHECK(ValidateDebugAction(act, false));
    act.i1 = 0;
    CHECK(!ValidateDebugAction(act, false));
    act.i1 = 0x100;
    CHECK(!ValidateDebugAction(act, false));
    act.i0 = 44; // the open item box: bag slot 2 in, view slot 0 out
    act.i1 = 2;
    CHECK(ValidateDebugAction(act, false));
    act.i1 = 0x100;
    CHECK(ValidateDebugAction(act, false));
    act.i1 = 6;
    CHECK(!ValidateDebugAction(act, false));
    act.i1 = 0x106;
    CHECK(!ValidateDebugAction(act, false));

    // CoopTest: 1 story replays, 2 simulated network, 3 link cut, 4 reset.
    act = {};
    act.kind = static_cast<uint32_t>(DebugActionKind::CoopTest);
    act.i0 = 1;
    act.i1 = 5000;
    CHECK(ValidateDebugAction(act, false));
    act.i0 = 2;
    act.i1 = 200;
    act.i2 = 50;
    act.i3 = 1000;
    CHECK(ValidateDebugAction(act, false));
    act.i3 = 10001;
    CHECK(!ValidateDebugAction(act, false));
    act.i3 = 0;
    act.i2 = -1;
    CHECK(!ValidateDebugAction(act, false));
    act.i0 = 3;
    act.i1 = 15000;
    CHECK(ValidateDebugAction(act, false));
    act.i1 = -5;
    CHECK(!ValidateDebugAction(act, false));
    act.i0 = 4;
    CHECK(ValidateDebugAction(act, false));
    act.i0 = 5;
    CHECK(ValidateDebugAction(act, false));
    act.i0 = 13; // Steam's invite dialog
    CHECK(ValidateDebugAction(act, false));
    act.i0 = 14; // the guest's resync
    CHECK(ValidateDebugAction(act, false));
    act.i0 = 15; // door skip mode, -1..2
    CHECK(!ValidateDebugAction(act, false)); // i1 = -5
    act.i1 = -1;
    CHECK(ValidateDebugAction(act, false));
    act.i1 = 2;
    CHECK(ValidateDebugAction(act, false));
    act.i1 = 3;
    CHECK(!ValidateDebugAction(act, false));
    act.i0 = 19; // start a trigger of our room: index 0..254
    act.i1 = 9;
    CHECK(ValidateDebugAction(act, false));
    act.i1 = 255;
    CHECK(!ValidateDebugAction(act, false));
    act.i1 = -1;
    CHECK(!ValidateDebugAction(act, false));
    act.i0 = 16; // enemy test shot: slot -1..1255, weapon 0..0x3F, level 0..3
    act.i1 = -1;
    act.i2 = 3;
    act.i3 = 1;
    CHECK(ValidateDebugAction(act, false));
    act.i1 = 1256;
    CHECK(!ValidateDebugAction(act, false));
    act.i1 = 200;
    act.i3 = 4;
    CHECK(!ValidateDebugAction(act, false));
    act.i0 = 17; // keep HP: min, set, struggle
    act.i1 = 100;
    act.i2 = 140;
    act.i3 = 1;
    CHECK(ValidateDebugAction(act, false));
    act.i3 = 2;
    CHECK(!ValidateDebugAction(act, false));
    act.i3 = 0;
    act.i2 = 10000;
    CHECK(!ValidateDebugAction(act, false));
    act.i0 = 18; // move an enemy: slot, dy
    act.i1 = 50;
    act.i2 = -5000;
    CHECK(ValidateDebugAction(act, false));
    act.i1 = 1256;
    CHECK(!ValidateDebugAction(act, false));
    act.i0 = 19;
    CHECK(!ValidateDebugAction(act, false));
    act.i0 = 24; // the single-player zap
    CHECK(ValidateDebugAction(act, false));
    act.i0 = 23;
    CHECK(!ValidateDebugAction(act, false));
    act.i0 = 6;
    CHECK(!ValidateDebugAction(act, false));

    act = {};
    act.kind = static_cast<uint32_t>(DebugActionKind::AudioTest);
    CHECK(act.kind == 19); // 17 and 18 are NewGame and SkipMovie (#171)
    CHECK(ValidateDebugAction(act, false));
    act.i0 = 1;
    CHECK(ValidateDebugAction(act, false));
    act.i0 = 2;
    act.i1 = 1;
    CHECK(ValidateDebugAction(act, false));
    act.i1 = -1;
    CHECK(!ValidateDebugAction(act, false));
    act.i0 = 3;
    act.i1 = 0;
    CHECK(!ValidateDebugAction(act, false));

    act = {};
    act.kind = static_cast<uint32_t>(DebugActionKind::SaveGame);
    CHECK(act.kind == 20);
    CHECK(ValidateDebugAction(act, false));

    act = {};
    act.kind = static_cast<uint32_t>(DebugActionKind::LoaderTest);
    CHECK(act.kind == 21);
    CHECK(ValidateDebugAction(act, false)); // 0: report
    act.i0 = 1;                             // the game over
    CHECK(ValidateDebugAction(act, false));
    act.i0 = 3;                             // forget the slot
    CHECK(ValidateDebugAction(act, false));
    act.i0 = 2;                             // load slot i1
    act.i1 = 0;
    CHECK(ValidateDebugAction(act, false));
    act.i1 = 19;
    CHECK(ValidateDebugAction(act, false));
    act.i1 = 20;
    CHECK(!ValidateDebugAction(act, false));
    act.i1 = -1;
    CHECK(!ValidateDebugAction(act, false));
    act.i0 = 4;
    act.i1 = 0;
    CHECK(!ValidateDebugAction(act, false));
    act.i0 = -1;
    CHECK(!ValidateDebugAction(act, false));

    act = {};
    act.kind = 9999;
    CHECK(!ValidateDebugAction(act, true));
}

void TestSnapshotFlagHelpers()
{
    Snapshot snap{};
    CHECK(!GetSnapshotFlag(snap, 0));
    CHECK(!GetSnapshotFlag(snap, kMaxFlagCount - 1));
    CHECK(!GetSnapshotFlag(snap, kMaxFlagCount));

    SetSnapshotFlag(snap, 35, true);
    SetSnapshotFlag(snap, kMaxFlagCount - 1, true);
    SetSnapshotFlag(snap, kMaxFlagCount, true);

    CHECK(GetSnapshotFlag(snap, 35));
    CHECK(!GetSnapshotFlag(snap, 34));
    CHECK(GetSnapshotFlag(snap, kMaxFlagCount - 1));
    CHECK(!GetSnapshotFlag(snap, kMaxFlagCount));

    SetSnapshotFlag(snap, 35, false);
    CHECK(!GetSnapshotFlag(snap, 35));
}

void TestIniGatingDefaults()
{
    BotIniConfig cfg{};
    CHECK(!cfg.botEnabled);
    CHECK(!cfg.speedEnabled);
    CHECK(cfg.initialSpeed == 1.0f);

    CHECK(!ParseBotIniOption("warp", "0101,0", cfg));
    CHECK(!cfg.botEnabled);

    CHECK(ParseBotIniOption("bot", "0", cfg));
    CHECK(!cfg.botEnabled);
    CHECK(ParseBotIniOption("bot", "1", cfg));
    CHECK(cfg.botEnabled);
    CHECK(ParseBotIniOption("bot", "false", cfg));
    CHECK(!cfg.botEnabled);

    CHECK(ParseBotIniOption("bot_speed", "1", cfg));
    CHECK(cfg.speedEnabled);
    CHECK(cfg.initialSpeed == 1.0f);
    CHECK(ParseBotIniOption("Bot_Speed", "2.5", cfg));
    CHECK(cfg.speedEnabled);
    CHECK(cfg.initialSpeed == 2.5f);
    CHECK(ParseBotIniOption("BOT_SPEED", "0", cfg));
    CHECK(!cfg.speedEnabled);
    CHECK(cfg.initialSpeed == 1.0f);
    CHECK(ParseBotIniOption("BOT", "True", cfg));
    CHECK(cfg.botEnabled);
    CHECK(ParseBotIniOption("bot", "No", cfg));
    CHECK(!cfg.botEnabled);

    CHECK(std::strcmp(cfg.pipeName, "re0-enhanced-bot") == 0);
    CHECK(ParseBotIniOption("bot_pipe", "re0-enhanced-bot-B", cfg));
    CHECK(std::strcmp(cfg.pipeName, "re0-enhanced-bot-B") == 0);
    CHECK(ParseBotIniOption("bot_pipe", "bad\\name", cfg));
    CHECK(std::strcmp(cfg.pipeName, "re0-enhanced-bot-B") == 0);
    CHECK(ParseBotIniOption("bot_pipe", "", cfg));
    CHECK(std::strcmp(cfg.pipeName, "re0-enhanced-bot-B") == 0);
}

int main()
{
    TestStructSizesAndOffsets();
    TestHeaderValidation();
    TestInputValidation();
    TestDebugActionValidation();
    TestSnapshotFlagHelpers();
    TestIniGatingDefaults();

    if (g_failures == 0)
    {
        std::printf("bot_format_test: all assertions passed\n");
        return 0;
    }
    std::fprintf(stderr, "bot_format_test: %d failures\n", g_failures);
    return 1;
}
