using System.Collections.Immutable;
using System.Numerics;
using System.Text.Json.Nodes;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Mod;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;
using IntelOrca.Biohazard.Mt.Arrange;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

public class EnemyCountRandomizerTests
{
    private static readonly Map RealMap = Map.LoadEmbedded();
    private static readonly EnemyTable Vanilla = EnemyTable.LoadEmbedded();
    private static readonly EnemySpawnTable Spawns = EnemySpawnTable.LoadEmbedded();
    private static readonly string[] SlotDeathRooms = ["tr02", "tr07", "tr0b", "tr10", "tr16", "tr1b", "tr1f"];
    private static readonly string[] NarrowRooms = ["sh0c", "sh16", "sh17", "dm03", "dm0b", "ch0c", "pl0e"];

    private static RandomizerConfiguration Config(bool enabled = true, int min = EnemyCountOptions.DefaultMin, int max = EnemyCountOptions.DefaultMax, double emptyRooms = EnemyCountOptions.DefaultEmptyRooms)
    {
        var config = TestMaps.DefaultConfig(RealMap);
        config[EnemyCountOptions.EnabledKey] = enabled;
        config[EnemyCountOptions.MinKey] = min;
        config[EnemyCountOptions.MaxKey] = max;
        config[EnemyCountOptions.EmptyRoomsKey] = emptyRooms;
        return config;
    }

    private static HashSet<string> ExcludedRooms() => RealMap.Rooms.Values
        .Where(x => x.HasTag(MapTags.Save) || x.HasTag(MapTags.Safe) || x.HasTag(MapTags.Box))
        .Select(x => x.GameId)
        .ToHashSet();

    private static HashSet<string> BossRooms() => Vanilla.Records
        .Where(x => EnemyTypes.IsBoss(x.Type))
        .Select(x => x.Room)
        .ToHashSet();

    private static Dictionary<string, List<byte>> FinalTypes(Re0Generation generation)
    {
        var edits = generation.Enemies.ToDictionary(x => (x.Room, x.EntryIndex));
        var removed = generation.EnemyCount.Removed.Select(x => (x.Room, x.EntryIndex)).ToHashSet();
        var result = new Dictionary<string, List<byte>>();
        foreach (var record in Vanilla.Records)
        {
            if (removed.Contains((record.Room, record.EntryIndex)))
                continue;
            var type = edits.TryGetValue((record.Room, record.EntryIndex), out var edit) ? edit.NewType : record.Type;
            (result.TryGetValue(record.Room, out var list) ? list : result[record.Room] = []).Add(type);
        }
        foreach (var addition in generation.EnemyCount.Added)
            (result.TryGetValue(addition.Room, out var list) ? list : result[addition.Room] = []).Add(addition.Type);
        return result;
    }

    [Fact]
    public void Default_IsOff_AndLeavesSeedsUnchanged()
    {
        var defaults = TestMaps.DefaultConfig(RealMap);
        Assert.False(defaults.GetValueOrDefault(EnemyCountOptions.EnabledKey, true));
        var off = Config(enabled: false, min: 16, max: 16, emptyRooms: 1);
        for (var seed = 0; seed < 20; seed++)
        {
            var a = Re0Generator.Generate(RealMap, defaults, seed);
            var b = Re0Generator.Generate(RealMap, off, seed);
            Assert.True(a.EnemyCount.IsEmpty);
            Assert.True(b.EnemyCount.IsEmpty);
            Assert.Equal(a.Enemies.ToArray(), b.Enemies.ToArray());
            Assert.Equal(a.SpoilerLog, b.SpoilerLog);
            Assert.DoesNotContain("Enemy Count", a.SpoilerLog);
            var json = JsonNode.Parse(SpoilerJson.Create(RealMap, seed, a, "test"))!.AsObject();
            Assert.False(json.ContainsKey("enemyCount"));
        }
    }

    [Fact]
    public void Enabled_DoesNotChangeKeysItemsOrTypeEditsOfKeptRecords()
    {
        var defaults = TestMaps.DefaultConfig(RealMap);
        var on = Config(min: 0, max: 16, emptyRooms: 1);
        for (var seed = 0; seed < 20; seed++)
        {
            var a = Re0Generator.Generate(RealMap, defaults, seed);
            var b = Re0Generator.Generate(RealMap, on, seed);
            Assert.False(b.EnemyCount.IsEmpty);
            Assert.Equal(a.Placements.ToArray(), b.Placements.ToArray());
            var removed = b.EnemyCount.Removed.Select(x => (x.Room, x.EntryIndex)).ToHashSet();
            Assert.Equal(a.Enemies.Where(x => !removed.Contains((x.Room, x.EntryIndex))).ToArray(), b.Enemies.ToArray());
        }
    }

    [Fact]
    public void SameSeed_SameResult()
    {
        var config = Config(min: 0, max: 16, emptyRooms: 1);
        var a = Re0Generator.Generate(RealMap, config, 99);
        var b = Re0Generator.Generate(RealMap, config, 99);
        Assert.Equal(a.EnemyCount.Added.ToArray(), b.EnemyCount.Added.ToArray());
        Assert.Equal(a.EnemyCount.Removed.ToArray(), b.EnemyCount.Removed.ToArray());
        Assert.Equal(a.SpoilerLog, b.SpoilerLog);
        var c = Re0Generator.Generate(RealMap, config, 100);
        Assert.NotEqual(a.EnemyCount.Added.ToArray(), c.EnemyCount.Added.ToArray());
    }

    [Fact]
    public void MaxDensity_StaysWithinBudgets_300Seeds()
    {
        var config = Config(min: EnemyCountOptions.MaxPerRoom, max: EnemyCountOptions.MaxPerRoom, emptyRooms: 1);
        var anyAdded = false;
        for (var seed = 0; seed < 300; seed++)
        {
            var generation = Re0Generator.Generate(RealMap, config, seed);
            var count = generation.EnemyCount;
            anyAdded |= !count.Added.IsEmpty;
            Assert.Empty(count.Removed);
            Assert.True(Spawns.TableRecords + count.Added.Length <= EnemyCountOptions.MaxTableRecords);

            var finalTypes = FinalTypes(generation);
            foreach (var room in count.Added.GroupBy(x => x.Room))
            {
                var spawnRoom = Spawns.GetRoom(room.Key);
                Assert.NotNull(spawnRoom);
                var added = room.OrderBy(x => x.EntryIndex).ToArray();
                Assert.True(added.Length <= 16);
                Assert.True(spawnRoom.Records + spawnRoom.FixedRecords + added.Length <= 53);
                Assert.Equal(Enumerable.Range(spawnRoom.Records, added.Length), added.Select(x => x.EntryIndex));
                Assert.Equal(added.Length, added.Select(x => x.Position).Distinct().Count());
                Assert.All(added, a => Assert.Contains(spawnRoom.Points, p => p.Position == a.Position));

                var types = finalTypes[room.Key];
                if (!Vanilla.Records.Any(x => x.Room == room.Key))
                    Assert.True(types.Distinct().Count() <= EnemyCountRandomizer.MaxNewTypesPerRoom);
                else
                {
                    var edits = generation.Enemies.ToDictionary(x => (x.Room, x.EntryIndex), x => x.NewType);
                    var kept = Vanilla.Records.Where(x => x.Room == room.Key)
                        .Select(x => edits.TryGetValue((x.Room, x.EntryIndex), out var t) ? t : x.Type)
                        .ToHashSet();
                    Assert.All(added, a => Assert.Contains(a.Type, kept));
                }
                Assert.True(types.Count(t => t is 0x2A or 0x2C) <= 20);
                var families = types.Select(t => ArrangeEnemyInfo.Get(t).SeFamily).Distinct().ToArray();
                Assert.Single(families);
            }
        }
        Assert.True(anyAdded);
    }

    [Fact]
    public void Additions_FollowPerRoomRules_300Seeds()
    {
        var excluded = ExcludedRooms();
        var bossRooms = BossRooms();
        var config = Config(min: 0, max: EnemyCountOptions.MaxPerRoom, emptyRooms: 1);
        for (var seed = 0; seed < 300; seed++)
        {
            var count = Re0Generator.Generate(RealMap, config, seed).EnemyCount;
            foreach (var addition in count.Added)
            {
                var info = ArrangeEnemyInfo.Get(addition.Type);
                Assert.True(info.IsStandardRandomizable);
                Assert.NotEqual(ArrangeEnemySeFamily.Lurker, info.SeFamily);
                Assert.DoesNotContain(addition.Room, excluded);
                Assert.DoesNotContain(addition.Room, bossRooms);
                Assert.DoesNotContain(addition.Room, SlotDeathRooms);
                Assert.False(ArrangeEnemyInfo.HasScriptCheck((ushort)addition.RoomId));
                Assert.Equal(info.DefaultState, addition.State);
                if ((info.Traits & ArrangeEnemyTraits.WideFootprint) != 0)
                {
                    Assert.DoesNotContain(addition.Room, NarrowRooms);
                    Assert.False(addition.Room.StartsWith("tr", StringComparison.Ordinal));
                    var point = Spawns.GetRoom(addition.Room)!.Points.Single(p => p.Position == addition.Position);
                    Assert.True(point.Clearance >= EnemyTypes.WideClearance);
                }
                Assert.InRange(addition.RotationY, -MathF.PI, MathF.PI);
                ArrangeBuilderEntry.CreateEnemy(addition.Type, addition.Position, Vector3.Zero);
            }
        }
    }

    [Fact]
    public void Removals_OnlyFlaglessReplaceableRecords_300Seeds()
    {
        var excluded = ExcludedRooms();
        var bossRooms = BossRooms();
        var config = Config(min: 0, max: 0);
        var removedAny = false;
        for (var seed = 0; seed < 300; seed++)
        {
            var generation = Re0Generator.Generate(RealMap, config, seed);
            Assert.Empty(generation.EnemyCount.Added);
            removedAny |= !generation.EnemyCount.Removed.IsEmpty;
            foreach (var removal in generation.EnemyCount.Removed)
            {
                var record = Vanilla.Records.Single(x => x.Room == removal.Room && x.EntryIndex == removal.EntryIndex);
                Assert.Equal(record.Type, removal.Type);
                Assert.Equal(record.State, removal.State);
                Assert.Equal(record.Param, removal.Param);
                Assert.False(EnemyTypes.IsFixed(record));
                Assert.Equal(0, record.EnemyFlag);
                Assert.Equal(0, record.ActFlag);
                Assert.Equal(0, record.DisplayFlag);
                Assert.DoesNotContain(removal.Room, excluded);
                Assert.DoesNotContain(removal.Room, bossRooms);
                Assert.DoesNotContain(removal.Room, SlotDeathRooms);
                Assert.DoesNotContain(generation.Enemies, e => e.Room == removal.Room && e.EntryIndex == removal.EntryIndex);
            }
        }
        Assert.True(removedAny);
    }

    [Fact]
    public void Empty_RemovesEveryRemovableRecord_AndKeepsScriptCheckedTypes()
    {
        var excluded = ExcludedRooms();
        var bossRooms = BossRooms();
        var generation = Re0Generator.Generate(RealMap, Config(min: 0, max: 0), 5);
        var removed = generation.EnemyCount.Removed.Select(x => (x.Room, x.EntryIndex)).ToHashSet();
        foreach (var record in Vanilla.Records)
        {
            var eligible = !excluded.Contains(record.Room) && !bossRooms.Contains(record.Room) && !SlotDeathRooms.Contains(record.Room);
            Assert.Equal(eligible && EnemyCountRandomizer.IsRemovable(record), removed.Contains((record.Room, record.EntryIndex)));
        }

        var finalTypes = FinalTypes(generation);
        foreach (var check in ArrangeEnemyInfo.ScriptChecks)
        {
            var room = RoomIds.GetCode(check.RoomId);
            var vanilla = Vanilla.Records.Where(x => x.Room == room && check.Matches(x.Type, 0, ArrangeEnemyScriptCheckKind.Any)).ToArray();
            if (vanilla.Length == 0)
                continue;
            Assert.Contains(finalTypes[room], t => check.Matches(t, 0, ArrangeEnemyScriptCheckKind.Any));
        }
    }

    [Fact]
    public void EmptyRoomsFraction_Zero_AddsOnlyToRoomsWithEnemies()
    {
        var rooms = Vanilla.Rooms.Select(x => x.Key).ToHashSet();
        for (var seed = 0; seed < 50; seed++)
        {
            var count = Re0Generator.Generate(RealMap, Config(min: 16, max: 16, emptyRooms: 0), seed).EnemyCount;
            Assert.All(count.Added, a => Assert.Contains(a.Room, rooms));
        }
        var all = Enumerable.Range(0, 50)
            .SelectMany(seed => Re0Generator.Generate(RealMap, Config(min: 16, max: 16, emptyRooms: 1), seed).EnemyCount.Added)
            .Select(x => x.Room)
            .ToHashSet();
        Assert.Contains(all, r => !rooms.Contains(r));
    }

    [Fact]
    public void AddLimit_AppliesEveryCap()
    {
        var points = Enumerable.Range(0, 24).Select(i => new EnemySpawnPoint(new Vector3(i * 100, 0, 0), 100)).ToImmutableArray();
        var room = new EnemySpawnRoom("sh01", 6, 0, points);
        Assert.Equal(16, EnemyCountRandomizer.GetAddLimit(room, [], EnemyTypes.Zombie, 30, 1000));
        Assert.Equal(3, EnemyCountRandomizer.GetAddLimit(room, [], EnemyTypes.Zombie, 3, 1000));
        Assert.Equal(2, EnemyCountRandomizer.GetAddLimit(room, [], EnemyTypes.Zombie, 30, 2));
        Assert.Equal(5, EnemyCountRandomizer.GetAddLimit(room with { Records = 40, FixedRecords = 8 }, [], EnemyTypes.Zombie, 30, 1000));
        Assert.Equal(0, EnemyCountRandomizer.GetAddLimit(room with { Records = 60 }, [], EnemyTypes.Zombie, 30, 1000));
        Assert.Equal(4, EnemyCountRandomizer.GetAddLimit(room with { Points = points[..4] }, [], EnemyTypes.Zombie, 30, 1000));

        var cerberus = Enumerable.Range(0, 18)
            .Select(i => new EnemyRecord("sh01", i, 0x2A, 0, 0, 0, 0, 0, Vector3.Zero))
            .ToImmutableArray();
        Assert.Equal(2, EnemyCountRandomizer.GetAddLimit(room, cerberus, EnemyTypes.Cerberus, 30, 1000));

        var tight = Enumerable.Range(0, 5).Select(i => new EnemySpawnPoint(new Vector3(i * 100, 0, 0), EnemySpawnRules.MinClearance - 1)).ToImmutableArray();
        Assert.Equal(0, EnemyCountRandomizer.GetAddLimit(room with { Points = tight }, [], EnemyTypes.Hunter, 30, 1000));
    }

    [Fact]
    public void RoomFamily_MixedOrNonPlaceable_BlocksAdditions()
    {
        EnemyRecord R(byte type) => new("sh01", 0, type, 0, 0, 0, 0, 0, Vector3.Zero);
        Assert.Equal(EnemyTypes.Zombie, EnemyCountRandomizer.GetRoomFamily([R(0x10), R(0x16)], out var mixed));
        Assert.False(mixed);
        Assert.Null(EnemyCountRandomizer.GetRoomFamily([R(0x10), R(0x2A)], out mixed));
        Assert.True(mixed);
        Assert.Null(EnemyCountRandomizer.GetRoomFamily([R(0x34)], out mixed));
        Assert.False(mixed);
        Assert.False(EnemyCountRandomizer.CanAddTo("tr07"));
        Assert.False(EnemyCountRandomizer.CanAddTo("dm0a"));
        Assert.True(EnemyCountRandomizer.CanAddTo("sh01"));
    }

    [Fact]
    public void EmbeddedSpawnTable_PointsAreSpacedFloorPointsWithClearance()
    {
        Assert.Equal(589, Spawns.TableRecords);
        Assert.NotEmpty(Spawns.Rooms);
        foreach (var room in Spawns.Rooms.Values)
        {
            Assert.InRange(room.Points.Length, 1, EnemySpawnRules.MaxPointsPerRoom);
            Assert.True(room.Records > 0);
            foreach (var point in room.Points)
            {
                Assert.True(point.Clearance >= EnemySpawnRules.MinClearance);
                Assert.InRange(point.Position.Y, -EnemyTypes.RaisedHeight, EnemyTypes.RaisedHeight);
                foreach (var other in room.Points.Where(x => x != point))
                    Assert.True(Vector2.Distance(new(point.Position.X, point.Position.Z), new(other.Position.X, other.Position.Z)) >= EnemySpawnRules.PointSpacing - 1);
                foreach (var enemy in Vanilla.Records.Where(x => x.Room == room.Room))
                    Assert.True(Vector2.Distance(new(point.Position.X, point.Position.Z), new(enemy.Position.X, enemy.Position.Z)) >= EnemySpawnRules.EnemySpacing - 1);
            }
        }
        var json = Spawns.ToJson(LocTbl.Normal);
        Assert.Equal(json, EnemySpawnTable.FromJson(json).ToJson(LocTbl.Normal));
    }

    [Fact]
    public void Spoilers_ListAddedAndRemovedEnemies()
    {
        var generation = Re0Generator.Generate(RealMap, Config(min: 0, max: 16, emptyRooms: 1), 1234);
        var count = generation.EnemyCount;
        Assert.NotEmpty(count.Added);
        Assert.NotEmpty(count.Removed);

        var section = generation.SpoilerLog[generation.SpoilerLog.IndexOf("Enemy Count", StringComparison.Ordinal)..];
        foreach (var removal in count.Removed)
            Assert.Contains($"{removal.EntryIndex}: {EnemyTypes.GetName(removal.Type)} removed", section);
        foreach (var addition in count.Added)
            Assert.Contains(Re0Generator.DescribeAddition(addition), section);

        var json = JsonNode.Parse(SpoilerJson.Create(RealMap, 1234, generation, "test"))!["enemyCount"]!;
        Assert.Equal(count.Added.Length, json["added"]!.AsArray().Count);
        Assert.Equal(count.Removed.Length, json["removed"]!.AsArray().Count);
        var first = json["added"]![0]!;
        Assert.Equal(count.Added[0].Room, (string?)first["room"]);
        Assert.Equal(count.Added[0].EntryIndex, (int)first["index"]!);
        Assert.Equal(count.Added[0].Type, (int)first["type"]!);

        var html = SpoilerLogHtml.Create(RealMap, 1234, generation, "test");
        Assert.Contains("<h2>Enemy Count</h2>", html);
    }

    [Fact]
    public void ArrangeAddition_AppendsAtTheNextIndexOnly()
    {
        var builder = new ArrangeFile.Builder();
        var block = builder.GetOrAddRoom(37);
        block.Entries.Add(ArrangeBuilderEntry.CreateItem(5, 2, Vector3.Zero, Vector3.Zero));
        var table = builder.ToArrangeFile();
        var entry = ArrangeBuilderEntry.CreateEnemy(0x10, new Vector3(100, 0, 200), new Vector3(0, 1, 0));

        var result = ArrangeAddition.ApplyAll(table, [new ArrangeAddition(37, 1, entry), new ArrangeAddition(37, 2, entry)]);
        var entries = result.GetEntries(37);
        Assert.Equal(3, entries.Count);
        Assert.Equal(table.GetEntries(37)[0].Data.ToArray(), entries[0].Data.ToArray());
        Assert.Equal(entry.Data.ToArray(), entries[1].Data.ToArray());
        Assert.Equal(entry.Data.ToArray(), entries[2].Data.ToArray());

        Assert.Throws<InvalidOperationException>(() => ArrangeAddition.ApplyAll(table, [new ArrangeAddition(37, 2, entry)]));
        Assert.Throws<InvalidOperationException>(() => ArrangeAddition.ApplyAll(table, [new ArrangeAddition(36, 0, entry)]));
    }

    [Fact]
    public void ConfigurationDefinition_HasEnemyCountOptions()
    {
        var config = TestMaps.DefaultConfig(RealMap);
        Assert.False(config.GetValueOrDefault(EnemyCountOptions.EnabledKey, true));
        Assert.Equal(EnemyCountOptions.DefaultMin, config.GetValueOrDefault(EnemyCountOptions.MinKey, -1.0));
        Assert.Equal(EnemyCountOptions.DefaultMax, config.GetValueOrDefault(EnemyCountOptions.MaxKey, -1.0));
        Assert.Equal(EnemyCountOptions.DefaultEmptyRooms, config.GetValueOrDefault(EnemyCountOptions.EmptyRoomsKey, -1.0));

        var swapped = Config(min: 10, max: 2);
        var options = EnemyCountOptions.FromConfiguration(swapped);
        Assert.Equal(2, options.Min);
        Assert.Equal(10, options.Max);
    }
}

public class EnemyCountGameDataTests
{
    [GameDataFact]
    public void EmbeddedSpawnTable_MatchesGameTables()
    {
        var mod = new ModBuilder(GameData.RequiredDirectory);
        var normal = mod.ReadVanillaTable(LocTbl.Normal);
        var obstacles = mod.ReadVanillaTable(LocTbl.Obstacles);
        var spawns = EnemySpawnTable.LoadEmbedded();
        Assert.Equal(normal.Rooms.Where(x => x.RoomId < RoomIds.GameplayRoomCount).Sum(x => x.Entries.Count), spawns.TableRecords);
        foreach (var room in spawns.Rooms.Values)
        {
            Assert.Equal(normal.GetEntries(room.RoomId).Count, room.Records);
            var fixedCount = obstacles.IndexOfRoom(room.RoomId) == -1 ? 0 : obstacles.GetEntries(room.RoomId).Count;
            Assert.Equal(fixedCount, room.FixedRecords);
        }
    }

    [GameDataFact]
    public void PatchedTable_HasAddedAndRemovedEnemies()
    {
        var map = Map.LoadEmbedded();
        var config = Re0ConfigurationDefinition.Create(map).GetDefault();
        config[EnemyCountOptions.EnabledKey] = true;
        config[EnemyCountOptions.MinKey] = 0;
        config[EnemyCountOptions.MaxKey] = 16;
        config[EnemyCountOptions.EmptyRoomsKey] = 1.0;
        var generation = Re0Generator.Generate(map, config, 2024);
        Assert.NotEmpty(generation.EnemyCount.Added);
        Assert.NotEmpty(generation.EnemyCount.Removed);

        var mod = new ModBuilder(GameData.RequiredDirectory);
        mod.ArrangeEdits.AddRange(ItemArrangeEdits.Create(map, generation.Placements));
        mod.ArrangeEdits.AddRange(EnemyArrangeEdits.Create(generation.Enemies));
        mod.ArrangeEdits.AddRange(EnemyArrangeEdits.Remove(generation.EnemyCount.Removed));
        mod.ArrangeAdditions.AddRange(EnemyArrangeEdits.Add(generation.EnemyCount.Added));
        var arc = new IntelOrca.Biohazard.Mt.Arc.ArcFile(mod.BuildLocTbl());
        var table = new ArrangeFile(arc.GetFileData(LocTbl.WithExtension(LocTbl.Normal)));
        var vanilla = mod.ReadVanillaTable(LocTbl.Normal);

        Assert.Equal(vanilla.Rooms.Sum(x => x.Entries.Count) + generation.EnemyCount.Added.Length, table.Rooms.Sum(x => x.Entries.Count));
        foreach (var removal in generation.EnemyCount.Removed)
            Assert.Equal(0, table.GetEntries(removal.RoomId)[removal.EntryIndex].EntityType);
        foreach (var addition in generation.EnemyCount.Added)
        {
            var entry = table.GetEntries(addition.RoomId)[addition.EntryIndex];
            Assert.Equal(addition.Type, entry.EntityType);
            Assert.Equal(addition.Position, entry.Position);
            Assert.Equal(0, entry.EnemyFlag);
        }
        foreach (var room in vanilla.Rooms)
        {
            var after = table.GetEntries(room.RoomId);
            for (var i = 0; i < room.Entries.Count; i++)
            {
                if (generation.EnemyCount.Removed.Any(x => x.RoomId == room.RoomId && x.EntryIndex == i))
                    continue;
                if (room.Entries[i].IsEnemy && !generation.Enemies.Any(x => x.RoomId == room.RoomId && x.EntryIndex == i))
                    Assert.Equal(room.Entries[i].Data.ToArray(), after[i].Data.ToArray());
            }
        }
    }
}
