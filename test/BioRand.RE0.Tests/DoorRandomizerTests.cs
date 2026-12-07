using IntelOrca.Biohazard.BioRand.RE0.Doors;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Mod;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>
/// Door randomizer tests on the real map. The checks here are written independently of the
/// randomizer: layouts are checked against the vanilla map plus the door changes.
/// </summary>
[Collection(SeedTestCollection.Name)]
public sealed class DoorRandomizerTests
{
    private const int SeedCount = 1000;

    private static readonly Map RealMap = Map.LoadEmbedded();
    private static readonly DoorTable Table = DoorTable.LoadEmbedded();

    /// <summary>
    /// Segment starts with a typewriter reachable without requirements in vanilla: the train, the
    /// facility (after the crash), Rebecca's side of the cable car split and the treatment plant.
    /// </summary>
    private static readonly string[] SaveSegmentStarts = ["tr07", "sh1e", "ch0c", "pl0f"];

    private static RandomizerConfiguration Config(string json) =>
        TestMaps.DefaultConfig(RealMap) + RandomizerConfiguration.FromJson(json);

    private static DoorRandomizerOptions Options(DoorMode mode) => new() { Enabled = true, Mode = mode };

    [Fact]
    public void Off_ByDefault()
    {
        Assert.False(DoorRandomizerOptions.FromConfiguration(TestMaps.DefaultConfig(RealMap)).Enabled);
        Assert.False(DoorRandomizerOptions.FromConfiguration(new RandomizerConfiguration()).Enabled);
    }

    [Theory]
    [InlineData(1)]
    [InlineData(4321)]
    public void Off_ItemsAndEnemiesUnchanged(int seed)
    {
        // The pipeline without the door stage, as it was before door randomization existed.
        var config = TestMaps.DefaultConfig(RealMap);
        var keys = new KeyRandomizer().Randomize(RealMap, Re0Generator.CreateRng(seed, "key"));
        var items = new ItemRandomizer().Randomize(RealMap, config, Re0Generator.CreateRng(seed, "item"), keys.Placements);
        var enemies = new EnemyRandomizer().Randomize(EnemyTable.LoadEmbedded(), RealMap, config, Re0Generator.CreateRng(seed, "enemy"));

        foreach (var generation in new[] { Re0Generator.Generate(RealMap, config, seed), Re0Generator.Generate(RealMap, Config("""{"doors/mode": "solo"}"""), seed) })
        {
            Assert.Null(generation.DoorResult);
            Assert.Empty(generation.Doors);
            Assert.Same(RealMap, generation.Map);
            Assert.Equal(keys.Placements.ToArray(), generation.Keys.Placements.ToArray());
            Assert.Equal(items.ToArray(), generation.Items.ToArray());
            Assert.Equal(enemies.ToArray(), generation.Enemies.ToArray());
            Assert.DoesNotContain("Doors", generation.SpoilerLog);
        }
    }

    [Fact]
    public void Pairs_AreSafe()
    {
        var pairs = DoorRules.GetPairs(RealMap, Table, DoorMode.Coop);
        Assert.NotEmpty(pairs);
        foreach (var pair in pairs)
        {
            foreach (var (slot, other) in new[] { (pair.A, pair.B), (pair.B, pair.A) })
            {
                var room = slot.Room;
                Assert.Null(DoorRules.GetRoomExclusion(RealMap, room, DoorMode.Coop));
                Assert.False(room.GameId.StartsWith("tr", StringComparison.Ordinal), $"{pair}: train door");
                Assert.Equal(room.Key, room.GameId);
                Assert.Single(RealMap.Rooms.Values, x => x.GameId == room.GameId);
                Assert.Null(room.Character);
                Assert.Null(room.Split);

                // Both sides are plain doors between the two rooms.
                Assert.Null(slot.Door.Kind);
                Assert.Empty(slot.Door.Requires);
                Assert.Equal(other.Room.Key, slot.Door.Target);

                // The script door is a plain door opcode, examined by the player, to the other room.
                Assert.Equal("door", slot.Script.Opcode);
                Assert.Equal(DoorTableDoor.ExamineTrigger, slot.Script.TriggerType);
                Assert.NotEqual(0, slot.Script.DoorModel);
                Assert.Equal(other.Room.GameId, slot.Script.TargetRoom);
                Assert.False(DoorRules.ExcludedDoors.ContainsKey((room.GameId, $"{slot.Script.TargetRoom}:{slot.Script.TargetEntry}")));

                // A slot's entry is where the other side's door arrives, and is a real entry of the room.
                Assert.Equal(other.Script.TargetEntry, slot.Entry);
                Assert.InRange(slot.Entry, 0, Table.GetRoom(room.GameId)!.EntryCount - 1);
            }
        }

        // No two pairs share a door.
        var slots = pairs.SelectMany(x => new[] { x.A, x.B }).Select(x => (x.Room.Key, x.DoorId)).ToArray();
        Assert.Equal(slots.Length, slots.Distinct().Count());
    }

    [Fact]
    public void Pairs_SkipTimedRuns()
    {
        var pairs = DoorRules.GetPairs(RealMap, Table, DoorMode.Coop);
        foreach (var (_, rooms) in DoorRules.ProtectedRoutes)
        {
            for (var i = 0; i + 1 < rooms.Length; i++)
            {
                // The route is a path of doors in vanilla, and none of them is shuffled.
                Assert.Contains(RealMap.GetRoom(rooms[i])!.Doors, x => x.Target == rooms[i + 1]);
                Assert.DoesNotContain(pairs, x => (x.A.Room.Key, x.B.Room.Key) == (rooms[i], rooms[i + 1]) || (x.A.Room.Key, x.B.Room.Key) == (rooms[i + 1], rooms[i]));
            }
        }
    }

    [Fact]
    public void Pairs_SoloIsSubsetWithoutBillyOrCoopRooms()
    {
        var coop = DoorRules.GetPairs(RealMap, Table, DoorMode.Coop).Select(x => x.ToString()).ToHashSet();
        var solo = DoorRules.GetPairs(RealMap, Table, DoorMode.Solo);
        Assert.NotEmpty(solo);
        Assert.True(solo.Length < coop.Count);
        var coopRooms = GetCoopRooms();
        foreach (var pair in solo)
        {
            Assert.Contains(pair.ToString(), coop);
            Assert.DoesNotContain(pair.A.Room.Key, coopRooms);
            Assert.DoesNotContain(pair.B.Room.Key, coopRooms);
        }
    }

    [Fact]
    public void Segments_MatchTheStory()
    {
        var segments = DoorRandomizer.GetSegments(RealMap);
        Assert.Equal(RealMap.Rooms.Count, segments.Sum(x => x.Rooms.Length));
        var withSave = segments.Where(x => x.Start != null && DoorRandomizer.HasAccessibleSave(RealMap, x.Start)).Select(x => x.Start).Order().ToArray();
        Assert.Equal(SaveSegmentStarts.Order(), withSave);
        foreach (var start in SaveSegmentStarts)
            Assert.True(HasAccessibleSave(RealMap, start, null), start);
    }

    [Theory]
    [InlineData(DoorMode.Coop)]
    [InlineData(DoorMode.Solo)]
    public void Seeds1000_AllCompletable(DoorMode mode)
    {
        var slots = GetSlotEntries(mode);
        var changed = 0;
        SeedParallel.For(SeedCount, seed =>
        {
            var (doors, keys) = Re0Generator.RandomizeDoorsAndKeys(RealMap, Options(mode), seed);
            if (!doors.Changes.IsEmpty)
                Interlocked.Increment(ref changed);
            var targets = CheckChanges(doors.Changes, slots, seed);

            var (completed, log) = PlaythroughChecker.Run(RealMap, keys.Placements, doorTargets: targets);
            Assert.True(completed, $"Seed {seed} ({mode}) can not be completed:\n{string.Join("\n", doors.Changes)}\n{string.Join("\n", log)}");
        });
        Assert.True(changed > SeedCount * 9 / 10, $"Only {changed} of {SeedCount} seeds changed any door.");
    }

    [Theory]
    [InlineData(DoorMode.Coop)]
    [InlineData(DoorMode.Solo)]
    public void Seeds_TypewriterReachableFromEachSegmentStart(DoorMode mode)
    {
        SeedParallel.For(300, seed =>
        {
            var doors = new DoorRandomizer().Randomize(RealMap, Options(mode), new Rng(seed));
            var targets = ToTargets(doors.Changes);
            foreach (var start in SaveSegmentStarts)
                Assert.True(HasAccessibleSave(RealMap, start, targets), $"Seed {seed} ({mode}): no typewriter reachable from {start} without keys.");
        });
    }

    [Fact]
    public void Solo_NeverUsesBillyOrCoopRooms()
    {
        var coopRooms = GetCoopRooms();
        SeedParallel.For(300, seed =>
        {
            var doors = new DoorRandomizer().Randomize(RealMap, Options(DoorMode.Solo), new Rng(seed));
            foreach (var change in doors.Changes)
            {
                Assert.DoesNotContain(change.Room, coopRooms);
                Assert.DoesNotContain(change.NewTarget, coopRooms);
                Assert.DoesNotContain(change.OldTarget, coopRooms);
            }
        });
    }

    [Fact]
    public void Coop_UsesMoreRoomsThanSolo()
    {
        var coopRooms = GetCoopRooms();
        var used = Enumerable.Range(0, 50)
            .SelectMany(seed => new DoorRandomizer().Randomize(RealMap, Options(DoorMode.Coop), new Rng(seed)).Changes)
            .Select(x => x.Room)
            .ToHashSet();
        Assert.Contains(used, coopRooms.Contains);
    }

    [Fact]
    public void Layouts_Vary()
    {
        var layouts = Enumerable.Range(0, 20)
            .Select(seed => string.Join(",", new DoorRandomizer().Randomize(RealMap, Options(DoorMode.Coop), new Rng(seed)).Changes))
            .Distinct()
            .Count();
        Assert.True(layouts > 15, $"Only {layouts} distinct layouts in 20 seeds");
    }

    [Fact]
    public void RoomFraction_Zero_ChangesNothing()
    {
        var doors = new DoorRandomizer().Randomize(RealMap, new DoorRandomizerOptions { Enabled = true, RoomFraction = 0 }, new Rng(1));
        Assert.Empty(doors.Changes);
    }

    [Fact]
    public void Generate_Enabled_IsDeterministicAndLogged()
    {
        var config = Config("""{"doors/randomize": true}""");
        var a = Re0Generator.Generate(RealMap, config, 99);
        var b = Re0Generator.Generate(RealMap, config, 99);
        Assert.NotEmpty(a.Doors);
        Assert.Equal(a.Doors.ToArray(), b.Doors.ToArray());
        Assert.Equal(a.Placements.ToArray(), b.Placements.ToArray());
        Assert.NotSame(RealMap, a.Map);

        // The vanilla map is not changed.
        Assert.Equal(Map.LoadEmbedded().ToJson(), RealMap.ToJson());

        var log = a.SpoilerLog;
        var doorSection = log[log.IndexOf("Doors", StringComparison.Ordinal)..log.IndexOf("Key Items", StringComparison.Ordinal)];
        foreach (var change in a.Doors)
            Assert.Contains($"door {change.DoorId} (was ", doorSection);
        Assert.Equal(a.Doors.Length, doorSection.Split('\n').Count(x => x.TrimStart().StartsWith("door ", StringComparison.Ordinal)));

        var html = SpoilerLogHtml.Create(RealMap, 99, a, "test");
        Assert.Contains("<h2>Doors</h2>", html);
        Assert.DoesNotContain("<h2>Doors</h2>", SpoilerLogHtml.Create(RealMap, 99, Re0Generator.Generate(RealMap, TestMaps.DefaultConfig(RealMap), 99), "test"));
    }

    [Fact]
    public void Randomize_DoorsWithoutSceneArchives_FailsClearly()
    {
        var game = Directory.CreateTempSubdirectory("re0-doors-");
        try
        {
            Directory.CreateDirectory(Path.Combine(game.FullName, "nativePC", "arc", "arrange"));
            var ex = Assert.Throws<RandomizerUserException>(() => new Re0Randomizer().Randomize(
                new RandomizerInput { Seed = 1, Configuration = RandomizerConfiguration.FromJson("""{"doors/randomize": true}""") },
                new Re0RandomizerOptions { GameInputPath = game.FullName }));
            Assert.Contains("nativePC/arc/scene", ex.Message);
        }
        finally
        {
            game.Delete(recursive: true);
        }
    }

    [Fact]
    public void ConfigurationDefinition_HasDoorOptions()
    {
        var config = TestMaps.DefaultConfig(RealMap);
        Assert.False(config.GetValueOrDefault(DoorRandomizerOptions.RandomizeKey, true));
        Assert.Equal("coop", config.GetValueOrDefault(DoorRandomizerOptions.ModeKey, ""));
        Assert.Equal(DoorMode.Solo, DoorRandomizerOptions.FromConfiguration(Config("""{"doors/randomize": true, "doors/mode": "solo"}""")).Mode);
    }

    /// <summary>
    /// Rooms that solo mode must leave alone: rooms with an action for Billy or for both characters,
    /// split rooms, single-character rooms and the rooms where a character joins.
    /// </summary>
    private static HashSet<string> GetCoopRooms()
    {
        var result = new HashSet<string>();
        foreach (var room in RealMap.Rooms.Values)
        {
            var requirements = room.AllEdges.SelectMany(x => x.Requires).ToArray();
            if (room.Character != null || room.Split != null ||
                requirements.Contains("character(billy)") ||
                requirements.Any(x => x.StartsWith("together(", StringComparison.Ordinal)) ||
                RealMap.Characters.Values.Any(x => x.Join == room.Key) ||
                RealMap.Splits.Values.Any(x => x.From == room.Key))
            {
                result.Add(room.Key);
            }
        }
        return result;
    }

    /// <summary>
    /// Gets the entry next to each shuffled door, from the vanilla door table: the entry the door on
    /// the other side of the vanilla pair leads to.
    /// </summary>
    private static Dictionary<(string Room, int DoorId), int> GetSlotEntries(DoorMode mode)
    {
        var result = new Dictionary<(string, int), int>();
        foreach (var pair in DoorRules.GetPairs(RealMap, Table, mode))
        {
            var a = Table.GetDoor(pair.A.Room.GameId, pair.A.Door.Id)!;
            var b = Table.GetDoor(pair.B.Room.GameId, pair.B.Door.Id)!;
            result[(pair.A.Room.Key, a.Id)] = b.TargetEntry;
            result[(pair.B.Room.Key, b.Id)] = a.TargetEntry;
        }
        return result;
    }

    /// <summary>
    /// Checks that changes only touch shuffled doors, stay consistent with the script operands and
    /// are two-way (the door on the other side leads back to the door's own entry).
    /// </summary>
    private static Dictionary<(string Room, int DoorId), string> CheckChanges(IEnumerable<DoorChange> changes, Dictionary<(string Room, int DoorId), int> slots, int seed)
    {
        var targets = ToTargets(changes);
        var byDoor = changes.ToDictionary(x => (x.Room, x.DoorId));
        foreach (var change in changes)
        {
            Assert.True(slots.ContainsKey((change.Room, change.DoorId)), $"Seed {seed}: {change} is not a shuffled door.");
            var vanilla = Table.GetDoor(change.Room, change.DoorId)!;
            Assert.Equal(vanilla.TargetRoomId, change.OldTargetRoomId);
            Assert.Equal(vanilla.TargetEntry, change.OldTargetEntry);
            Assert.Equal(vanilla.Offsets.ToArray(), change.Offsets.ToArray());
            Assert.Equal(RoomIds.GetIndex(RealMap.GetRoom(change.NewTarget)!.GameId), change.NewTargetRoomId);
            Assert.NotEqual(change.Room, change.NewTarget);

            // The door in the new room that arrives at this change's entry leads back here.
            var back = slots.Where(x => x.Key.Room == change.NewTarget && x.Value == change.NewTargetEntry).Select(x => x.Key).ToArray();
            Assert.True(back.Length == 1, $"Seed {seed}: {change} arrives at an entry that is not next to a shuffled door.");
            var backTarget = byDoor.TryGetValue(back[0], out var backChange) ? backChange.NewTarget : RealMap.GetRoom(back[0].Room)!.Doors.Single(x => x.Id == back[0].DoorId).Target;
            var backEntry = backChange?.NewTargetEntry ?? Table.GetDoor(back[0].Room, back[0].DoorId)!.TargetEntry;
            Assert.Equal(change.Room, backTarget);
            Assert.Equal(slots[(change.Room, change.DoorId)], backEntry);
        }
        return targets;
    }

    private static Dictionary<(string Room, int DoorId), string> ToTargets(IEnumerable<DoorChange> changes) =>
        changes.ToDictionary(x => (x.Room, x.DoorId), x => x.NewTarget);

    /// <summary>
    /// Whether a room tagged <c>save</c> can be reached from <paramref name="start"/> through doors with
    /// no requirement, using the given door targets.
    /// </summary>
    private static bool HasAccessibleSave(Map map, string start, IReadOnlyDictionary<(string Room, int DoorId), string>? targets)
    {
        string Target(MapRoom room, MapDoor door) =>
            door.Id is int id && targets != null && targets.TryGetValue((room.Key, id), out var t) ? t : door.Target;

        var visited = new HashSet<string>();
        var queue = new Queue<string>([start]);
        while (queue.TryDequeue(out var key))
        {
            if (!visited.Add(key))
                continue;
            var room = map.GetRoom(key)!;
            if (room.Tags.Contains("save"))
                return true;
            foreach (var door in room.Doors.Where(x => x.Requires.Length == 0 && x.Kind is null or "oneway" or "unlock" or "unblock"))
                queue.Enqueue(Target(room, door));
            foreach (var other in map.Rooms.Values)
            {
                if (other.Doors.Any(x => x.Kind == null && x.Requires.Length == 0 && Target(other, x) == key))
                    queue.Enqueue(other.Key);
            }
        }
        return false;
    }
}
