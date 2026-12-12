using System.Text;
using IntelOrca.Biohazard.BioRand.RE0.Doors;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>
/// Door randomizer Mode: Solo is Rebecca alone until the end piece, where Billy joins (biorand/re0#164).
/// </summary>
[Collection(SeedTestCollection.Name)]
public sealed class DoorSoloTests
{
    private static readonly Map RealMap = Map.LoadEmbedded();

    private static RandomizerConfiguration Config(string json) =>
        TestMaps.DefaultConfig(RealMap) + RandomizerConfiguration.FromJson(json);

    [Theory]
    [InlineData("Solo", DoorMode.Solo)]
    [InlineData("solo", DoorMode.Solo)]
    [InlineData("coop", DoorMode.Coop)]
    [InlineData("other", DoorMode.Coop)]
    public void Mode_ParsesByName(string value, DoorMode expected)
    {
        Assert.Equal(expected, DoorRandomizerOptions.FromConfiguration(Config($$"""{"doors/mode": "{{value}}"}""")).Mode);
    }

    [Fact]
    public void SoloPool_LeavesOutRoomsThatNeedBilly_ButKeepsTheEndPiece()
    {
        var randomizer = new DoorRandomizer();
        var coop = randomizer.GetPool(RealMap);
        var solo = randomizer.GetPool(RealMap, DoorMode.Solo);
        Assert.True(solo.Rooms.Length < coop.Rooms.Length);
        var end = solo.EndPiece;
        Assert.Equal(["pl17", "pl18", "pl20", "pl21"], end.ToArray());
        Assert.Equal(coop.EndPiece.ToArray(), end.ToArray());
        Assert.All(end, x => Assert.Contains(solo.Rooms, r => r.Key == x));
        Assert.All(solo.Rooms.Where(x => !end.Contains(x.Key)), x => Assert.Null(DoorRules.NeedsAnotherCharacter(x)));
    }

    [Fact]
    public void Solo_BillyJoinsAtTheEndPieceEntrance()
    {
        for (var seed = 0; seed < 100; seed++)
        {
            var generation = Re0Generator.Generate(RealMap, Config("""{"doors/randomize": true, "doors/mode": "Solo"}"""), seed);
            var doors = generation.DoorResult!;
            Assert.True(doors.Start.Solo);
            var (room, entry) = doors.Start.PartnerJoin!.Value;
            Assert.Equal(room, generation.Map.Characters["billy"].Join);
            Assert.Equal(doors.Start.Room, generation.Map.Characters["rebecca"].Join);

            // Billy is only needed in the end piece.
            var end = new DoorRandomizer().GetPool(RealMap, DoorMode.Solo).EndPiece;
            Assert.Contains(room, end);
            Assert.All(doors.Rooms.Where(x => !end.Contains(x)), x => Assert.Null(DoorRules.NeedsAnotherCharacter(RealMap.GetRoom(x)!)));

            var file = Encoding.ASCII.GetString(Re0Randomizer.CreateModIni(seed, "abc1234", doors.Start, new ItemBoxOptions()));
            Assert.Contains($"start={doors.Start.Room}:0\npartner=0\npartner_join={room}:{entry}\n", file);
            Assert.Contains("Mode: Solo", generation.SpoilerLog);

            // Completable with Rebecca alone until Billy joins (the checker models his absence).
            var (completed, log) = PlaythroughChecker.Run(generation.Map, generation.Keys.Placements);
            Assert.True(completed, $"seed {seed}: {log}");

            if (seed == 0)
            {
                Assert.Contains("Mode: Solo", IntelOrca.Biohazard.BioRand.RE0.Mod.SpoilerLogHtml.Create(RealMap, seed, generation, "test"));
                var json = System.Text.Json.Nodes.JsonNode.Parse(IntelOrca.Biohazard.BioRand.RE0.Mod.SpoilerJson.CreateBytes(RealMap, seed, generation, "test", []))!;
                Assert.Equal(room, (string)json["partnerJoin"]!["room"]!);
                Assert.Equal(entry, (int)json["partnerJoin"]!["entry"]!);
            }
        }
    }

    [Fact]
    public void Coop_StartFileHasNoPartnerLines()
    {
        var generation = Re0Generator.Generate(RealMap, Config("""{"doors/randomize": true}"""), 3);
        Assert.False(generation.DoorResult!.Start.Solo);
        Assert.DoesNotContain("partner", Encoding.ASCII.GetString(Re0Randomizer.CreateModIni(3, "abc1234", generation.DoorResult.Start, new ItemBoxOptions())));
        Assert.DoesNotContain("Mode: Solo", generation.SpoilerLog);
        var json = System.Text.Json.Nodes.JsonNode.Parse(IntelOrca.Biohazard.BioRand.RE0.Mod.SpoilerJson.CreateBytes(RealMap, 3, generation, "test", []))!;
        Assert.Null(json["partnerJoin"]);
    }
}
