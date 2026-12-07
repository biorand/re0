using System.Text.Json.Nodes;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

public class KeyRandomizerTests
{
    private static readonly int[] SampleKeys = [40, 41, 42, 43, 44, 45, 46];

    [Fact]
    public void SampleMap_IsValid()
    {
        Assert.Empty(MapValidator.GetErrors(TestMaps.Sample));
    }

    [Fact]
    public void SampleMap_VanillaIsCompletable()
    {
        var map = TestMaps.Sample;
        var vanilla = map.AllItemLocations
            .Where(x => x.Location.Item is int id && map.GetItem(id)!.IsKey)
            .Select(x => new ItemPlacement(x.Location.GetLocationId(x.Room), x.Room.Key, x.Location.Id, x.Location.Item!.Value, 1, true));
        var (completed, log) = PlaythroughChecker.Run(map, vanilla);
        Assert.True(completed, string.Join("\n", log));
    }

    [Fact]
    public void SampleMap_1000Seeds_AllCompletable()
    {
        var map = TestMaps.Sample;
        var randomizer = new KeyRandomizer();
        for (var seed = 0; seed < 1000; seed++)
        {
            var result = randomizer.Randomize(map, new Rng(seed));

            // Every key is placed (the fuse is used once)
            Assert.Equal(SampleKeys, result.Placements.Select(x => x.ItemId).Order());
            Assert.Equal(result.Placements.Length, result.Placements.Select(x => x.Location).Distinct().Count());
            Assert.Equal(result.Placements.Length, result.RouteOrder.Length);

            AssertNoKeyCrossesSplit(map, result.Placements);

            var (completed, log) = PlaythroughChecker.Run(map, result.Placements);
            Assert.True(completed, $"Seed {seed} can not be completed:\n{string.Join("\n", log)}");
        }
    }

    [Fact]
    public void SameSeed_SamePlacements()
    {
        var map = TestMaps.Sample;
        var a = new KeyRandomizer().Randomize(map, new Rng(1234));
        var b = new KeyRandomizer().Randomize(map, new Rng(1234));
        Assert.Equal(a.Placements.ToArray(), b.Placements.ToArray());
    }

    [Fact]
    public void Seeds_ProduceDifferentPlacements()
    {
        var map = TestMaps.Sample;
        var distinct = Enumerable.Range(0, 50)
            .Select(seed => string.Join(",", new KeyRandomizer().Randomize(map, new Rng(seed)).Placements.Select(x => $"{x.Location}={x.ItemId}")))
            .Distinct()
            .Count();
        Assert.True(distinct > 10, $"Only {distinct} distinct key layouts in 50 seeds");
    }

    [Fact]
    public void SplitKeys_StayOnTheirSide()
    {
        var map = TestMaps.Sample;
        for (var seed = 0; seed < 200; seed++)
        {
            var result = new KeyRandomizer().Randomize(map, new Rng(seed));
            Assert.Equal("sewer", result.Placements.Single(x => x.ItemId == 44).Room);
            Assert.Equal("lower-lab", result.Placements.Single(x => x.ItemId == 45).Room);
        }
    }

    [Fact]
    public void Checker_RejectsKeyOnWrongSide()
    {
        // Billy's crank handle in Rebecca's half of the split
        var map = TestMaps.Sample;
        var keys = new KeyRandomizer().Randomize(map, new Rng(1)).Placements
            .Where(x => x.ItemId is not (44 or 45))
            .Append(new ItemPlacement("lower-lab/0", "lower-lab", 0, 44, 1, true))
            .Append(new ItemPlacement("lower-lab/1", "lower-lab", 1, 45, 1, true))
            .ToArray();
        var (completed, _) = PlaythroughChecker.Run(map, keys);
        Assert.False(completed);
    }

    [Fact]
    public void Unsatisfiable_NoLocationOnBillysSide()
    {
        // Without item locations in the sewer, the crank handle can only be placed where
        // Billy can not get it during the split.
        var map = TestMaps.ModifySample(root => root["rooms"]!["sewer"]!["items"] = new JsonArray());
        Assert.Empty(MapValidator.GetErrors(map));
        var ex = Assert.Throws<RandomizerUserException>(() => new KeyRandomizer().Randomize(map, new Rng(1)));
        Assert.StartsWith("Failed to find a route", ex.Message);
    }

    [Fact]
    public void Unsatisfiable_SameKeyOnBothSides()
    {
        // One reusable key needed by both characters while they are apart.
        var map = TestMaps.ModifySample(root =>
        {
            var doors = root["rooms"]!["sewer"]!["doors"]!.AsArray();
            doors[0]!["requires"] = new JsonArray("item(45)");
            doors = root["rooms"]!["pump-room"]!["doors"]!.AsArray();
            doors[0]!["requires"] = new JsonArray("item(45)");
        });
        Assert.Contains(MapValidator.GetErrors(map), x => x.Contains("needed by both characters"));
        Assert.Throws<MapException>(() => new KeyRandomizer().Randomize(map, new Rng(1)));
    }

    [Fact]
    public void Unsatisfiable_MissingCharacter()
    {
        // Billy never joins, so the heavy crate can never be moved.
        var map = TestMaps.ModifySample(root =>
        {
            root["characters"]!["billy"]!["join"] = "final-gate";
        });
        Assert.Throws<RandomizerUserException>(() => new KeyRandomizer().Randomize(map, new Rng(1)));
    }

    [Fact]
    public void CharacterRequirement_AfterNoReturnSplit_IsSatisfied()
    {
        // The route finder forgets visited nodes after a no-return edge; character(billy)
        // after the split must still be satisfiable.
        var map = TestMaps.ModifySample(root =>
        {
            root["rooms"]!["courtyard"]!["items"]!.AsArray()[1]!["requires"] = new JsonArray("character(billy)");
            root["rooms"]!["reunion-hall"]!["items"]!.AsArray()[1]!["requires"] = new JsonArray("character(rebecca)");
        });
        for (var seed = 0; seed < 100; seed++)
        {
            var result = new KeyRandomizer().Randomize(map, new Rng(seed));
            Assert.True(PlaythroughChecker.Run(map, result.Placements).Completed);
        }
    }

    [Fact]
    public void FlagSetInTwoRooms_IsNotAShortcut()
    {
        // Rebecca can also drain the water from the lab office. The flag must not
        // connect the lab office to the pump room, or the crank handle could be
        // placed behind the door it opens.
        var map = TestMaps.ModifySample(root =>
        {
            root["rooms"]!["lab-office"]!["flags"] = new JsonArray(new JsonObject { ["name"] = "water-drained" });
        });
        Assert.Empty(MapValidator.GetErrors(map));
        for (var seed = 0; seed < 200; seed++)
        {
            var result = new KeyRandomizer().Randomize(map, new Rng(seed));
            Assert.Equal("sewer", result.Placements.Single(x => x.ItemId == 44).Room);
            var (completed, log) = PlaythroughChecker.Run(map, result.Placements);
            Assert.True(completed, $"Seed {seed} can not be completed:\n{string.Join("\n", log)}");
        }
    }

    [Fact]
    public void Validator_RejectsDoorLeavingSplitWithoutRejoin()
    {
        var map = TestMaps.ModifySample(root =>
        {
            var doors = root["rooms"]!["sewer-exit"]!["doors"]!.AsArray();
            doors.Add(new JsonObject { ["target"] = "courtyard" });
        });
        var errors = MapValidator.GetErrors(map);
        Assert.Contains(errors, x => x.Contains("together(cave-in)"));
        Assert.Throws<MapException>(() => new KeyRandomizer().Randomize(map, new Rng(1)));
    }

    [Fact]
    public void Validator_RejectsCharacterRequirementForAbsentCharacter()
    {
        var map = TestMaps.ModifySample(root =>
        {
            root["rooms"]!["sewer"]!["items"]!.AsArray()[1]!["requires"] = new JsonArray("character(rebecca)");
        });
        Assert.Contains(MapValidator.GetErrors(map), x => x.Contains("character(rebecca)"));
    }

    [Fact]
    public void FixedKey_StaysAtVanillaLocation()
    {
        // The Silver Key always stays in the ticket office, and no other key is put there.
        var map = TestMaps.ModifySample(root =>
        {
            root["rooms"]!["ticket-office"]!["items"]!.AsArray()[0]!["fixed"] = true;
        });
        Assert.Empty(MapValidator.GetErrors(map));
        for (var seed = 0; seed < 200; seed++)
        {
            var result = new KeyRandomizer().Randomize(map, new Rng(seed));
            Assert.Equal(SampleKeys, result.Placements.Select(x => x.ItemId).Order());
            Assert.Equal("ticket-office/0", result.Placements.Single(x => x.ItemId == 41).Location);
            var (completed, log) = PlaythroughChecker.Run(map, result.Placements);
            Assert.True(completed, $"Seed {seed} can not be completed:\n{string.Join("\n", log)}");
        }
    }

    [Fact]
    public void FixedNonKey_IsNotUsedForKeys()
    {
        var map = TestMaps.ModifySample(root =>
        {
            root["rooms"]!["concourse"]!["items"]!.AsArray()[0]!["fixed"] = true;
        });
        for (var seed = 0; seed < 200; seed++)
        {
            var result = new KeyRandomizer().Randomize(map, new Rng(seed));
            Assert.DoesNotContain(result.Placements, x => x.Location == "concourse/0");
        }
    }

    [Fact]
    public void Validator_RejectsInvalidFixedLocations()
    {
        var map = TestMaps.ModifySample(root =>
        {
            var items = root["rooms"]!["control-room"]!["items"]!.AsArray();
            // Fixed and optional together is allowed: the vanilla item stays, the location is not routed.
            items[1]!["fixed"] = true;
            items.Add(new JsonObject { ["id"] = 2, ["fixed"] = true });
        });
        var errors = MapValidator.GetErrors(map);
        Assert.DoesNotContain(errors, x => x.Contains("control-room/1"));
        Assert.Contains(errors, x => x.Contains("control-room/2") && x.Contains("needs a vanilla item"));
    }

    [Fact]
    public void FixedOptionalKey_KeepsVanillaItemButIsNotRouted()
    {
        // A second Gold Emblem that is only there after the route needs it (like the RE0 Output
        // Reg. Coil that ch03 T2 spawns in ch05 when the cable car leaves).
        var map = TestMaps.ModifySample(root =>
        {
            root["rooms"]!["courtyard"]!["items"]!.AsArray()
                .Add(new JsonObject { ["id"] = 2, ["item"] = 46, ["fixed"] = true, ["optional"] = true });
        });
        Assert.Empty(MapValidator.GetErrors(map));
        Assert.DoesNotContain(46, MapValidator.GetFixedKeys(map));

        for (var seed = 0; seed < 100; seed++)
        {
            var keys = new KeyRandomizer().Randomize(map, new Rng(seed));
            Assert.DoesNotContain(keys.Placements, x => x.Location == "courtyard/2");
            Assert.Contains(keys.Placements, x => x.ItemId == 46);

            var generation = Re0Generator.Generate(map, TestMaps.DefaultConfig(map), seed);
            var placement = generation.Placements.Single(x => x.Location == "courtyard/2");
            Assert.Equal(46, placement.ItemId);
        }
    }

    [Fact]
    public void AllowedKeys_OnlyThoseKeysArePlaced()
    {
        var map = TestMaps.ModifySample(root =>
        {
            var items = root["rooms"]!["concourse"]!["items"]!.AsArray();
            items[0]!["allowedKeys"] = new JsonArray(40);
            items[1]!["allowedKeys"] = new JsonArray();
        });
        Assert.Empty(MapValidator.GetErrors(map));

        var brassKeyThere = false;
        for (var seed = 0; seed < 200; seed++)
        {
            var result = new KeyRandomizer().Randomize(map, new Rng(seed));
            Assert.All(result.Placements.Where(x => x.Location == "concourse/0"), x => Assert.Equal(40, x.ItemId));
            Assert.DoesNotContain(result.Placements, x => x.Location == "concourse/1");
            brassKeyThere |= result.Placements.Any(x => x.Location == "concourse/0");
            var (completed, log) = PlaythroughChecker.Run(map, result.Placements);
            Assert.True(completed, $"Seed {seed} can not be completed:\n{string.Join("\n", log)}");
        }
        Assert.True(brassKeyThere, "The allowed key was never placed at its location.");
    }

    [Fact]
    public void AllowedKeys_CheckerRejectsOtherKeys()
    {
        // The playthrough checker treats a key that is not allowed as stuck where it was found.
        var map = TestMaps.ModifySample(root =>
        {
            root["rooms"]!["ticket-office"]!["items"]!.AsArray()[0]!["allowedKeys"] = new JsonArray(40);
        });
        var vanilla = map.AllItemLocations
            .Where(x => x.Location.Item is int id && map.GetItem(id)!.IsKey)
            .Select(x => new ItemPlacement(x.Location.GetLocationId(x.Room), x.Room.Key, x.Location.Id, x.Location.Item!.Value, 1, true));
        var (completed, log) = PlaythroughChecker.Run(map, vanilla);
        Assert.False(completed);
        Assert.Contains(log, x => x.Contains("ticket-office/0") && x.Contains("can not leave"));
    }

    [Fact]
    public void Validator_RejectsInvalidAllowedKeys()
    {
        var map = TestMaps.ModifySample(root =>
        {
            var items = root["rooms"]!["concourse"]!["items"]!.AsArray();
            items[0]!["allowedKeys"] = new JsonArray(11);
            items[1]!["allowedKeys"] = new JsonArray(40);
            items[1]!["fixed"] = true;
        });
        var errors = MapValidator.GetErrors(map);
        Assert.Contains(errors, x => x.Contains("concourse/0") && x.Contains("allowed key 11 is not a key item"));
        Assert.Contains(errors, x => x.Contains("concourse/1") && x.Contains("no effect"));
    }

    [Theory]
    [InlineData(10, false)]
    [InlineData(11, true)]
    public void Validator_RejectsFixedKeyBitExhaustion(int splits, bool exhausted)
    {
        // Each split takes two side bits from bit 8. One fixed key then needs three more bits
        // (the "not fixed" bit and its own pair), which fit after 10 splits but not after 11.
        var map = TestMaps.ModifySample(root =>
        {
            root["rooms"]!["ticket-office"]!["items"]!.AsArray()[0]!["fixed"] = true;
            var all = root["splits"]!.AsObject();
            for (var i = 1; i < splits; i++)
                all[$"extra-{i}"] = all["cave-in"]!.DeepClone();
        });
        Assert.Equal(splits, map.Splits.Count);
        var errors = MapValidator.GetErrors(map);
        Assert.Equal(exhausted, errors.Any(x => x.StartsWith("Too many fixed keys", StringComparison.Ordinal)));
    }

    [Fact]
    public void EmptyMap_PlacesNothing()
    {
        var result = new KeyRandomizer().Randomize(Map.FromJson("""{ "rooms": {} }"""), new Rng(1));
        Assert.Empty(result.Placements);
    }

    private static void AssertNoKeyCrossesSplit(Map map, IEnumerable<ItemPlacement> placements)
    {
        foreach (var placement in placements)
        {
            var side = map.GetSplitSide(map.GetRoom(placement.Room)!);
            if (side is not SplitSide s)
                continue;

            var requirement = $"item({placement.ItemId})";
            var usedByPartner = map.Rooms.Values
                .Where(r => map.GetSplitSide(r) is SplitSide o && o.Split == s.Split && o.Character != s.Character)
                .SelectMany(r => r.AllEdges)
                .Any(e => e.Requires.Contains(requirement));
            Assert.False(usedByPartner, $"{placement.ItemId} at {placement.Location} is needed by the partner during the split");
        }
    }
}
