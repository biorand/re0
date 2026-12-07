using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>
/// Tests on the real map, src/BioRand.RE0/data/map.json.
/// </summary>
[Collection(SeedTestCollection.Name)]
public sealed class RealMapTests
{
    /// <summary>
    /// Item pickups (entity type 0x71) in arrange\loctbl0100 (Normal), see the Item Placement Format wiki page.
    /// </summary>
    private const int NormalPickupCount = 220;

    private static readonly Map RealMap = Map.LoadEmbedded();

    [Fact]
    public void IsValid()
    {
        Assert.Empty(MapValidator.GetErrors(RealMap));
    }

    [Fact]
    public void HasAllNormalPickups()
    {
        // Location ids below 100 are entry indices in loctbl0100; 100 and up are script pickups.
        var pickups = RealMap.AllItemLocations.Where(x => x.Location.Id < 100).ToArray();
        Assert.Equal(NormalPickupCount, pickups.Length);
        Assert.Equal(pickups.Length, pickups.Select(x => (x.Room.GameId, x.Location.Id)).Distinct().Count());
        Assert.All(RealMap.AllItemLocations.Where(x => x.Location.Id >= 100), x => Assert.True(x.Location.Fixed));
    }

    [Fact]
    public void VanillaIsCompletable()
    {
        // Optional locations are not routed (ch05/15 only spawns after the cable car split).
        var vanilla = RealMap.AllItemLocations
            .Where(x => !x.Location.Optional && x.Location.Item is int id && RealMap.GetItem(id)!.IsKey)
            .Select(x => new ItemPlacement(x.Location.GetLocationId(x.Room), x.Room.Key, x.Location.Id, x.Location.Item!.Value, 1, true));
        var (completed, log) = PlaythroughChecker.Run(RealMap, vanilla);
        Assert.True(completed, string.Join("\n", log));
    }

    [Fact]
    public void Seeds1000_AllCompletable()
    {
        var fixedLocations = RealMap.AllItemLocations
            .Where(x => x.Location.Fixed && !x.Location.Optional && RealMap.GetItem(x.Location.Item!.Value)!.IsKey)
            .ToDictionary(x => x.Location.GetLocationId(x.Room), x => x.Location.Item!.Value);

        SeedParallel.For(1000, seed =>
        {
            var result = new KeyRandomizer().Randomize(RealMap, new Rng(seed));
            Assert.Equal(result.Placements.Length, result.Placements.Select(x => x.Location).Distinct().Count());
            Assert.Equal(result.Placements.Length, result.Placements.Select(x => x.ItemId).Distinct().Count());

            // Fixed keys stay where they are, and no other key is put at a fixed location.
            // A location with allowed keys only gets one of them.
            foreach (var placement in result.Placements)
            {
                var location = RealMap.GetRoom(placement.Room)!.Items.Single(x => x.Id == placement.LocationId);
                if (location.AllowedKeys is int[] allowed)
                    Assert.Contains(placement.ItemId, allowed);
                if (fixedLocations.TryGetValue(placement.Location, out var vanilla))
                    Assert.Equal(vanilla, placement.ItemId);
                else
                    Assert.DoesNotContain(placement.ItemId, fixedLocations.Values);

                // bt02 T5 deletes every Dial pickup in the room (ObjDeleteType 113, 118). That is
                // safe only because the Dial is needed at ch03, before the split that leads there.
                if (placement.ItemId == 118)
                    Assert.NotEqual("bt02", RealMap.GetRoom(placement.Room)!.GameId);
            }

            var (completed, log) = PlaythroughChecker.Run(RealMap, result.Placements);
            Assert.True(completed, $"Seed {seed} can not be completed:\n{string.Join("\n", log)}");
        });
    }

    [Fact]
    public void Seeds_MoveKeys()
    {
        var layouts = Enumerable.Range(0, 20)
            .Select(seed => string.Join(",", new KeyRandomizer().Randomize(RealMap, new Rng(seed)).Placements.Select(x => $"{x.Location}={x.ItemId}")))
            .Distinct()
            .Count();
        Assert.True(layouts > 10, $"Only {layouts} distinct key layouts in 20 seeds");
    }

    [Fact]
    public void Generate_LogCoversAllPickups()
    {
        // The item section lists every location of every room as "<id>: <item>".
        var generation = Re0Generator.Generate(RealMap, TestMaps.DefaultConfig(RealMap), 1234);
        var log = generation.SpoilerLog;
        var all = RealMap.AllItemLocations.Select(x => x.Location.GetLocationId(x.Room)).Order().ToArray();
        Assert.Equal(all, generation.Placements.Select(x => x.Location).Order());
        Assert.Equal(NormalPickupCount, generation.Placements.Count(x => x.LocationId < 100));

        var itemStart = log.IndexOf("Items", log.IndexOf("Key Items", StringComparison.Ordinal) + 9, StringComparison.Ordinal);
        var itemSection = log[itemStart..log.IndexOf("Enemies", itemStart, StringComparison.Ordinal)];
        foreach (var room in RealMap.Rooms.Values.Where(x => x.Items.Length != 0))
        {
            var start = itemSection.IndexOf(room.Label, StringComparison.Ordinal);
            Assert.True(start != -1, $"{room.Key} is missing from the log");
            foreach (var location in room.Items)
                Assert.Contains($"{location.Id}: ", itemSection[start..]);
        }
        Assert.Equal(RealMap.AllItemLocations.Count(), CountItemLines(itemSection));
    }

    [Fact]
    public void Generate_KeepsFixedItems()
    {
        var generation = Re0Generator.Generate(RealMap, TestMaps.DefaultConfig(RealMap), 99);
        var placements = generation.Placements.ToDictionary(x => x.Location);
        foreach (var (room, location) in RealMap.AllItemLocations.Where(x => x.Location.Fixed))
        {
            var placement = placements[location.GetLocationId(room)];
            Assert.Equal(location.Item, placement.ItemId);
        }
    }

    private static int CountItemLines(string section) =>
        section.Split('\n').Count(line => System.Text.RegularExpressions.Regex.IsMatch(line, @"^\s+\d+: "));
}
