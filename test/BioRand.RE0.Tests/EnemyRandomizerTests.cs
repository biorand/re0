using System.Collections.Immutable;
using System.Numerics;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;
using IntelOrca.Biohazard.Mt.Arrange;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

public class EnemyRandomizerTests
{
    private static readonly Map RealMap = Map.LoadEmbedded();
    private static readonly EnemyTable Vanilla = EnemyTable.LoadEmbedded();

    // Constraints restated from the Enemy IDs wiki page, independently of EnemyTypes.
    private static readonly byte[] Zombies = [0x10, 0x11, 0x12, 0x15, 0x16, 0x17, 0x19, 0x1A, 0x50, 0x51, 0x5A, 0x5B, 0x6A, 0x6B];
    private static readonly byte[] Bosses = [0x31, 0x37, 0x38, 0x3A, 0x3C, 0x46, 0x47];
    private static readonly byte[] NeverChanged = [.. Bosses, 0x14, 0x2B, 0x30, 0x34, 0x35, 0x40, 0x43];
    private static readonly byte[] CrossFamilySources = [.. Zombies, 0x2A, 0x2C, 0x2F, 0x39];
    // No Lurker (0x30): every water room keeps a vanilla Lurker, and a second one ends up on top of it.
    private static readonly byte[] PlacedTypes = [.. Zombies, 0x2A, 0x2C, 0x2F, 0x39];
    private static readonly byte[] WideTypes = [0x2C, 0x2F];
    private static readonly string[] NarrowRooms = ["sh0c", "sh16", "sh17", "dm03", "dm0b", "ch0c", "pl0e"];
    private static readonly string[] TightClearanceRooms = ["ch09", "dm01", "pl02", "pl03", "pl05", "sh05"];
    private static readonly Dictionary<string, byte[]> ScriptTypes = new()
    {
        ["tr07"] = [0x14],
        ["tr09"] = [0x2A],
        ["sh04"] = [0x43],
        ["sh05"] = [0x43],
        ["sh13"] = [0x2B],
        ["sh16"] = [0x43],
        ["sh17"] = [0x43],
        ["sh1b"] = [0x43],
        ["dm08"] = [0x2C, 0x2D, 0x2E],
        ["dm0a"] = [0x2F],
        ["ch01"] = [0x3C],
        ["ch0b"] = [0x43],
        ["pl04"] = [0x43],
        ["pl13"] = [0x38],
        ["pl14"] = [0x2C],
        ["pl17"] = [0x46],
    };

    [Fact]
    public void EmbeddedTable_MatchesWikiCounts()
    {
        Assert.Equal(345, Vanilla.Records.Length);
        Assert.Equal(76, Vanilla.Rooms.Count());
        Assert.Equal(32, Vanilla.Records.Select(x => x.Type).Distinct().Count());
        Assert.All(Vanilla.Records, x => Assert.NotNull(ArrangeEnemyInfo.Find(x.Type)));
        Assert.All(Vanilla.Records, x => Assert.NotNull(x.Clearance));
    }

    [Fact]
    public void RoomIds_RoundTrip()
    {
        for (var i = 0; i < RoomIds.GameplayRoomCount; i++)
            Assert.Equal(i, RoomIds.GetIndex(RoomIds.GetCode(i)));
        Assert.Equal("tr07", RoomIds.GetCode(7));
        Assert.Equal("pl21", RoomIds.GetCode(174));
    }

    [Fact]
    public void SameSeed_SameEdits()
    {
        var options = AllOn();
        var a = Randomize(options, 1234);
        var b = Randomize(options, 1234);
        Assert.NotEmpty(a);
        Assert.Equal(a.ToArray(), b.ToArray());
        Assert.NotEqual(a.ToArray(), Randomize(options, 1235).ToArray());
    }

    [Fact]
    public void ThroughGenerator_IsDeterministic()
    {
        var config = TestMaps.DefaultConfig(RealMap);
        var a = Re0Generator.Generate(RealMap, config, 77);
        var b = Re0Generator.Generate(RealMap, config, 77);
        Assert.Equal(a.Enemies.ToArray(), b.Enemies.ToArray());
        Assert.Equal(a.SpoilerLog, b.SpoilerLog);
    }

    [Fact]
    public void EnemyOptions_DoNotChangeKeysOrItems()
    {
        var config = TestMaps.DefaultConfig(RealMap);
        var other = TestMaps.DefaultConfig(RealMap);
        other[EnemyRandomizerOptions.DifficultyKey] = nameof(EnemyDifficulty.Hard);
        other[EnemyRandomizerOptions.RoomsKey] = 0.5;
        for (var seed = 0; seed < 20; seed++)
        {
            var a = Re0Generator.Generate(RealMap, config, seed);
            var b = Re0Generator.Generate(RealMap, other, seed);
            Assert.NotEqual(a.Enemies.ToArray(), b.Enemies.ToArray());
            Assert.Equal(a.Keys.Placements.ToArray(), b.Keys.Placements.ToArray());
            Assert.Equal(a.Placements.ToArray(), b.Placements.ToArray());
        }
    }

    [Fact]
    public void Apply_WrongVanillaStateOrParam_Throws()
    {
        var record = Vanilla.Records.First(x => x.Type == 0x10);
        var builder = CreateSyntheticTable();
        var wrongState = new EnemyEdit(record.Room, record.EntryIndex, record.Type, 0x11, (byte)(record.State ^ 1), record.State, record.Param, record.Param);
        Assert.Throws<InvalidOperationException>(() => builder.Apply([wrongState]));
        var wrongParam = new EnemyEdit(record.Room, record.EntryIndex, record.Type, 0x11, record.State, record.State, (ushort)(record.Param + 1), record.Param);
        Assert.Throws<InvalidOperationException>(() => builder.Apply([wrongParam]));

        // Applying the same edit twice fails too.
        var edit = new EnemyEdit(record.Room, record.EntryIndex, record.Type, 0x11, record.State, record.State, record.Param, record.Param);
        builder.Apply([edit]);
        Assert.Throws<InvalidOperationException>(() => builder.Apply([edit]));
    }

    [Fact]
    public void BossesAndScriptedEnemies_Untouched()
    {
        var bossRooms = Vanilla.Records.Where(x => Bosses.Contains(x.Type)).Select(x => x.Room).ToHashSet();
        var saveRooms = RealMap.Rooms.Values.Where(x => x.HasTag(MapTags.Save)).Select(x => x.GameId).ToHashSet();
        Assert.Equal(["bt02", "ch01", "pl13", "pl17", "pl18", "sh1d", "tr0b"], bossRooms.Order());

        foreach (var options in new[] { AllOn(), DefaultOptions(), NoWeights() })
        {
            for (var seed = 0; seed < 200; seed++)
            {
                foreach (var edit in Randomize(options, seed))
                {
                    var record = GetRecord(edit);
                    Assert.DoesNotContain(record.Type, NeverChanged);
                    Assert.DoesNotContain(edit.Room, bossRooms);
                    Assert.DoesNotContain(edit.Room, saveRooms);
                    if (ScriptTypes.TryGetValue(edit.Room, out var types))
                    {
                        Assert.DoesNotContain(record.Type, types);
                        Assert.DoesNotContain(edit.NewType, types);
                    }
                }
            }
        }
    }

    [Fact]
    public void OnlyCompatibleTypes()
    {
        var seenTypes = new HashSet<byte>();
        for (var seed = 0; seed < 300; seed++)
        {
            var edits = Randomize(AllOn(), seed);
            AssertSafeEdits(edits);
            seenTypes.UnionWith(edits.Select(x => x.NewType));
        }
        // Every placeable family turns up somewhere.
        Assert.Contains(seenTypes, x => x == 0x2A);
        Assert.Contains(seenTypes, x => x == 0x2C);
        Assert.Contains(seenTypes, x => x == 0x2F);
        Assert.Contains(seenTypes, x => x == 0x39);
        Assert.DoesNotContain(seenTypes, x => x == 0x30);
    }

    /// <summary>
    /// Families always mix (#100): the default config swaps families in every seed, and the safety
    /// rules (#70 script-coupled enemies, #84 Lurkers and tr07, #88 tight clearance) hold over 1000 seeds.
    /// </summary>
    [Fact]
    public void Default_SwapsAcrossFamilies_1000Seeds_Safe()
    {
        var config = TestMaps.DefaultConfig(RealMap);
        var newFamilies = new HashSet<string>();
        for (var seed = 0; seed < 1000; seed++)
        {
            var edits = new EnemyRandomizer().Randomize(Vanilla, RealMap, config, new Rng(seed));
            Assert.Contains(edits, x => !IsSameFamily(x.OldType, x.NewType));
            AssertSafeEdits(edits);
            newFamilies.UnionWith(edits.Select(x => Family(x.NewType)));
        }
        Assert.Equal(["0x2A", "0x2C", "0x2F", "0x39", "zombie"], newFamilies.Order());
    }

    [Fact]
    public void Default_KeepsZombieVariantSwaps()
    {
        // Zombie is one of the families, so zombie rooms still swap between zombie models and keep state.
        var config = TestMaps.DefaultConfig(RealMap);
        for (var seed = 0; seed < 20; seed++)
        {
            var edits = new EnemyRandomizer().Randomize(Vanilla, RealMap, config, new Rng(seed));
            var zombieSwaps = edits.Where(x => Zombies.Contains(x.OldType) && Zombies.Contains(x.NewType)).ToArray();
            Assert.NotEmpty(zombieSwaps);
            Assert.All(zombieSwaps, x =>
            {
                Assert.Equal(x.OldState, x.NewState);
                Assert.Equal(x.OldParam, x.NewParam);
            });
        }
    }

    [Fact]
    public void NoWeights_OnlyVariantSwaps()
    {
        // With every distribution slider at 0 no family is assigned, and records only change model
        // within their own family.
        for (var seed = 0; seed < 100; seed++)
        {
            var edits = Randomize(NoWeights(), seed);
            Assert.NotEmpty(edits);
            Assert.All(edits, x =>
            {
                Assert.Contains(x.OldType, Zombies);
                Assert.Contains(x.NewType, Zombies);
                Assert.Equal(x.OldState, x.NewState);
                Assert.Equal(x.OldParam, x.NewParam);
            });
        }
    }

    [Theory]
    [InlineData("true")]
    [InlineData("false")]
    public void LegacyCrossFamilyKey_Ignored(string value)
    {
        // Profiles saved before #100 may still set enemies/cross-family; the key is gone and ignored.
        Assert.False(TestMaps.DefaultConfig(RealMap).TryGetValue("enemies/cross-family", out _));
        var randomizer = new Re0Randomizer();
        var expected = randomizer.Generate(new RandomizerInput { Seed = 14137 });
        var legacy = randomizer.Generate(new RandomizerInput
        {
            Seed = 14137,
            Configuration = RandomizerConfiguration.FromJson($$"""{"enemies/cross-family": {{value}}}"""),
        });
        Assert.Equal(expected.Enemies.ToArray(), legacy.Enemies.ToArray());
        Assert.Contains(legacy.Enemies, x => !IsSameFamily(x.OldType, x.NewType));
    }

    [Fact]
    public void RoomFraction_Zero_NoEdits()
    {
        var options = new EnemyRandomizerOptions { RoomFraction = 0, Difficulty = EnemyDifficulty.Hard };
        Assert.Empty(Randomize(options, 5));
    }

    [Fact]
    public void RoomFraction_Half_RandomizesFewerRooms()
    {
        var all = Randomize(AllOn(), 5).Select(x => x.Room).Distinct().Count();
        var half = Randomize(AllOn(), 5, roomFraction: 0.5).Select(x => x.Room).Distinct().Count();
        Assert.InRange(half, 1, all - 1);
    }

    [Fact]
    public void Distribution_OnlyWeightedFamilies()
    {
        var weights = EnemyTypes.PlaceableFamilies.ToImmutableDictionary(x => x.Key, x => x == EnemyTypes.Eliminator ? 1.0 : 0.0);
        var options = new EnemyRandomizerOptions { Weights = weights };
        var edits = Randomize(options, 9);
        Assert.Contains(edits, x => x.NewType == 0x39);
        Assert.All(edits.Where(x => !IsSameFamily(x.OldType, x.NewType)), x => Assert.Equal(0x39, x.NewType));
    }

    [Theory]
    [InlineData(EnemyDifficulty.Easy, new[] { 3, 1 })]
    [InlineData(EnemyDifficulty.Hard, new[] { 0, 2 })]
    public void Difficulty_PicksZombieTiers(EnemyDifficulty difficulty, int[] tiers)
    {
        var options = new EnemyRandomizerOptions { Difficulty = difficulty };
        var edits = Randomize(options, 3);
        var zombies = edits.Where(x => Zombies.Contains(x.NewType)).ToArray();
        Assert.NotEmpty(zombies);
        Assert.All(zombies, x => Assert.Contains(x.NewParam, tiers.Select(t => (ushort)t)));
        Assert.All(edits.Where(x => !Zombies.Contains(x.NewType)), x => Assert.Equal(0, x.NewParam));
    }

    [Fact]
    public void Edits_KeepRecordCountAndOtherBytes()
    {
        var builder = CreateSyntheticTable();
        var before = builder.ToArrangeFile();
        var edits = Randomize(AllOn(), 42);
        builder.Apply(edits);
        var after = new ArrangeFile(builder.ToArrangeFile().Data.ToArray());

        Assert.Equal(before.Data.Length, after.Data.Length);
        Assert.Equal(before.Rooms.Select(x => (x.RoomId, x.Entries.Count)), after.Rooms.Select(x => (x.RoomId, x.Entries.Count)));
        AssertOnlyEditedBytesChanged(before, after, edits);
    }

    [Fact]
    public void Apply_WrongVanillaType_Throws()
    {
        var builder = CreateSyntheticTable();
        var record = Vanilla.Records.First(x => x.Type == 0x10);
        var edit = new EnemyEdit(record.Room, record.EntryIndex, 0x11, 0x12, 0, 0, 0, 0);
        Assert.Throws<InvalidOperationException>(() => builder.Apply([edit]));
    }

    [Fact]
    public void SpoilerLog_ListsEnemyEdits()
    {
        var generation = Re0Generator.Generate(RealMap, TestMaps.DefaultConfig(RealMap), 4321);
        var log = generation.SpoilerLog;
        var section = log[log.IndexOf("Enemies", StringComparison.Ordinal)..];
        Assert.NotEmpty(generation.Enemies);
        foreach (var edit in generation.Enemies)
        {
            Assert.Contains(edit.Room, section);
            Assert.Contains($"{edit.EntryIndex}: {EnemyTypes.GetName(edit.OldType)} -> {EnemyTypes.GetName(edit.NewType)}", section);
        }
    }

    [Fact]
    public void ConfigurationDefinition_HasEnemyOptions()
    {
        var config = TestMaps.DefaultConfig(RealMap);
        Assert.Equal(1.0, config.GetValueOrDefault(EnemyRandomizerOptions.RoomsKey, 0.0));
        Assert.Equal("Vanilla", config.GetValueOrDefault(EnemyRandomizerOptions.DifficultyKey, ""));
        foreach (var family in EnemyTypes.PlaceableFamilies.Where(x => x != EnemyTypes.Lurker))
            Assert.Equal(family.DefaultWeight, config.GetValueOrDefault(EnemyRandomizerOptions.DistributionKeyPrefix + family.Key, -1.0));

        // The Lurker family is never placed (#80), so it has no slider.
        Assert.False(config.TryGetValue(EnemyRandomizerOptions.DistributionKeyPrefix + EnemyTypes.Lurker.Key, out _));
    }

    [Fact]
    public void Generate_ExposesEnemyEdits()
    {
        var generation = new Re0Randomizer().Generate(new RandomizerInput { Seed = 8 });
        Assert.NotEmpty(generation.Enemies);
    }

    [Fact]
    public void PlaceableFamilies_MatchArrangeEnemyInfo()
    {
        foreach (var family in EnemyTypes.PlaceableFamilies)
        {
            Assert.NotEmpty(family.Types);
            var infos = family.Types.Select(ArrangeEnemyInfo.Get).ToArray();
            Assert.All(infos, x =>
            {
                Assert.True(x.IsRandomizable);
                Assert.Equal(family.SeFamily, x.SeFamily);
                Assert.Equal(0, (int)(x.Traits & ArrangeEnemyTraits.ScriptedInVanillaRoom));
            });
            Assert.Equal(infos.Any(x => (x.Traits & ArrangeEnemyTraits.WideFootprint) != 0), family.Wide);
            Assert.Equal(infos.Any(x => (x.Traits & ArrangeEnemyTraits.WaterBound) != 0), family.WaterOnly);
            Assert.Equal(infos[0].Pool, family.Pool);
            Assert.Equal(infos[0].PoolCapacity, family.PoolCapacity);
        }

        var zombieTierCount = ArrangeEnemyInfo.Get(ArrangeEntityType.ZombieConductor).HpTierCount;
        Assert.Equal(zombieTierCount, EnemyTypes.ZombieHpTiers.Length);
        Assert.All(EnemyTypes.ZombieHpTiers, tier => Assert.InRange(tier, 0, zombieTierCount - 1));

        foreach (var info in ArrangeEnemyInfo.Placeable)
            Assert.Equal(info.Name, EnemyTypes.GetName(info.EntityType));
    }

    [Fact]
    public void ApplyTo_PreservesStateForSameFamily_ResetsAndClampsCrossFamily()
    {
        var zombieEntry = ArrangeBuilderEntry.CreateEnemy(
            ArrangeEntityType.ZombieConductor,
            new Vector3(100, 0, 200),
            Vector3.Zero,
            enemyFlag: 3,
            actFlag: 7,
            displayFlag: 0,
            enemyState: 0x86,
            enemyParam: 3);

        var sameFamilyEdit = new EnemyEdit("tr06", 0, ArrangeEntityType.ZombieConductor, ArrangeEntityType.ZombieVestOneStrap, 0x86, 0x86, 3, 3);
        sameFamilyEdit.ApplyTo(zombieEntry);
        Assert.Equal(ArrangeEntityType.ZombieVestOneStrap, zombieEntry.EntityType);
        Assert.Equal(0x86, zombieEntry.EnemyState);
        Assert.Equal(3, zombieEntry.EnemyParam);
        Assert.Equal(3, zombieEntry.EnemyFlag);
        Assert.Equal(7, zombieEntry.ActFlag);
        Assert.Equal(new Vector3(100, 0, 200), zombieEntry.Position);

        var crossFamilyEdit = new EnemyEdit("tr06", 0, ArrangeEntityType.ZombieVestOneStrap, ArrangeEntityType.Cerberus, 0x86, 0x00, 3, 0);
        crossFamilyEdit.ApplyTo(zombieEntry);
        Assert.Equal(ArrangeEntityType.Cerberus, zombieEntry.EntityType);
        Assert.Equal(0x00, zombieEntry.EnemyState);
        Assert.Equal(0, zombieEntry.EnemyParam);
        Assert.Equal(3, zombieEntry.EnemyFlag);
        Assert.Equal(7, zombieEntry.ActFlag);
        Assert.Equal(new Vector3(100, 0, 200), zombieEntry.Position);

        // Double application still throws.
        Assert.Throws<InvalidOperationException>(() => crossFamilyEdit.ApplyTo(zombieEntry));

        // Eliminator has 4 tiers in ArrangeEnemyInfo, but campaign edits clamp/write tier 0.
        var zombieToEliminator = ArrangeBuilderEntry.CreateEnemy(
            ArrangeEntityType.ZombiePassengerSuit,
            Vector3.Zero,
            Vector3.Zero,
            enemyState: 0x81,
            enemyParam: 2);
        new EnemyEdit("tr06", 1, ArrangeEntityType.ZombiePassengerSuit, ArrangeEntityType.Eliminator, 0x81, 0x00, 2, 0)
            .ApplyTo(zombieToEliminator);
        Assert.Equal(ArrangeEntityType.Eliminator, zombieToEliminator.EntityType);
        Assert.Equal(0x00, zombieToEliminator.EnemyState);
        Assert.Equal(0, zombieToEliminator.EnemyParam);
    }

    [Fact]
    public void ApplyTo_RejectsNonPlaceableEnemyType()
    {
        var entry = ArrangeBuilderEntry.CreateEnemy(ArrangeEntityType.ZombieConductor, Vector3.Zero, Vector3.Zero);
        var invalidEdit = new EnemyEdit("tr06", 0, ArrangeEntityType.ZombieConductor, ArrangeEntityType.CenturionHelper, 0, 0, 0, 0);
        Assert.Throws<ArgumentException>(() => invalidEdit.ApplyTo(entry));
    }

    [Fact]
    public void CanHost_EnforcesPoolCapacity()
    {
        Assert.True(EnemyTypes.CanHost("sh01", EnemyTypes.Cerberus, ArrangeEnemyInfo.EnemyPoolCapacity));
        Assert.False(EnemyTypes.CanHost("sh01", EnemyTypes.Cerberus, ArrangeEnemyInfo.EnemyPoolCapacity + 1));
        Assert.True(EnemyTypes.CanHost("sh01", EnemyTypes.Hunter, ArrangeEnemyInfo.EnemyPoolCapacity + 1));
        Assert.True(EnemyTypes.CanHost("sh01", EnemyTypes.Eliminator, ArrangeEnemyInfo.EnemyPoolCapacity + 1));

        var overflowTable = new EnemyTable(Enumerable.Range(0, ArrangeEnemyInfo.EnemyPoolCapacity + 1)
            .Select(i => new EnemyRecord("sh01", i, ArrangeEntityType.ZombieConductor, 0, 0, 0, 0, 0, Vector3.Zero)));
        var cerberusOnly = new EnemyRandomizerOptions
        {
            Weights = EnemyTypes.PlaceableFamilies.ToImmutableDictionary(x => x.Key, x => x == EnemyTypes.Cerberus ? 1.0 : 0.0),
        };
        var cerberusEdits = new EnemyRandomizer().Randomize(overflowTable, RealMap, cerberusOnly, new Rng(1));
        Assert.DoesNotContain(cerberusEdits, x => x.NewType == ArrangeEntityType.Cerberus);

        var hunterOnly = new EnemyRandomizerOptions
        {
            Weights = EnemyTypes.PlaceableFamilies.ToImmutableDictionary(x => x.Key, x => x == EnemyTypes.Hunter ? 1.0 : 0.0),
        };
        var hunterEdits = new EnemyRandomizer().Randomize(overflowTable, RealMap, hunterOnly, new Rng(1));
        Assert.Equal(ArrangeEnemyInfo.EnemyPoolCapacity + 1, hunterEdits.Count(x => x.NewType == ArrangeEntityType.Hunter));
    }

    [Theory]
    [InlineData("lurker")]
    [InlineData("eliminator")]
    [InlineData("cerberus")]
    public void CrossFamily_NoSecondLurker_Tr07StaysZombie(string only)
    {
        // Found in game (#60): a Lurker swapped into pl0a/pl0f lands on the room's kept Lurker and both
        // are pushed out of the water; Eliminators in tr07 next to Edward left the zombie sound bank unloaded.
        var options = new EnemyRandomizerOptions
        {
            Weights = EnemyTypes.PlaceableFamilies.ToImmutableDictionary(x => x.Key, x => x.Key == only ? 1.0 : 0.0),
        };
        for (var seed = 0; seed < 50; seed++)
        {
            var edits = Randomize(options, seed);
            Assert.DoesNotContain(edits, x => x.NewType == ArrangeEntityType.Lurker);
            Assert.All(edits.Where(x => x.Room == "tr07"), x => Assert.Contains(x.NewType, Zombies));
        }
    }

    [Fact]
    public void CrossFamily_TightClearanceSpots_ExcludeWideAllowNarrow()
    {
        // Wide families stay out of tight furniture/wall spots like pl05/0 and pl05/1 (#82),
        // while narrow families still swap them and open state-0x80 spots like ch00 stay wide-eligible.
        foreach (var wideFamily in new[] { EnemyTypes.Hunter, EnemyTypes.PlagueCrawler })
        {
            var wideOnly = SingleFamily(wideFamily);
            var sawCh00Wide = false;
            for (var seed = 0; seed < 50; seed++)
            {
                var edits = Randomize(wideOnly, seed);
                Assert.DoesNotContain(edits, e => TightClearanceRooms.Contains(e.Room) && WideTypes.Contains(e.NewType));
                if (edits.Any(e => e.Room == "ch00" && WideTypes.Contains(e.NewType)))
                    sawCh00Wide = true;
            }
            Assert.True(sawCh00Wide, $"Expected {wideFamily.Key} to remain eligible for ch00 (state 0x81, open courtyard).");
        }

        foreach (var narrowFamily in new[] { EnemyTypes.Cerberus, EnemyTypes.Eliminator })
        {
            var narrowOnly = SingleFamily(narrowFamily);
            var edits = Randomize(narrowOnly, 0);
            Assert.Contains(edits, e => e.Room == "pl05" && e.EntryIndex == 0 && narrowFamily.Types.Contains(e.NewType));
            Assert.Contains(edits, e => e.Room == "pl05" && e.EntryIndex == 1 && narrowFamily.Types.Contains(e.NewType));
            foreach (var room in TightClearanceRooms)
                Assert.Contains(edits, e => e.Room == room && narrowFamily.Types.Contains(e.NewType));
        }

        // Regression check for the exact #82 reproduction seeds (71001 and 71003).
        var defaultConfig = TestMaps.DefaultConfig(RealMap);
        var noZombieCrossFamily = new EnemyRandomizerOptions
        {
            Weights = EnemyTypes.PlaceableFamilies.ToImmutableDictionary(x => x.Key, x => x == EnemyTypes.Zombie ? 0.0 : 1.0),
        };
        foreach (var seed in new[] { 71001, 71003 })
        {
            var defaultEdits = new EnemyRandomizer().Randomize(Vanilla, RealMap, defaultConfig, new Rng(seed));
            Assert.DoesNotContain(defaultEdits, e => e.Room == "pl05" && WideTypes.Contains(e.NewType));

            var noZombieEdits = Randomize(noZombieCrossFamily, seed);
            Assert.DoesNotContain(noZombieEdits, e => e.Room == "pl05" && WideTypes.Contains(e.NewType));
        }
    }

    [Fact]
    public void CanHostRoom_EnforcesPerRecordWideClearance()
    {
        var tightAndOpen = new EnemyTable([
            new EnemyRecord("sh01", 0, ArrangeEntityType.ZombieConductor, 0, 0, 0, 0, 0, Vector3.Zero, 40f),
            new EnemyRecord("sh01", 1, ArrangeEntityType.ZombieConductor, 0, 0, 0, 0, 0, Vector3.Zero, 90f),
        ]);
        foreach (var wideFamily in new[] { EnemyTypes.Hunter, EnemyTypes.PlagueCrawler })
        {
            var edits = new EnemyRandomizer().Randomize(tightAndOpen, RealMap, SingleFamily(wideFamily), new Rng(1));
            Assert.DoesNotContain(edits, e => WideTypes.Contains(e.NewType));
        }
        foreach (var narrowFamily in new[] { EnemyTypes.Cerberus, EnemyTypes.Eliminator })
        {
            var edits = new EnemyRandomizer().Randomize(tightAndOpen, RealMap, SingleFamily(narrowFamily), new Rng(1));
            Assert.Equal(2, edits.Count(e => narrowFamily.Types.Contains(e.NewType)));
        }

        var boundaryAndUnmeasured = new EnemyTable([
            new EnemyRecord("sh01", 0, ArrangeEntityType.ZombieConductor, 0, 0, 0, 0, 0, Vector3.Zero, EnemyTypes.WideClearance),
            new EnemyRecord("sh01", 1, ArrangeEntityType.ZombieConductor, 0, 0, 0, 0, 0, Vector3.Zero, null),
        ]);
        foreach (var wideFamily in new[] { EnemyTypes.Hunter, EnemyTypes.PlagueCrawler })
        {
            var edits = new EnemyRandomizer().Randomize(boundaryAndUnmeasured, RealMap, SingleFamily(wideFamily), new Rng(1));
            Assert.Equal(2, edits.Count(e => wideFamily.Types.Contains(e.NewType)));
        }
    }

    [Fact]
    public void ScriptCoupledRooms_Dm0aAndPl14StayFixed_Tr07StillHostsZombies()
    {
        // tr07 has cond=25 on 0x14 (Edward), which must not forbid EnemyTypes.Zombie (which excludes 0x14).
        Assert.True(EnemyTypes.CanHost("tr07", EnemyTypes.Zombie));
        Assert.False(EnemyTypes.CanHost("dm0a", EnemyTypes.Hunter));
        Assert.False(EnemyTypes.CanHost("pl14", EnemyTypes.PlagueCrawler));
        Assert.False(EnemyTypes.CanHost("tr09", EnemyTypes.Cerberus));
        Assert.False(EnemyTypes.CanHost("dm08", EnemyTypes.PlagueCrawler));

        var dm0aRecords = Vanilla.Records.Where(r => r.Room == "dm0a").ToArray();
        Assert.Equal(2, dm0aRecords.Length);
        Assert.All(dm0aRecords, r =>
        {
            Assert.Equal(ArrangeEntityType.Hunter, r.Type);
            Assert.True(EnemyTypes.IsFixed(r));
            Assert.False(EnemyTypes.CanReplace(r));
        });

        var pl14Records = Vanilla.Records.Where(r => r.Room == "pl14").ToArray();
        Assert.Equal(2, pl14Records.Length);
        Assert.All(pl14Records, r =>
        {
            Assert.Equal(ArrangeEntityType.PlagueCrawler, r.Type);
            Assert.True(EnemyTypes.IsFixed(r));
            Assert.False(EnemyTypes.CanReplace(r));
        });

        var tr07Records = Vanilla.Records.Where(r => r.Room == "tr07").ToArray();
        var tr07Edward = tr07Records.Where(r => r.Type == ArrangeEntityType.ZombieEdward).ToArray();
        var tr07OtherZombies = tr07Records.Where(r => r.Type != ArrangeEntityType.ZombieEdward).ToArray();
        Assert.Single(tr07Edward);
        Assert.NotEmpty(tr07OtherZombies);
        Assert.True(EnemyTypes.IsFixed(tr07Edward[0]));
        Assert.All(tr07OtherZombies, r => Assert.False(EnemyTypes.IsFixed(r)));

        var defaultConfig = TestMaps.DefaultConfig(RealMap);
        var allOn = AllOn();

        for (var seed = 0; seed < 200; seed++)
        {
            foreach (var edits in new[]
            {
                new EnemyRandomizer().Randomize(Vanilla, RealMap, defaultConfig, new Rng(seed)),
                Randomize(allOn, seed),
            })
            {
                Assert.DoesNotContain(edits, e => e.Room == "dm0a" && (e.OldType == ArrangeEntityType.Hunter || e.NewType == ArrangeEntityType.Hunter));
                Assert.DoesNotContain(edits, e => e.Room == "pl14" && (e.OldType == ArrangeEntityType.PlagueCrawler || e.NewType == ArrangeEntityType.PlagueCrawler));
            }
        }

        // tr07 non-Edward zombies remain swappable with Zombie as the sole weighted family.
        var zombieOnly = new EnemyRandomizerOptions
        {
            Weights = EnemyTypes.PlaceableFamilies.ToImmutableDictionary(x => x.Key, x => x == EnemyTypes.Zombie ? 1.0 : 0.0),
        };
        var tr07ZombieEdits = Randomize(zombieOnly, 0);
        Assert.Contains(tr07ZombieEdits, e => e.Room == "tr07" && e.OldType != ArrangeEntityType.ZombieEdward && Zombies.Contains(e.NewType));
        Assert.DoesNotContain(tr07ZombieEdits, e => e.Room == "tr07" && e.OldType == ArrangeEntityType.ZombieEdward);
    }

    internal static void AssertOnlyEditedBytesChanged(ArrangeFile before, ArrangeFile after, IEnumerable<EnemyEdit> edits)
    {
        var byRecord = edits.ToDictionary(x => (x.RoomId, x.EntryIndex));
        for (var r = 0; r < before.Rooms.Count; r++)
        {
            var roomBefore = before.Rooms[r];
            var roomAfter = after.Rooms[r];
            for (var i = 0; i < roomBefore.Entries.Count; i++)
            {
                var entryBefore = roomBefore.Entries[i];
                var entryAfter = roomAfter.Entries[i];
                var a = entryBefore.Data.ToArray();
                var b = entryAfter.Data.ToArray();
                if (byRecord.TryGetValue((roomBefore.RoomId, i), out var edit))
                {
                    Assert.Equal(edit.OldType, entryBefore.EntityType);
                    Assert.Equal(edit.NewType, entryAfter.EntityType);
                    Assert.Equal(edit.NewState, entryAfter.EnemyState);
                    Assert.Equal(edit.NewParam, entryAfter.EnemyParam);

                    var expected = new ArrangeBuilderEntry(entryBefore);
                    expected.SetEnemyType(edit.NewType, preserveState: ArrangeEnemyInfo.SharesSeFamily(edit.OldType, edit.NewType));
                    expected.EnemyState = edit.NewState;
                    expected.EnemyParam = edit.NewParam;
                    a = expected.Data.ToArray();
                }
                Assert.Equal(a, b);
            }
        }
    }

    /// <summary>
    /// A table with the embedded enemy records at their entry indices and zero records in between.
    /// </summary>
    private static ArrangeFile.Builder CreateSyntheticTable()
    {
        var builder = new ArrangeFile.Builder();
        foreach (var room in Vanilla.Rooms)
        {
            var block = builder.GetOrAddRoom((ushort)RoomIds.GetIndex(room.Key));
            foreach (var record in room)
            {
                while (block.Entries.Count <= record.EntryIndex)
                    block.Entries.Add(new ArrangeBuilderEntry());
                block.Entries[record.EntryIndex] = ArrangeBuilderEntry.CreateEnemy(
                    record.Type,
                    record.Position,
                    default,
                    record.EnemyFlag,
                    record.ActFlag,
                    record.DisplayFlag,
                    record.State,
                    record.Param);
            }
        }
        return builder;
    }

    private static EnemyRandomizerOptions AllOn() => new()
    {
        Weights = EnemyTypes.PlaceableFamilies.ToImmutableDictionary(x => x.Key, _ => 1.0),
    };

    private static EnemyRandomizerOptions SingleFamily(EnemyFamily family) => new()
    {
        Weights = EnemyTypes.PlaceableFamilies.ToImmutableDictionary(x => x.Key, x => x == family ? 1.0 : 0.0),
    };

    private static EnemyRandomizerOptions NoWeights() => new()
    {
        Weights = EnemyTypes.PlaceableFamilies.ToImmutableDictionary(x => x.Key, _ => 0.0),
    };

    private static EnemyRandomizerOptions DefaultOptions() =>
        EnemyRandomizerOptions.FromConfiguration(TestMaps.DefaultConfig(RealMap));

    /// <summary>
    /// The per-edit and per-room safety rules every randomized table must satisfy.
    /// </summary>
    private static void AssertSafeEdits(ImmutableArray<EnemyEdit> edits)
    {
        foreach (var edit in edits)
        {
            var record = GetRecord(edit);
            Assert.Equal(record.Type, edit.OldType);
            Assert.Equal(record.State, edit.OldState);
            Assert.Equal(record.Param, edit.OldParam);
            Assert.Contains(edit.NewType, PlacedTypes);
            Assert.DoesNotContain(record.Type, NeverChanged);

            // #70: types coupled to a room script stay, and no record becomes one.
            if (ScriptTypes.TryGetValue(edit.Room, out var scriptTypes))
            {
                Assert.DoesNotContain(record.Type, scriptTypes);
                Assert.DoesNotContain(edit.NewType, scriptTypes);
            }

            var sameFamily = IsSameFamily(record.Type, edit.NewType);
            if (!sameFamily)
            {
                Assert.Contains(record.Type, CrossFamilySources);
                Assert.True(Math.Abs(record.Position.Y) <= 50, $"{edit}: raised record changed family");
                Assert.Equal(0, edit.NewState);
            }
            else
            {
                Assert.Equal(record.State, edit.NewState);
            }

            // #88: wide families stay out of narrow rooms and tight-clearance rooms.
            if (WideTypes.Contains(edit.NewType) && !sameFamily)
            {
                Assert.False(edit.Room.StartsWith("tr", StringComparison.Ordinal), $"{edit}: wide enemy in a train car");
                Assert.DoesNotContain(edit.Room, NarrowRooms);
                Assert.True(EnemyTypes.HasWideClearance(record), $"{edit}: wide enemy on tight spot ({record.Clearance} cm)");
                Assert.DoesNotContain(edit.Room, TightClearanceRooms);
            }

            // #84: no Lurker is placed, and tr07 stays zombie (Edward spawns with entry 3; one enemy sound bank).
            Assert.NotEqual(ArrangeEntityType.Lurker, edit.NewType);
            if (edit.Room == "tr07")
                Assert.Contains(edit.NewType, Zombies);

            // HP tier must be one the new family uses (no reads past Enemy_Life_tbl rows).
            if (Zombies.Contains(edit.NewType))
                Assert.InRange(edit.NewParam, 0, 3);
            else
                Assert.Equal(0, edit.NewParam);
        }

        // One family per room (plus records that can not change family).
        foreach (var room in edits.GroupBy(x => x.Room))
        {
            var changed = room.Where(x => !IsSameFamily(x.OldType, x.NewType)).Select(x => Family(x.NewType)).Distinct();
            Assert.True(changed.Count() <= 1, $"{room.Key}: more than one new family");
        }
    }

    private static ImmutableArray<EnemyEdit> Randomize(EnemyRandomizerOptions options, int seed, double? roomFraction = null)
    {
        if (roomFraction is double fraction)
        {
            options = new EnemyRandomizerOptions
            {
                RoomFraction = fraction,
                Difficulty = options.Difficulty,
                Weights = options.Weights,
            };
        }
        return new EnemyRandomizer().Randomize(Vanilla, RealMap, options, new Rng(seed));
    }

    private static EnemyRecord GetRecord(EnemyEdit edit) =>
        Vanilla.Records.Single(x => x.Room == edit.Room && x.EntryIndex == edit.EntryIndex);

    private static bool IsSameFamily(byte a, byte b) => a == b || Zombies.Contains(a) && Zombies.Contains(b);

    private static string Family(byte type) => Zombies.Contains(type) ? "zombie" : $"0x{type:X2}";
}
