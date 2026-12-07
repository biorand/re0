using System.IO.Compression;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;
using CliProgram = IntelOrca.Biohazard.BioRand.RE0.Cli.Program;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>
/// Tests on the real map, src/BioRand.RE0/data/map.json.
/// </summary>
public sealed class RealMapTests : IDisposable
{
    /// <summary>
    /// Item pickups (entity type 0x71) in arrange\loctbl0100 (Normal), see the Item Placement Format wiki page.
    /// </summary>
    private const int NormalPickupCount = 220;

    private static readonly Map RealMap = Map.LoadEmbedded();

    private readonly string _tempDirectory = Path.Combine(Path.GetTempPath(), $"biorand-re0-tests-{Guid.NewGuid():N}");

    public void Dispose()
    {
        if (Directory.Exists(_tempDirectory))
            Directory.Delete(_tempDirectory, recursive: true);
    }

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
        var vanilla = RealMap.AllItemLocations
            .Where(x => x.Location.Item is int id && RealMap.GetItem(id)!.IsKey)
            .Select(x => new ItemPlacement(x.Location.GetLocationId(x.Room), x.Room.Key, x.Location.Id, x.Location.Item!.Value, 1, true));
        var (completed, log) = PlaythroughChecker.Run(RealMap, vanilla);
        Assert.True(completed, string.Join("\n", log));
    }

    [Fact]
    public void Seeds1000_AllCompletable()
    {
        var fixedLocations = RealMap.AllItemLocations
            .Where(x => x.Location.Fixed && RealMap.GetItem(x.Location.Item!.Value)!.IsKey)
            .ToDictionary(x => x.Location.GetLocationId(x.Room), x => x.Location.Item!.Value);

        Parallel.For(0, 1000, seed =>
        {
            var result = new KeyRandomizer().Randomize(RealMap, new Rng(seed));
            Assert.Equal(result.Placements.Length, result.Placements.Select(x => x.Location).Distinct().Count());
            Assert.Equal(result.Placements.Length, result.Placements.Select(x => x.ItemId).Distinct().Count());

            // Fixed keys stay where they are, and no other key is put at a fixed location.
            foreach (var placement in result.Placements)
            {
                if (fixedLocations.TryGetValue(placement.Location, out var vanilla))
                    Assert.Equal(vanilla, placement.ItemId);
                else
                    Assert.DoesNotContain(placement.ItemId, fixedLocations.Values);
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
        var gameDirectory = Directory.CreateDirectory(Path.Combine(_tempDirectory, "game")).FullName;
        var configPath = Path.Combine(_tempDirectory, "config.json");
        File.WriteAllText(configPath, "{}");
        var outputPath = Path.Combine(_tempDirectory, "out", "biorand-re0-1234.zip");

        var exitCode = CliProgram.CreateApp().Run(["generate", "--seed", "1234", "--config", configPath, "-i", gameDirectory, "-o", outputPath]);
        Assert.Equal(0, exitCode);

        using var archive = ZipFile.OpenRead(outputPath);
        using var reader = new StreamReader(archive.GetEntry(Re0Randomizer.LogFileName)!.Open());
        var log = reader.ReadToEnd();

        // The item section lists every location of every room as "<id>: <item>".
        var generation = Re0Generator.Generate(RealMap, TestMaps.DefaultConfig(RealMap), 1234);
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
