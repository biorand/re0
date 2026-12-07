using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

public class ItemRandomizerTests
{
    [Fact]
    public void FillsEveryLocationExactlyOnce()
    {
        var map = TestMaps.Sample;
        for (var seed = 0; seed < 100; seed++)
        {
            var generation = Re0Generator.Generate(map, TestMaps.DefaultConfig(map), seed);
            var all = map.AllItemLocations.Select(x => x.Location.GetLocationId(x.Room)).Order().ToArray();
            Assert.Equal(all, generation.Placements.Select(x => x.Location).Order());
            Assert.All(generation.Items, x => Assert.False(x.IsKey));
            Assert.DoesNotContain(generation.Items, x => map.GetItem(x.ItemId)?.IsKey == true);
        }
    }

    [Fact]
    public void FixedLocations_KeepVanillaItems()
    {
        // A fixed non-key keeps its vanilla item and count; a fixed key is placed by the key randomizer.
        var map = TestMaps.ModifySample(root =>
        {
            root["rooms"]!["concourse"]!["items"]!.AsArray()[0]!["fixed"] = true;
            root["rooms"]!["ticket-office"]!["items"]!.AsArray()[0]!["fixed"] = true;
        });
        for (var seed = 0; seed < 50; seed++)
        {
            var placements = Re0Generator.Generate(map, TestMaps.DefaultConfig(map), seed).Placements.ToDictionary(x => x.Location);
            Assert.Equal((11, 15, false), (placements["concourse/0"].ItemId, placements["concourse/0"].Count, placements["concourse/0"].IsKey));
            Assert.Equal((41, true), (placements["ticket-office/0"].ItemId, placements["ticket-office/0"].IsKey));
        }
    }

    [Fact]
    public void PlacesOneOfEachEnabledWeapon()
    {
        var map = TestMaps.Sample;
        var generation = Re0Generator.Generate(map, TestMaps.DefaultConfig(map), 7);
        var weapons = generation.Items.Where(x => map.GetItem(x.ItemId)?.IsWeapon == true).Select(x => x.ItemId).Order();

        // Knife and handgun are already in the starting inventories.
        Assert.Equal([3, 4, 5], weapons);
    }

    [Fact]
    public void DisabledWeapon_IsNotPlaced_AndItsAmmoIsNot()
    {
        var map = TestMaps.Sample;
        var config = TestMaps.DefaultConfig(map);
        config["items/weapon/enabled/weapon/rifle"] = false;
        for (var seed = 0; seed < 50; seed++)
        {
            var generation = Re0Generator.Generate(map, config, seed);
            Assert.DoesNotContain(generation.Items, x => x.ItemId is 5 or 14);
        }
    }

    [Fact]
    public void InventoryWeaponAmmo_IsPlaced_EvenIfWeaponDisabled()
    {
        var map = TestMaps.Sample;
        var config = TestMaps.DefaultConfig(map);
        config["items/weapon/enabled/weapon/handgun"] = false;
        config["items/distribution/ammo/handgun"] = 1.0;
        var generation = Re0Generator.Generate(map, config, 3);
        Assert.Contains(generation.Items, x => x.ItemId == 11);
    }

    [Fact]
    public void ZeroDistribution_IsNotPlaced()
    {
        var map = TestMaps.Sample;
        var config = TestMaps.DefaultConfig(map);
        config["items/distribution/ink"] = 0.0;
        config["items/distribution/health/green"] = 0.0;
        for (var seed = 0; seed < 50; seed++)
        {
            var generation = Re0Generator.Generate(map, config, seed);
            Assert.DoesNotContain(generation.Items, x => x.ItemId is 30 or 21);
        }
    }

    [Fact]
    public void Stacks_RespectConfig()
    {
        var map = TestMaps.Sample;
        var config = TestMaps.DefaultConfig(map);
        config["items/stack/min/ammo/handgun"] = 10;
        config["items/stack/max/ammo/handgun"] = 12;
        config["items/weapon/initial/min/weapon/shotgun"] = 3;
        config["items/weapon/initial/max/weapon/shotgun"] = 4;
        for (var seed = 0; seed < 50; seed++)
        {
            var generation = Re0Generator.Generate(map, config, seed);
            Assert.All(generation.Items.Where(x => x.ItemId == 11), x => Assert.InRange(x.Count, 10, 12));
            Assert.All(generation.Items.Where(x => x.ItemId == 3), x => Assert.InRange(x.Count, 3, 4));
            Assert.All(generation.Items.Where(x => x.ItemId is 21 or 22 or 23), x => Assert.Equal(1, x.Count));
        }
    }

    [Fact]
    public void Stacks_MinAboveMax_DoesNotThrow()
    {
        var map = TestMaps.Sample;
        var config = TestMaps.DefaultConfig(map);
        config["items/stack/min/ammo/handgun"] = 100;
        config["items/stack/max/ammo/handgun"] = 5;
        config["items/weapon/initial/min/weapon/shotgun"] = 6;
        config["items/weapon/initial/max/weapon/shotgun"] = 2;
        for (var seed = 0; seed < 20; seed++)
        {
            var generation = Re0Generator.Generate(map, config, seed);
            Assert.All(generation.Items.Where(x => x.ItemId == 11), x => Assert.InRange(x.Count, 1, 60));
            Assert.All(generation.Items.Where(x => x.ItemId == 3), x => Assert.Equal(6, x.Count));
        }
    }

    [Fact]
    public void Generation_IsDeterministic()
    {
        var map = TestMaps.Sample;
        var a = Re0Generator.Generate(map, TestMaps.DefaultConfig(map), 99);
        var b = Re0Generator.Generate(map, TestMaps.DefaultConfig(map), 99);
        Assert.Equal(a.Placements.ToArray(), b.Placements.ToArray());
        Assert.Equal(a.SpoilerLog, b.SpoilerLog);
    }

    [Fact]
    public void SpoilerLog_ListsKeysAndItems()
    {
        var map = TestMaps.Sample;
        var generation = Re0Generator.Generate(map, TestMaps.DefaultConfig(map), 5);
        Assert.Contains("Key Items (route order)", generation.SpoilerLog);
        Assert.Contains("Crank Handle at sewer (Sewer)/", generation.SpoilerLog);
        Assert.Contains("[billy only, split cave-in]", generation.SpoilerLog);
        foreach (var room in map.Rooms.Values.Where(x => x.Items.Length != 0))
            Assert.Contains(room.Label, generation.SpoilerLog);
    }

    [Fact]
    public void ConfigDefinition_HasItemOptions()
    {
        var map = TestMaps.Sample;
        var config = TestMaps.DefaultConfig(map);
        Assert.Equal(true, config["items/weapon/enabled/weapon/shotgun"]);
        Assert.Equal(0, config["items/weapon/initial/min/weapon/shotgun"]);
        Assert.Equal(7, config["items/weapon/initial/max/weapon/shotgun"]);
        Assert.Equal(1, config["items/stack/min/ammo/handgun"]);
        Assert.Equal(15, config["items/stack/max/ammo/handgun"]);
        Assert.Equal(5, config["items/stack/max/ink"]);
        Assert.Equal(0.5, config["items/distribution/health/green"]);
        Assert.Equal(0.2, config["items/distribution/ink"]);
        Assert.False(config.TryGetValue("items/distribution/key/reusable", out _));
    }

    [Fact]
    public void ConfigDefinition_EmptyMap_HasNoItemsPage()
    {
        var definition = Re0ConfigurationDefinition.Create(Map.FromJson("""{ "rooms": {} }"""));
        Assert.DoesNotContain(definition.Pages, x => x.Label == "Items");
    }
}
