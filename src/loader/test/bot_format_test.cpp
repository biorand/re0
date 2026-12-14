#include "bot_format.h"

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

using namespace biorand::bot;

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
    CHECK(sizeof(TitleInfo) == 20);
    CHECK(sizeof(Snapshot) == 3584);
    CHECK(kLegacySnapshotSize == 3564);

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
    CHECK(offsetof(Snapshot, title) == 3564);

    CHECK(offsetof(TitleInfo, screen) == 0);
    CHECK(offsetof(TitleInfo, state) == 4);
    CHECK(offsetof(TitleInfo, cursor) == 8);
    CHECK(offsetof(TitleInfo, difficulty) == 12);
    CHECK(offsetof(TitleInfo, newGameResult) == 16);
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

    act = {};
    act.kind = 9999;
    CHECK(!ValidateDebugAction(act, true));
}

void TestNewGameAndSkipMovieValidation()
{
    CHECK(static_cast<uint32_t>(DebugActionKind::NewGame) == 17);
    CHECK(static_cast<uint32_t>(DebugActionKind::SkipMovie) == 18);

    DebugAction act{};
    act.kind = static_cast<uint32_t>(DebugActionKind::NewGame);
    for (int32_t difficulty = 0; difficulty <= 2; difficulty++)
    {
        act.i0 = difficulty;
        act.i1 = 0;
        CHECK(ValidateDebugAction(act, false));
        act.i1 = static_cast<int32_t>(kNewGameDryRun);
        CHECK(ValidateDebugAction(act, false));
    }
    act.i1 = 0;
    act.i0 = -1;
    CHECK(!ValidateDebugAction(act, false));
    act.i0 = 3;
    CHECK(!ValidateDebugAction(act, false));
    act.i0 = 1;
    act.i1 = 2; // unknown flag bit
    CHECK(!ValidateDebugAction(act, false));
    act.i1 = -1;
    CHECK(!ValidateDebugAction(act, false));

    act = {};
    act.kind = static_cast<uint32_t>(DebugActionKind::SkipMovie);
    CHECK(ValidateDebugAction(act, false));
}

void TestTitleStateClassification()
{
    CHECK(ClassifyTitleState(-1) == TitleScreen::Unknown);
    CHECK(ClassifyTitleState(0x3B) == TitleScreen::Unknown);
    CHECK(ClassifyTitleState(0x00) == TitleScreen::Intro);
    CHECK(ClassifyTitleState(0x04) == TitleScreen::Intro); // ctor default: title movie 0x2C
    CHECK(ClassifyTitleState(0x05) == TitleScreen::Intro);
    CHECK(ClassifyTitleState(0x06) == TitleScreen::PressStart);
    CHECK(ClassifyTitleState(0x07) == TitleScreen::PressStart);
    CHECK(ClassifyTitleState(0x08) == TitleScreen::Notice);
    CHECK(ClassifyTitleState(0x0A) == TitleScreen::Unknown);
    CHECK(ClassifyTitleState(0x10) == TitleScreen::Notice);
    CHECK(ClassifyTitleState(0x12) == TitleScreen::Notice);
    CHECK(ClassifyTitleState(0x13) == TitleScreen::LoadDialog);
    CHECK(ClassifyTitleState(0x1A) == TitleScreen::LoadDialog);
    CHECK(ClassifyTitleState(0x1E) == TitleScreen::LoadDialog);
    CHECK(ClassifyTitleState(0x1F) == TitleScreen::MainMenu);
    CHECK(ClassifyTitleState(0x20) == TitleScreen::MainMenu);
    CHECK(ClassifyTitleState(0x21) == TitleScreen::Difficulty);
    CHECK(ClassifyTitleState(0x22) == TitleScreen::Difficulty);
    CHECK(ClassifyTitleState(0x23) == TitleScreen::LoadGame);
    CHECK(ClassifyTitleState(0x25) == TitleScreen::LoadGame);
    CHECK(ClassifyTitleState(0x26) == TitleScreen::Options);
    CHECK(ClassifyTitleState(0x28) == TitleScreen::Options);
    CHECK(ClassifyTitleState(0x29) == TitleScreen::Extras);
    CHECK(ClassifyTitleState(0x2A) == TitleScreen::Extras);
    CHECK(ClassifyTitleState(0x2B) == TitleScreen::Exit);
    CHECK(ClassifyTitleState(0x2C) == TitleScreen::Exit);
    CHECK(ClassifyTitleState(0x2D) == TitleScreen::Unknown);
    CHECK(ClassifyTitleState(0x2E) == TitleScreen::GameSetup);
    CHECK(ClassifyTitleState(0x31) == TitleScreen::GameSetup);
    CHECK(ClassifyTitleState(0x32) == TitleScreen::Extras);
    CHECK(ClassifyTitleState(0x37) == TitleScreen::Extras);
    CHECK(ClassifyTitleState(0x38) == TitleScreen::Starting);
    CHECK(ClassifyTitleState(0x3A) == TitleScreen::Starting);

    // NewGame commits only from the two input states after the save file was read.
    int allowed = 0;
    for (int32_t state = -1; state <= 0x40; state++)
    {
        if (TitleStateAllowsNewGame(state))
        {
            allowed++;
            CHECK(state == 0x20 || state == 0x22);
        }
    }
    CHECK(allowed == 2);
}

void TestTitleAdmission()
{
    const int32_t title = static_cast<int32_t>(GameArea::Title);
    const int32_t game = static_cast<int32_t>(GameArea::Game);

    CHECK(AdmitNewGame(title, 0x20, false, false, false) == TitleAdmission::Ok);
    CHECK(AdmitNewGame(title, 0x22, false, false, false) == TitleAdmission::Ok);

    // Each refusal on its own.
    CHECK(AdmitNewGame(title, 0x20, true, false, false) == TitleAdmission::NewGameQueued);
    CHECK(AdmitNewGame(title, 0x20, false, true, false) == TitleAdmission::AreaChange);
    CHECK(AdmitNewGame(title, 0x20, false, false, true) == TitleAdmission::LoadPending);
    CHECK(AdmitNewGame(game, 0x20, false, false, false) == TitleAdmission::NotAtMainMenu);
    CHECK(AdmitNewGame(title, 0x21, false, false, false) == TitleAdmission::NotAtMainMenu);
    CHECK(AdmitNewGame(title, 0x1F, false, false, false) == TitleAdmission::NotAtMainMenu);
    CHECK(AdmitNewGame(title, -1, false, false, false) == TitleAdmission::NotAtMainMenu);

    // Precedence: queued, then area change, then load pending, then position.
    CHECK(AdmitNewGame(game, 0x21, true, true, true) == TitleAdmission::NewGameQueued);
    CHECK(AdmitNewGame(game, 0x21, false, true, true) == TitleAdmission::AreaChange);
    CHECK(AdmitNewGame(game, 0x21, false, false, true) == TitleAdmission::LoadPending);

    CHECK(AdmitLoadSlot(false, false) == TitleAdmission::Ok);
    CHECK(AdmitLoadSlot(true, false) == TitleAdmission::NewGameQueued);
    CHECK(AdmitLoadSlot(false, true) == TitleAdmission::AreaChange);
    CHECK(AdmitLoadSlot(true, true) == TitleAdmission::NewGameQueued);
}

void TestCanSkipMovie()
{
    // Logos and the title movie.
    CHECK(CanSkipMovie(GameArea::Logo, -1, false, false, TitleScreen::None));
    CHECK(CanSkipMovie(GameArea::Title, -1, false, false, TitleScreen::Intro));
    // Never on title menus: Esc there backs out of a menu.
    CHECK(!CanSkipMovie(GameArea::Title, -1, false, false, TitleScreen::PressStart));
    CHECK(!CanSkipMovie(GameArea::Title, -1, false, false, TitleScreen::MainMenu));
    CHECK(!CanSkipMovie(GameArea::Title, -1, false, false, TitleScreen::Difficulty));
    CHECK(!CanSkipMovie(GameArea::Title, -1, false, false, TitleScreen::Notice));
    // In game: movie phase 12 or a skippable event, never a playable room (phase 1).
    CHECK(CanSkipMovie(GameArea::Game, 12, false, false, TitleScreen::None));
    CHECK(CanSkipMovie(GameArea::InGameStart, 12, false, false, TitleScreen::None));
    CHECK(CanSkipMovie(GameArea::Game, 13, true, true, TitleScreen::None));
    CHECK(!CanSkipMovie(GameArea::Game, 13, true, false, TitleScreen::None));
    CHECK(!CanSkipMovie(GameArea::Game, 1, false, false, TitleScreen::None));
    CHECK(!CanSkipMovie(GameArea::Game, 1, false, true, TitleScreen::None));
    CHECK(!CanSkipMovie(GameArea::Unknown, 12, false, false, TitleScreen::None));
    CHECK(!CanSkipMovie(GameArea::Startup, -1, false, false, TitleScreen::None));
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
}

int main()
{
    TestStructSizesAndOffsets();
    TestHeaderValidation();
    TestInputValidation();
    TestDebugActionValidation();
    TestNewGameAndSkipMovieValidation();
    TestTitleStateClassification();
    TestTitleAdmission();
    TestCanSkipMovie();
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
