using IntelOrca.Biohazard.BioRand.RE0.Doors;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Mod;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>
/// The seed layout the bot plays: rebuilt from a spoiler, it matches the generator's own map, and the
/// checker's events say the same as its log.
/// </summary>
[Collection(SeedTestCollection.Name)]
public sealed class SeedLayoutTests
{
    private static readonly Map RealMap = Map.LoadEmbedded();

    /// <summary>A config with door randomization on; <paramref name="rooms"/> is a fraction, the option a percentage (biorand/re0#161).</summary>
    internal static RandomizerConfiguration DoorConfig(double rooms) =>
        TestMaps.DefaultConfig(RealMap) + RandomizerConfiguration.FromJson($$"""{"{{DoorRandomizerOptions.RandomizeKey}}": true, "{{DoorRandomizerOptions.RoomsKey}}": {{(rooms * 100).ToString(System.Globalization.CultureInfo.InvariantCulture)}}}""");

    internal static string Spoiler(int seed, double rooms)
    {
        var generation = Re0Generator.Generate(RealMap, DoorConfig(rooms), seed);
        return SpoilerJson.Create(RealMap, seed, generation, "test");
    }

    [Fact]
    public void Seed21249_CheckerLog()
    {
        var layout = SeedLayout.FromSeed(RealMap, new DoorRandomizerOptions { Enabled = true, RoomFraction = 0.5 }, 21249);
        var result = layout.Play();
        Assert.True(result.Completed);
        Assert.Equal(("sh13", 0), (layout.StartRoom, layout.StartEntry));
        Assert.Equal(
            [
                "Enter sh13", "Enter ch0e", "Enter sh04", "Enter sh08", "Pick up Sterilizing Agent at ch0e/0", "Enter sh01",
                "Pick up Shaft Key at sh08/8", "Enter dm03", "Pick up Microfilm A at sh01/5", "Enter sh16", "Enter sh0f",
                "Enter sh17", "Enter ch0f", "Enter pl06", "Enter pl21", "Enter ch06", "Enter pl17", "Enter sh03",
                "Pick up Shaft Key at pl17/2", "Enter pl20", "Pick up Microfilm B at pl20/2", "Take no-return exit pl20->pl18",
                "Enter pl18",
            ],
            result.Log);
    }

    [Fact]
    public void Events_MatchLog()
    {
        var layout = SeedLayout.FromSeed(RealMap, new DoorRandomizerOptions { Enabled = true, RoomFraction = 0.5 }, 21249);
        var result = layout.Play();
        var entered = result.Events.Where(x => x.Kind == PlaythroughEventKind.Enter).Select(x => $"Enter {x.Room}");
        Assert.Equal(result.Log.Where(x => x.StartsWith("Enter ", StringComparison.Ordinal)), entered);
        var picked = result.Events.Where(x => x.Kind == PlaythroughEventKind.PickUp).Select(x => x.Location);
        Assert.Equal(["ch0e/0", "sh08/8", "sh01/5", "pl17/2", "pl20/2"], picked);
        var exit = Assert.Single(result.Events, x => x.Kind == PlaythroughEventKind.NoReturn);
        Assert.Equal(("pl20", 2, "pl18"), (exit.From, exit.DoorId, exit.Room));
        // Every entered room after the start says where it was entered from, except the no-return arrival.
        Assert.All(result.Events.Where(x => x.Kind == PlaythroughEventKind.Enter).Skip(1).Where(x => x.Room != "pl18"),
            x => Assert.NotNull(x.From));
    }

    [Theory]
    [InlineData(0.0)]
    [InlineData(0.5)]
    [InlineData(1.0)]
    public void FromSpoiler_MatchesGeneratorMap(double rooms)
    {
        SeedParallel.For(40, i =>
        {
            var seed = 1000 + i * 37;
            var generation = Re0Generator.Generate(RealMap, DoorConfig(rooms), seed);
            var json = SpoilerJson.Create(RealMap, seed, generation, "test");
            var fromSpoiler = SeedLayout.FromSpoiler(json, RealMap);
            Assert.True(generation.Map.ToJson() == fromSpoiler.Map.ToJson(), $"seed {seed} ({rooms}): rebuilt map differs");
            Assert.Equal((generation.DoorResult!.Start.Room, generation.DoorResult.Start.Entry), (fromSpoiler.StartRoom, fromSpoiler.StartEntry));
            var keys = generation.Placements.Where(x => x.IsKey).OrderBy(x => x.Location, StringComparer.Ordinal).ToList();
            Assert.Equal(keys, fromSpoiler.Placements.Where(x => x.IsKey).OrderBy(x => x.Location, StringComparer.Ordinal).ToList());
            // The spoiler lists fixed key locations too (the key randomizer leaves them out), so
            // its playthrough also picks those up; the rooms and the order they open in are the same.
            var fromSeed = SeedLayout.FromSeed(RealMap, DoorRandomizerOptions.FromConfiguration(DoorConfig(rooms)), seed).Play();
            var spoilerRun = fromSpoiler.Play();
            Assert.Equal(Entered(fromSeed), Entered(spoilerRun));
            var seedPickups = PickedUp(fromSeed).ToHashSet();
            Assert.Subset(PickedUp(spoilerRun).ToHashSet(), seedPickups);
            Assert.All(PickedUp(spoilerRun).Where(x => !seedPickups.Contains(x)), x =>
                Assert.True(IsFixed(generation.Map, x), $"seed {seed}: {x} is picked up from the spoiler only"));
        });
    }

    /// <summary>
    /// Solo (biorand/re0#164): the spoiler's partnerJoin puts Billy's join in the end piece's entrance
    /// room, as the generator's map does.
    /// </summary>
    [Fact]
    public void FromSpoiler_Solo_MatchesGeneratorMap()
    {
        var config = DoorConfig(0.5) + RandomizerConfiguration.FromJson("""{"doors/mode": "Solo"}""");
        SeedParallel.For(10, i =>
        {
            var seed = 3000 + i * 41;
            var generation = Re0Generator.Generate(RealMap, config, seed);
            var join = generation.DoorResult!.Start.PartnerJoin!.Value.Room;
            var fromSpoiler = SeedLayout.FromSpoiler(SpoilerJson.Create(RealMap, seed, generation, "test"), RealMap);
            Assert.Equal(join, fromSpoiler.Map.Characters["billy"].Join);
            Assert.Equal(generation.DoorResult.Start.Room, fromSpoiler.Map.Characters["rebecca"].Join);
            Assert.True(generation.Map.ToJson() == fromSpoiler.Map.ToJson(), $"seed {seed}: rebuilt map differs");
        });
    }

    private static IEnumerable<string> Entered(PlaythroughResult result) =>
        result.Events.Where(x => x.Kind is PlaythroughEventKind.Enter or PlaythroughEventKind.NoReturn).Select(x => $"{x.Kind} {x.Room}");

    private static IEnumerable<string> PickedUp(PlaythroughResult result) =>
        result.Events.Where(x => x.Kind == PlaythroughEventKind.PickUp).Select(x => x.Location!);

    private static bool IsFixed(Map map, string location)
    {
        var slash = location.LastIndexOf('/');
        var room = map.GetRoom(location[..slash])!;
        return room.Items.Single(x => x.GetLocationId(room) == location).Fixed;
    }

    [Fact]
    public void FromSpoiler_WithoutDoorRandomization_UsesVanillaMap()
    {
        var generation = Re0Generator.Generate(RealMap, TestMaps.DefaultConfig(RealMap), 5);
        var layout = SeedLayout.FromSpoiler(SpoilerJson.Create(RealMap, 5, generation, "test"), RealMap);
        Assert.Equal(RealMap.BeginRoom!.Key, layout.StartRoom);
        Assert.True(layout.Play().Completed);
    }
}
