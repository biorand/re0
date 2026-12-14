using IntelOrca.Biohazard.BioRand.RE0.Doors;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>
/// The options page layout and the key and item randomizer switches (biorand/re0#161).
/// </summary>
public sealed class OptionsPageTests
{
    private static readonly Map RealMap = Map.LoadEmbedded();

    private static RandomizerConfiguration Config(string json) =>
        TestMaps.DefaultConfig(RealMap) + RandomizerConfiguration.FromJson(json);

    [Fact]
    public void General_HasItemBoxThenDoors_AndNoDoorsPage()
    {
        var definition = Re0ConfigurationDefinition.Create(RealMap);
        Assert.DoesNotContain(definition.Pages, x => x.Label == "Doors");
        var general = Assert.Single(definition.Pages, x => x.Label == "General");
        Assert.Equal(["Item Box", "Doors"], general.Groups.Select(x => x.Label).ToArray());
        var doors = general.Groups[1];
        Assert.Null(doors.Warning);
        Assert.Equal([DoorRandomizerOptions.RandomizeKey, DoorRandomizerOptions.RoomsKey, DoorRandomizerOptions.ModeKey, DoorSkipOptions.Key], doors.Items.Select(x => x.Id ?? "").ToArray());
        var mode = doors.Items[2];
        Assert.Equal(("dropdown", (object)"Coop"), (mode.Type, mode.Default!));
        Assert.Equal(["Coop", "Solo"], mode.Options!);
        Assert.DoesNotContain(doors.Items, x => x.Label!.Contains("xperimental", StringComparison.Ordinal));
        var rooms = doors.Items[1];
        Assert.Equal((0.0, 100.0, 1.0), (rooms.Min, rooms.Max, rooms.Step));
        var skip = doors.Items[3];
        Assert.Equal(("dropdown", (object)"Off"), (skip.Type, skip.Default!));
        Assert.Equal(["Off", "Always", "On press"], skip.Options!);
    }

    [Fact]
    public void DoorSkip_ByOptionName_DefaultOff()
    {
        Assert.Equal(DoorSkip.Off, DoorSkipOptions.FromConfiguration(TestMaps.DefaultConfig(RealMap)));
        Assert.Equal(DoorSkip.Off, DoorSkipOptions.FromConfiguration(RandomizerConfiguration.FromJson("{}")));
        Assert.Equal(DoorSkip.Always, DoorSkipOptions.FromConfiguration(Config("""{"doors/skip": "Always"}""")));
        Assert.Equal(DoorSkip.OnPress, DoorSkipOptions.FromConfiguration(Config("""{"doors/skip": "On press"}""")));
        Assert.Equal(DoorSkip.OnPress, DoorSkipOptions.Parse("onpress"));
        // Every option of the dropdown is understood, in enum order.
        Assert.Equal(Enum.GetValues<DoorSkip>(), DoorSkipOptions.Options.Select(DoorSkipOptions.Parse).ToArray());
        // Unknown names and numbers fall back to Off.
        Assert.Equal(DoorSkip.Off, DoorSkipOptions.Parse("1"));
        Assert.Equal(DoorSkip.Off, DoorSkipOptions.Parse("sometimes"));
    }

    [Fact]
    public void Items_HasKeyAndItemSwitches_AndWeaponsHasNoDescription()
    {
        var page = Assert.Single(Re0ConfigurationDefinition.Create(RealMap).Pages, x => x.Label == "Items");
        var general = page.Groups[0];
        Assert.Equal([ItemRandomizerOptions.RandomizeKeysKey, ItemRandomizerOptions.RandomizeItemsKey], general.Items.Select(x => x.Id ?? "").ToArray());
        Assert.All(general.Items, x => Assert.Equal(("switch", (object)true), (x.Type, x.Default!)));
        Assert.Null(Assert.Single(page.Groups, x => x.Label == "Weapons").Warning);
    }

    [Fact]
    public void RoomsPercent_IsAFraction()
    {
        Assert.Equal(0.25, DoorRandomizerOptions.FromConfiguration(Config("""{"doors/rooms-percent": 25}""")).RoomFraction);
        Assert.Equal(1.0, DoorRandomizerOptions.FromConfiguration(TestMaps.DefaultConfig(RealMap)).RoomFraction);
        Assert.Equal(1.0, DoorRandomizerOptions.FromConfiguration(Config("""{"doors/rooms-percent": 250}""")).RoomFraction);

        // A profile from before #161 still has doors/rooms (a fraction): it is ignored and gets the default, 100%.
        Assert.Equal(1.0, DoorRandomizerOptions.FromConfiguration(Config("""{"doors/randomize": true, "doors/rooms": 0.5}""")).RoomFraction);
        // Without the definition's defaults merged in (a direct Re0Generator call), the fallback is 100% too.
        Assert.Equal(1.0, DoorRandomizerOptions.FromConfiguration(RandomizerConfiguration.FromJson("""{"doors/randomize": true}""")).RoomFraction);
    }

    [Theory]
    [InlineData(1)]
    [InlineData(27003)]
    public void KeysOff_EveryKeyIsVanilla(int seed)
    {
        var generation = Re0Generator.Generate(RealMap, Config("""{"items/randomize-keys": false}"""), seed);
        var vanillaKeys = RealMap.AllItemLocations
            .Where(x => x.Location.Item is int item && RealMap.GetItem(item)!.IsKey)
            .Select(x => (x.Location.GetLocationId(x.Room), x.Location.Item!.Value))
            .OrderBy(x => x.Item1, StringComparer.Ordinal)
            .ToArray();
        Assert.Equal(vanillaKeys, generation.Keys.Placements.Select(x => (x.Location, x.ItemId)).ToArray());
        Assert.Empty(generation.Keys.RouteOrder);
        Assert.Contains("(not randomized)", generation.SpoilerLog);
        var html = IntelOrca.Biohazard.BioRand.RE0.Mod.SpoilerLogHtml.Create(RealMap, seed, generation, "test");
        Assert.Contains("Keys are not randomized", html);
        Assert.DoesNotContain("No key items.", html);
        Assert.NotEmpty(generation.Items.Where(x => !x.IsEmpty && x.ItemId != Vanilla(x.Location)));
    }

    [Theory]
    [InlineData(1)]
    [InlineData(27003)]
    public void KeysAndItemsOff_EveryLocationIsVanilla(int seed)
    {
        var generation = Re0Generator.Generate(RealMap, Config("""{"items/randomize-keys": false, "items/randomize-items": false}"""), seed);
        Assert.Equal(RealMap.AllItemLocations.Count(), generation.Placements.Length);
        Assert.All(generation.Placements, x => Assert.Equal(Vanilla(x.Location), x.ItemId));
    }

    [Theory]
    [InlineData(1)]
    [InlineData(27003)]
    public void ItemsOff_KeysOn_OnlyKeysAndTheItemsTheyDisplacedMove(int seed)
    {
        var config = Config("""{"items/randomize-items": false}""");
        var generation = Re0Generator.Generate(RealMap, config, seed);
        var keyed = generation.Keys.Placements.Select(x => x.Location).ToHashSet();

        // Keys are where the key randomizer put them, as with items on.
        Assert.Equal(
            Re0Generator.Generate(RealMap, TestMaps.DefaultConfig(RealMap), seed).Keys.Placements.ToArray(),
            generation.Keys.Placements.ToArray());

        // Every other location keeps its vanilla item, unless a key used to be there.
        foreach (var placement in generation.Items)
        {
            var vanilla = Vanilla(placement.Location);
            if (!RealMap.GetItem(vanilla)!.IsKey)
                Assert.Equal(vanilla, placement.ItemId);
            else
                Assert.False(!placement.IsEmpty && RealMap.GetItem(placement.ItemId)!.IsKey && placement.ItemId != vanilla);
        }

        // Optional spots (a second copy of a key) are filled after every normal spot keys left.
        var vacated = generation.Items
            .Where(x => RealMap.GetItem(Vanilla(x.Location))!.IsKey && !keyed.Contains(x.Location))
            .Select(x => (Placement: x, Optional: Location(x.Location).Optional))
            .ToArray();
        if (vacated.Any(x => x.Optional && !x.Placement.IsEmpty))
            Assert.DoesNotContain(vacated, x => !x.Optional && x.Placement.IsEmpty);

        // No item is made up: the moved items are the ones keys took the place of.
        var displaced = generation.Keys.Placements.Select(x => Vanilla(x.Location)).Where(x => !RealMap.GetItem(x)!.IsKey).Order().ToList();
        foreach (var moved in generation.Items.Where(x => !x.IsEmpty && x.ItemId != Vanilla(x.Location)))
            Assert.True(displaced.Remove(moved.ItemId), $"{moved.Location}: {moved.ItemId}");
        Assert.DoesNotContain(generation.Items, x => keyed.Contains(x.Location));
    }

    [Fact]
    public void DoorsOn_KeysOff_FailsClearly()
    {
        var ex = Assert.Throws<RandomizerUserException>(() =>
            Re0Generator.Generate(RealMap, Config("""{"doors/randomize": true, "items/randomize-keys": false}"""), 1));
        Assert.Contains("Randomize keys", ex.Message);
    }

    private static MapItemLocation Location(string location) =>
        RealMap.AllItemLocations.First(x => x.Location.GetLocationId(x.Room) == location).Location;

    private static int Vanilla(string location)
    {
        var (room, item) = RealMap.AllItemLocations.First(x => x.Location.GetLocationId(x.Room) == location);
        return item.Item ?? 0;
    }
}
