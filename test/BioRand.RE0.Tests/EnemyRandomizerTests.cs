using System.Buffers.Binary;
using System.Collections.Immutable;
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
    private static readonly byte[] PlacedTypes = [.. Zombies, 0x2A, 0x2C, 0x2F, 0x30, 0x39];
    private static readonly byte[] WideTypes = [0x2C, 0x2F, 0x30];
    private static readonly string[] NarrowRooms = ["sh0c", "sh16", "sh17", "dm03", "dm0b", "ch0c", "pl0e"];
    private static readonly string[] WaterRooms = ["pl0a", "pl0c", "pl0f", "pl16"];
    private static readonly Dictionary<string, byte[]> ScriptTypes = new()
    {
        ["tr09"] = [0x2A],
        ["sh05"] = [0x43],
        ["sh13"] = [0x2B],
        ["sh16"] = [0x43],
        ["sh17"] = [0x43],
        ["sh1b"] = [0x43],
        ["dm08"] = [0x2C, 0x2D, 0x2E],
        ["ch01"] = [0x3C],
        ["ch0b"] = [0x43],
        ["pl17"] = [0x46],
    };

    [Fact]
    public void EmbeddedTable_MatchesWikiCounts()
    {
        Assert.Equal(345, Vanilla.Records.Length);
        Assert.Equal(76, Vanilla.Rooms.Count());
        Assert.Equal(32, Vanilla.Records.Select(x => x.Type).Distinct().Count());
        Assert.All(Vanilla.Records, x => Assert.NotNull(EnemyTypes.GetFamily(x.Type)));
    }

    [Fact]
    public void RoomIds_RoundTrip()
    {
        for (var i = 0; i < RoomIds.GameplayRoomCount; i++)
            Assert.Equal(i, RoomIds.GetIndex(RoomIds.GetCode(i)));
        Assert.Equal("tr07", RoomIds.GetCode(7));
        Assert.Equal("pl21", RoomIds.GetCode(174));
    }

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public void SameSeed_SameEdits(bool crossFamily)
    {
        var options = AllOn(crossFamily);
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
        config[EnemyRandomizerOptions.CrossFamilyKey] = true;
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
        other[EnemyRandomizerOptions.CrossFamilyKey] = true;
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

        foreach (var options in new[] { AllOn(false), AllOn(true) })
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
            var edits = Randomize(AllOn(true), seed);
            foreach (var edit in edits)
            {
                var record = GetRecord(edit);
                Assert.Equal(record.Type, edit.OldType);
                Assert.Equal(record.State, edit.OldState);
                Assert.Equal(record.Param, edit.OldParam);
                Assert.Contains(edit.NewType, PlacedTypes);
                seenTypes.Add(edit.NewType);

                var sameFamily = Zombies.Contains(record.Type) && Zombies.Contains(edit.NewType) || record.Type == edit.NewType;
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

                if (WideTypes.Contains(edit.NewType) && !sameFamily)
                {
                    Assert.False(edit.Room.StartsWith("tr", StringComparison.Ordinal), $"{edit}: wide enemy in a train car");
                    Assert.DoesNotContain(edit.Room, NarrowRooms);
                }
                if (edit.NewType == 0x30)
                    Assert.Contains(edit.Room, WaterRooms);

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
        // Every placeable family turns up somewhere.
        Assert.Contains(seenTypes, x => x == 0x2A);
        Assert.Contains(seenTypes, x => x == 0x2C);
        Assert.Contains(seenTypes, x => x == 0x2F);
        Assert.Contains(seenTypes, x => x == 0x30);
        Assert.Contains(seenTypes, x => x == 0x39);
    }

    [Fact]
    public void SameFamilyOnly_ByDefault()
    {
        var config = TestMaps.DefaultConfig(RealMap);
        Assert.False(config.GetValueOrDefault(EnemyRandomizerOptions.CrossFamilyKey, true));
        for (var seed = 0; seed < 100; seed++)
        {
            var edits = new EnemyRandomizer().Randomize(Vanilla, RealMap, config, new Rng(seed));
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

    [Fact]
    public void RoomFraction_Zero_NoEdits()
    {
        var options = new EnemyRandomizerOptions { RoomFraction = 0, CrossFamily = true, Difficulty = EnemyDifficulty.Hard };
        Assert.Empty(Randomize(options, 5));
    }

    [Fact]
    public void RoomFraction_Half_RandomizesFewerRooms()
    {
        var all = Randomize(AllOn(true), 5).Select(x => x.Room).Distinct().Count();
        var half = Randomize(AllOn(true), 5, roomFraction: 0.5).Select(x => x.Room).Distinct().Count();
        Assert.InRange(half, 1, all - 1);
    }

    [Fact]
    public void Distribution_OnlyWeightedFamilies()
    {
        var weights = EnemyTypes.PlaceableFamilies.ToImmutableDictionary(x => x.Key, x => x == EnemyTypes.Eliminator ? 1.0 : 0.0);
        var options = new EnemyRandomizerOptions { CrossFamily = true, Weights = weights };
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
        Assert.NotEmpty(edits);
        Assert.All(edits, x => Assert.Contains(x.NewParam, tiers.Select(t => (ushort)t)));
    }

    [Fact]
    public void Edits_KeepRecordCountAndOtherBytes()
    {
        var builder = CreateSyntheticTable();
        var before = builder.ToArrangeFile();
        var edits = Randomize(AllOn(true), 42);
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
        foreach (var family in EnemyTypes.PlaceableFamilies)
            Assert.Equal(family.DefaultWeight, config.GetValueOrDefault(EnemyRandomizerOptions.DistributionKeyPrefix + family.Key, -1.0));
    }

    [Fact]
    public void Generate_ExposesEnemyEdits()
    {
        var generation = new Re0Randomizer().Generate(new RandomizerInput { Seed = 8 });
        Assert.NotEmpty(generation.Enemies);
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
                var a = roomBefore.Entries[i].Data.ToArray();
                var b = roomAfter.Entries[i].Data.ToArray();
                if (byRecord.TryGetValue((roomBefore.RoomId, i), out var edit))
                {
                    Assert.Equal(edit.OldType, a[EnemyOffsets.Type]);
                    Assert.Equal(edit.NewType, b[EnemyOffsets.Type]);
                    Assert.Equal(edit.NewState, b[EnemyOffsets.State]);
                    Assert.Equal(edit.NewParam, BinaryPrimitives.ReadUInt16LittleEndian(b.AsSpan(EnemyOffsets.Param)));
                    a[EnemyOffsets.Type] = b[EnemyOffsets.Type];
                    a[EnemyOffsets.State] = b[EnemyOffsets.State];
                    a[EnemyOffsets.Param] = b[EnemyOffsets.Param];
                    a[EnemyOffsets.Param + 1] = b[EnemyOffsets.Param + 1];
                }
                Assert.Equal(a.ToArray(), b.ToArray());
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
                var data = block.Entries[record.EntryIndex].Data;
                data[EnemyOffsets.Type] = record.Type;
                data[EnemyOffsets.EnemyFlag] = record.EnemyFlag;
                data[EnemyOffsets.ActFlag] = record.ActFlag;
                data[EnemyOffsets.DisplayFlag] = record.DisplayFlag;
                data[EnemyOffsets.State] = record.State;
                BinaryPrimitives.WriteUInt16LittleEndian(data[EnemyOffsets.Param..], record.Param);
                block.Entries[record.EntryIndex].Position = record.Position;
            }
        }
        return builder;
    }

    private static EnemyRandomizerOptions AllOn(bool crossFamily) => new()
    {
        CrossFamily = crossFamily,
        Weights = EnemyTypes.PlaceableFamilies.ToImmutableDictionary(x => x.Key, _ => 1.0),
    };

    private static ImmutableArray<EnemyEdit> Randomize(EnemyRandomizerOptions options, int seed, double? roomFraction = null)
    {
        if (roomFraction is double fraction)
        {
            options = new EnemyRandomizerOptions
            {
                RoomFraction = fraction,
                CrossFamily = options.CrossFamily,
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
