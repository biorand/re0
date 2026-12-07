#include "warp_validation.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace
{
    int g_failures = 0;

    void Fail(const char* expr, int line)
    {
        std::fprintf(stderr, "FAIL (%s:%d): %s\n", __FILE__, line, expr);
        ++g_failures;
    }

#define CHECK(expr)                                                                                                    \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(expr))                                                                                                   \
            Fail(#expr, __LINE__);                                                                                     \
    } while (false)

    bool Contains(const char* haystack, const char* needle)
    {
        return std::strstr(haystack, needle) != nullptr;
    }

    int RoomId(const char* code)
    {
        return biorand::ParseRoomSpec(code);
    }

    void TestFormatAndParseRoomSpec()
    {
        char buf[16];
        for (int i = 0; i < biorand::kRoomCount; ++i)
        {
            biorand::FormatWarpRoomCode(i, buf);
            CHECK(std::strlen(buf) == 4);
            CHECK(biorand::ParseRoomSpec(buf) == i);

            char decimal[16];
            std::snprintf(decimal, sizeof(decimal), "%d", i);
            CHECK(biorand::ParseRoomSpec(decimal) == i);

            char hex[16];
            std::snprintf(hex, sizeof(hex), "0x%x", i);
            CHECK(biorand::ParseRoomSpec(hex) == i);
        }

        biorand::FormatWarpRoomCode(-1, buf);
        CHECK(std::strcmp(buf, "#-1") == 0);
        biorand::FormatWarpRoomCode(biorand::kRoomCount, buf);
        CHECK(std::strcmp(buf, "#355") == 0);

        // Stage boundaries and known codes.
        CHECK(RoomId("tr00") == 0);
        CHECK(RoomId("tr23") == 35);
        CHECK(RoomId("sh00") == 36);
        CHECK(RoomId("sh31") == 85);
        CHECK(RoomId("dm00") == 86);
        CHECK(RoomId("dm0c") == 98);
        CHECK(RoomId("ch00") == 99);
        CHECK(RoomId("ch20") == 131);
        CHECK(RoomId("bt00") == 132);
        CHECK(RoomId("bt08") == 140);
        CHECK(RoomId("pl00") == 141);
        CHECK(RoomId("pl11") == 158);
        CHECK(RoomId("pl21") == 174);
        CHECK(RoomId("dt00") == 175);
        CHECK(RoomId("ds00") == 205);
        CHECK(RoomId("dd00") == 231);
        CHECK(RoomId("dc00") == 239);
        CHECK(RoomId("dp00") == 274);
        CHECK(RoomId("dp50") == 354);

        // Case-insensitivity.
        CHECK(RoomId("TR05") == 5);
        CHECK(RoomId("Pl11") == 158);
        CHECK(RoomId("sH1E") == 66);
        CHECK(RoomId("Dc12") == 257);

        // Reject out-of-range and malformed specs.
        CHECK(biorand::ParseRoomSpec(nullptr) == -1);
        CHECK(biorand::ParseRoomSpec("") == -1);
        CHECK(biorand::ParseRoomSpec("tr") == -1);
        CHECK(biorand::ParseRoomSpec("tr0") == -1);
        CHECK(biorand::ParseRoomSpec("tr005") == -1);
        CHECK(biorand::ParseRoomSpec("tr24") == -1);
        CHECK(biorand::ParseRoomSpec("tr+5") == -1);
        CHECK(biorand::ParseRoomSpec("tr-1") == -1);
        CHECK(biorand::ParseRoomSpec("tr 5") == -1);
        CHECK(biorand::ParseRoomSpec("trzz") == -1);
        CHECK(biorand::ParseRoomSpec("xx00") == -1);
        CHECK(biorand::ParseRoomSpec("dp51") == -1);
        CHECK(biorand::ParseRoomSpec("-1") == -1);
        CHECK(biorand::ParseRoomSpec("+5") == -1);
        CHECK(biorand::ParseRoomSpec(" 5") == -1);
        CHECK(biorand::ParseRoomSpec("5 ") == -1);
        CHECK(biorand::ParseRoomSpec("355") == -1);
        CHECK(biorand::ParseRoomSpec("0x163") == -1);
        CHECK(biorand::ParseRoomSpec("99999999999999999999999999") == -1);
    }

    void TestParseWarpSpec()
    {
        biorand::WarpTarget warp{};

        CHECK(biorand::ParseWarpSpec("tr05", warp));
        CHECK(warp.room == 5 && warp.entry == 0);

        CHECK(biorand::ParseWarpSpec("pl11", warp));
        CHECK(warp.room == 158 && warp.entry == 0);

        CHECK(biorand::ParseWarpSpec("tr0c:1", warp));
        CHECK(warp.room == 12 && warp.entry == 1);

        CHECK(biorand::ParseWarpSpec("sh00:0x9", warp));
        CHECK(warp.room == 36 && warp.entry == 9);

        CHECK(biorand::ParseWarpSpec("158:0", warp));
        CHECK(warp.room == 158 && warp.entry == 0);

        // Entries >= 16 are parsed so validation can report room-specific bounds.
        CHECK(biorand::ParseWarpSpec("pl11:16", warp));
        CHECK(warp.room == 158 && warp.entry == 16);

        CHECK(biorand::ParseWarpSpec("pl11:99", warp));
        CHECK(warp.room == 158 && warp.entry == 99);

        // Syntax errors rejected.
        CHECK(!biorand::ParseWarpSpec(nullptr, warp));
        CHECK(!biorand::ParseWarpSpec("", warp));
        CHECK(!biorand::ParseWarpSpec(":0", warp));
        CHECK(!biorand::ParseWarpSpec("pl11:", warp));
        CHECK(!biorand::ParseWarpSpec("pl11:-1", warp));
        CHECK(!biorand::ParseWarpSpec("pl11:+1", warp));
        CHECK(!biorand::ParseWarpSpec("pl11: 1", warp));
        CHECK(!biorand::ParseWarpSpec("pl11:1 ", warp));
        CHECK(!biorand::ParseWarpSpec("pl11:abc", warp));
        CHECK(!biorand::ParseWarpSpec("pl11:1:2", warp));
        CHECK(!biorand::ParseWarpSpec("bad:0", warp));
        CHECK(!biorand::ParseWarpSpec("tr24:0", warp));
        CHECK(!biorand::ParseWarpSpec("pl11:99999999999999999999999999", warp));
    }

    void TestEntryCountTableInvariants()
    {
        CHECK(biorand::GetRoomEntryCount(RoomId("pl11")) == 1);
        CHECK(biorand::GetRoomEntryCount(RoomId("pl1d")) == 1);
        CHECK(biorand::GetRoomEntryCount(RoomId("tr05")) == 1);
        CHECK(biorand::GetRoomEntryCount(RoomId("tr0c")) == 4);
        CHECK(biorand::GetRoomEntryCount(RoomId("sh00")) == 10);
        CHECK(biorand::GetRoomEntryCount(RoomId("sh0a")) == 9);
        CHECK(biorand::GetRoomEntryCount(RoomId("sh29")) == 9);
        CHECK(biorand::GetRoomEntryCount(RoomId("bt02")) == 7);
        CHECK(biorand::GetRoomEntryCount(RoomId("bt06")) == 2);
        CHECK(biorand::GetRoomEntryCount(RoomId("bt07")) == 3);
        CHECK(biorand::GetRoomEntryCount(RoomId("bt08")) == 4);
        CHECK(biorand::GetRoomEntryCount(RoomId("tr07")) == 3);
        CHECK(biorand::GetRoomEntryCount(RoomId("tr1f")) == 5);
        CHECK(biorand::GetRoomEntryCount(RoomId("sh07")) == 4);
        CHECK(biorand::GetRoomEntryCount(RoomId("sh20")) == 6);
        CHECK(biorand::GetRoomEntryCount(RoomId("tr03")) == 2);
        CHECK(biorand::GetRoomEntryCount(RoomId("tr14")) == 0);

        CHECK(biorand::GetMaxPossibleEntryCount(RoomId("tr07")) == 5);
        CHECK(biorand::GetMaxPossibleEntryCount(RoomId("sh07")) == 6);
        CHECK(biorand::GetMaxPossibleEntryCount(RoomId("pl11")) == 1);

        const char* missingSceneStubs[] = {
            "tr12", "tr13", "tr14", "tr17", "tr19", "tr23", "sh21", "sh2b",
            "sh2c", "sh2d", "ch12", "ch16", "ch1a", "ch1e", "pl08", "pl1c",
        };
        int zeroCount = 0;
        for (const char* stub : missingSceneStubs)
        {
            const int id = RoomId(stub);
            CHECK(id >= 0 && id < biorand::kGameplayRoomCount);
            CHECK(biorand::GetRoomEntryCount(id) == 0);
            CHECK(biorand::GetMaxPossibleEntryCount(id) == 0);
        }

        for (int i = 0; i < biorand::kGameplayRoomCount; ++i)
        {
            const uint8_t c = biorand::GetRoomEntryCount(i);
            if (c == 0)
                ++zeroCount;
            else
                CHECK(c >= 1 && c <= 10 && c <= biorand::kMaxSceneEntries);
        }
        CHECK(zeroCount == 16);

        CHECK(biorand::GetRoomEntryCount(-1) == 0);
        CHECK(biorand::GetRoomEntryCount(175) == 0);
        CHECK(biorand::GetRoomEntryCount(354) == 0);
        CHECK(biorand::GetMaxPossibleEntryCount(-1) == 0);
        CHECK(biorand::GetMaxPossibleEntryCount(175) == 0);
    }

    void TestValidateWarpStatic()
    {
        char msg[160];

        // Exact issue #71 crash case: warp=pl11:1
        {
            const auto res = biorand::ValidateWarpStatic(RoomId("pl11"), 1);
            CHECK(!res.Ok());
            CHECK(res.error == biorand::WarpValidationError::EntryOutOfRange);
            CHECK(res.validEntryCount == 1);
            biorand::FormatWarpValidationError(res, msg);
            CHECK(Contains(msg, "pl11"));
            CHECK(Contains(msg, "entry 1"));
            CHECK(Contains(msg, "valid entry: 0"));
        }

        // Valid baseline cases.
        CHECK(biorand::ValidateWarpStatic(RoomId("pl11"), 0).Ok());
        CHECK(biorand::ValidateWarpStatic(RoomId("tr0c"), 1).Ok());
        CHECK(biorand::ValidateWarpStatic(RoomId("sh00"), 9).Ok());
        CHECK(biorand::ValidateWarpStatic(RoomId("bt02"), 6).Ok());
        // Expanding bgchange variant upper bounds allowed at parse time.
        CHECK(biorand::ValidateWarpStatic(RoomId("tr07"), 4).Ok());
        CHECK(biorand::ValidateWarpStatic(RoomId("sh07"), 5).Ok());

        // Out-of-range rejections.
        {
            const auto res = biorand::ValidateWarpStatic(RoomId("tr07"), 5);
            CHECK(!res.Ok());
            CHECK(res.error == biorand::WarpValidationError::EntryOutOfRange);
            biorand::FormatWarpValidationError(res, msg);
            CHECK(Contains(msg, "max 5 entries across variants; valid entries: 0..4"));
        }
        {
            const auto res = biorand::ValidateWarpStatic(RoomId("sh07"), 6);
            CHECK(!res.Ok());
            CHECK(res.error == biorand::WarpValidationError::EntryOutOfRange);
            biorand::FormatWarpValidationError(res, msg);
            CHECK(Contains(msg, "max 6 entries across variants; valid entries: 0..5"));
        }
        {
            const auto res = biorand::ValidateWarpStatic(RoomId("sh00"), 10);
            CHECK(!res.Ok());
            CHECK(res.error == biorand::WarpValidationError::EntryOutOfRange);
            biorand::FormatWarpValidationError(res, msg);
            CHECK(Contains(msg, "10 entries; valid entries: 0..9"));
        }
        CHECK(biorand::ValidateWarpStatic(RoomId("pl11"), 16).error == biorand::WarpValidationError::EntryOutOfRange);
        CHECK(biorand::ValidateWarpStatic(RoomId("pl11"), -1).error == biorand::WarpValidationError::EntryOutOfRange);

        // Missing scene data stubs.
        {
            const auto res = biorand::ValidateWarpStatic(RoomId("tr12"), 0);
            CHECK(!res.Ok());
            CHECK(res.error == biorand::WarpValidationError::NoSceneData);
            biorand::FormatWarpValidationError(res, msg);
            CHECK(Contains(msg, "tr12"));
            CHECK(Contains(msg, "no scene data"));
        }
        CHECK(biorand::ValidateWarpStatic(RoomId("tr14"), 0).error == biorand::WarpValidationError::NoSceneData);

        // Demo rooms >= 175 always fail changeRoom.
        for (const char* demo : {"dt00", "ds00", "dd00", "dc12", "dp50"})
        {
            const auto res = biorand::ValidateWarpStatic(RoomId(demo), 0);
            CHECK(!res.Ok());
            CHECK(res.error == biorand::WarpValidationError::DemoRoom);
            biorand::FormatWarpValidationError(res, msg);
            CHECK(Contains(msg, demo));
            CHECK(Contains(msg, "demo/cutscene"));
        }

        // Invalid room indices.
        CHECK(biorand::ValidateWarpStatic(-1, 0).error == biorand::WarpValidationError::InvalidRoom);
        CHECK(biorand::ValidateWarpStatic(355, 0).error == biorand::WarpValidationError::InvalidRoom);
    }

    void TestValidateWarpRuntime()
    {
        char msg[160];

        // sh00 (10 entries) vs variants sh0a / sh29 (9 entries).
        CHECK(biorand::ValidateWarpRuntime(RoomId("sh00"), RoomId("sh00"), 9).Ok());
        for (const char* variant : {"sh0a", "sh29"})
        {
            const auto res = biorand::ValidateWarpRuntime(RoomId("sh00"), RoomId(variant), 9);
            CHECK(!res.Ok());
            CHECK(res.error == biorand::WarpValidationError::EntryOutOfRange);
            CHECK(res.validEntryCount == 9);
            biorand::FormatWarpValidationError(res, msg);
            CHECK(Contains(msg, variant));
            CHECK(Contains(msg, "sh00"));
            CHECK(Contains(msg, "valid entries: 0..8"));
            CHECK(biorand::ValidateWarpRuntime(RoomId("sh00"), RoomId(variant), 8).Ok());
        }

        // bt02 (7) vs bt06 (2), bt07 (3), bt08 (4).
        for (int e = 0; e <= 6; ++e)
            CHECK(biorand::ValidateWarpRuntime(RoomId("bt02"), RoomId("bt02"), e).Ok());
        CHECK(biorand::ValidateWarpRuntime(RoomId("bt02"), RoomId("bt06"), 1).Ok());
        CHECK(biorand::ValidateWarpRuntime(RoomId("bt02"), RoomId("bt06"), 2).error ==
              biorand::WarpValidationError::EntryOutOfRange);
        CHECK(biorand::ValidateWarpRuntime(RoomId("bt02"), RoomId("bt07"), 2).Ok());
        CHECK(biorand::ValidateWarpRuntime(RoomId("bt02"), RoomId("bt07"), 3).error ==
              biorand::WarpValidationError::EntryOutOfRange);
        CHECK(biorand::ValidateWarpRuntime(RoomId("bt02"), RoomId("bt08"), 3).Ok());
        CHECK(biorand::ValidateWarpRuntime(RoomId("bt02"), RoomId("bt08"), 4).error ==
              biorand::WarpValidationError::EntryOutOfRange);

        // Expanding variants: tr07 -> tr1f (3 -> 5), sh07 -> sh20 (4 -> 6).
        CHECK(biorand::ValidateWarpRuntime(RoomId("tr07"), RoomId("tr07"), 4).error ==
              biorand::WarpValidationError::EntryOutOfRange);
        CHECK(biorand::ValidateWarpRuntime(RoomId("tr07"), RoomId("tr1f"), 4).Ok());
        CHECK(biorand::ValidateWarpRuntime(RoomId("sh07"), RoomId("sh07"), 5).error ==
              biorand::WarpValidationError::EntryOutOfRange);
        CHECK(biorand::ValidateWarpRuntime(RoomId("sh07"), RoomId("sh20"), 5).Ok());

        // tr03 -> tr14 shadow stub has 0 entries.
        CHECK(biorand::ValidateWarpRuntime(RoomId("tr03"), RoomId("tr03"), 0).Ok());
        {
            const auto res = biorand::ValidateWarpRuntime(RoomId("tr03"), RoomId("tr14"), 0);
            CHECK(!res.Ok());
            CHECK(res.error == biorand::WarpValidationError::NoSceneData);
            biorand::FormatWarpValidationError(res, msg);
            CHECK(Contains(msg, "variant tr14 (from tr03) has no scene data"));
        }

        // Demo / invalid resolved room.
        CHECK(biorand::ValidateWarpRuntime(RoomId("tr03"), RoomId("dt00"), 0).error ==
              biorand::WarpValidationError::DemoRoom);
        CHECK(biorand::ValidateWarpRuntime(RoomId("tr03"), -1, 0).error ==
              biorand::WarpValidationError::InvalidRoom);
    }

    void TestWarpListMixedScenario()
    {
        const char* tokens[] = {"pl11:1", "tr0c:1", "tr12:0", "dt00:0", "pl11:0"};
        std::vector<biorand::WarpTarget> accepted;
        std::vector<std::string> errors;

        for (const char* tok : tokens)
        {
            biorand::WarpTarget target{};
            CHECK(biorand::ParseWarpSpec(tok, target));
            const auto res = biorand::ValidateWarpStatic(target.room, target.entry);
            if (res.Ok())
            {
                accepted.push_back(target);
            }
            else
            {
                char msg[160];
                biorand::FormatWarpValidationError(res, msg);
                errors.emplace_back(msg);
            }
        }

        CHECK(accepted.size() == 2);
        CHECK(accepted[0].room == RoomId("tr0c") && accepted[0].entry == 1);
        CHECK(accepted[1].room == RoomId("pl11") && accepted[1].entry == 0);
        CHECK(errors.size() == 3);
        CHECK(Contains(errors[0].c_str(), "pl11") && Contains(errors[0].c_str(), "valid entry: 0"));
        CHECK(Contains(errors[1].c_str(), "tr12") && Contains(errors[1].c_str(), "no scene data"));
        CHECK(Contains(errors[2].c_str(), "dt00") && Contains(errors[2].c_str(), "demo/cutscene"));
    }
} // namespace

int main()
{
    TestFormatAndParseRoomSpec();
    TestParseWarpSpec();
    TestEntryCountTableInvariants();
    TestValidateWarpStatic();
    TestValidateWarpRuntime();
    TestWarpListMixedScenario();

    if (g_failures != 0)
    {
        std::fprintf(stderr, "warp_validation_test: %d failure(s)\n", g_failures);
        return 1;
    }

    std::printf("warp_validation_test: all checks passed\n");
    return 0;
}
