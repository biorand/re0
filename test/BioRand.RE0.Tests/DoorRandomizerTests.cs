using IntelOrca.Biohazard.BioRand.RE0.Doors;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Mod;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>
/// Door randomizer tests on the real map. The seed checks here are written independently of the
/// randomizer: layouts are checked against the vanilla map plus the door changes.
/// </summary>
[Collection(SeedTestCollection.Name)]
public sealed class DoorRandomizerTests
{
    private const int SeedCount = 1000;

    private static readonly Map RealMap = Map.LoadEmbedded();
    private static readonly DoorTable Table = DoorTable.LoadEmbedded();

    /// <summary>
    /// The story segments, in order: the train, the facility (after the crash), Rebecca's side of the
    /// cable car split, Billy's side, the treatment plant and the final arena.
    /// </summary>
    private static readonly string[] SegmentStarts = ["tr07", "sh1e", "ch0c", "cable-car-billy", "pl0f", "pl18"];

    /// <summary>
    /// Segment starts with a typewriter reachable without requirements in vanilla.
    /// </summary>
    private static readonly string[] SaveSegmentStarts = ["tr07", "sh1e", "ch0c", "pl0f"];

    private static RandomizerConfiguration Config(string json) =>
        TestMaps.DefaultConfig(RealMap) + RandomizerConfiguration.FromJson(json);

    private static DoorRandomizerOptions Options(DoorMode mode, double rooms = 1) => new() { Enabled = true, Mode = mode, RoomFraction = rooms };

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

        foreach (var generation in new[] { Re0Generator.Generate(RealMap, config, seed), Re0Generator.Generate(RealMap, Config("""{"doors/mode": "solo", "doors/rooms": 0.5}"""), seed) })
        {
            Assert.Null(generation.DoorResult);
            Assert.Empty(generation.Doors);
            Assert.Same(RealMap, generation.Map);
            Assert.Equal(keys.Placements.ToArray(), generation.Keys.Placements.ToArray());
            Assert.Equal(items.ToArray(), generation.Items.ToArray());
            Assert.Equal(enemies.ToArray(), generation.Enemies.ToArray());
            Assert.DoesNotContain("Doors", generation.SpoilerLog);
            Assert.DoesNotContain("Rooms", generation.SpoilerLog);
        }
    }

    [Fact]
    public void Slots_AreSafe()
    {
        var slots = DoorRules.GetSlots(RealMap, Table, DoorMode.Coop);
        Assert.NotEmpty(slots);
        foreach (var slot in slots)
        {
            var room = slot.Room;
            var other = GetPartner(slots, slot);
            Assert.Null(DoorRules.GetRoomExclusion(RealMap, room, DoorMode.Coop));
            Assert.False(room.GameId.StartsWith("tr", StringComparison.Ordinal), $"{slot}: train door");
            foreach (var part in RealMap.Rooms.Values.Where(x => x.GameId == room.GameId))
            {
                Assert.Null(part.Character);
                Assert.Null(part.Split);
            }

            // Both sides are plain doors between the two rooms.
            Assert.Null(slot.Door.Kind);
            Assert.Equal(other.Room.Key, slot.Door.Target);

            // The script door is a plain door opcode, examined by the player, to the other room, and
            // is the only door its trigger zone runs.
            Assert.Equal("door", slot.Script.Opcode);
            Assert.Equal(DoorTableDoor.ExamineTrigger, slot.Script.TriggerType);
            Assert.NotEqual(0, slot.Script.DoorModel);
            Assert.Equal(other.Room.GameId, slot.Script.TargetRoom);
            Assert.False(DoorRules.ExcludedDoors.ContainsKey((room.GameId, $"{slot.Script.TargetRoom}:{slot.Script.TargetEntry}")));
            Assert.Single(Table.GetRoom(room.GameId)!.Doors, x => x.TriggerType == slot.Script.TriggerType && x.TriggerZone == slot.Script.TriggerZone);

            // A slot's entry is where the other side's door arrives, and is a real entry of the room.
            Assert.Equal(other.Script.TargetEntry, slot.Entry);
            Assert.InRange(slot.Entry, 0, Table.GetRoom(room.GameId)!.EntryCount - 1);

            // A lock stays on the side whose script checks it; the other side opens freely. A door
            // without a lock has no requirement.
            if (slot.Script.IsLocked)
            {
                Assert.False(other.Script.IsLocked, $"{slot}: both sides are locked");
                Assert.NotEmpty(slot.Requires);
                Assert.Equal(slot.Door.Requires, slot.Requires.ToArray());
            }
            else
            {
                Assert.Empty(slot.Requires);
                Assert.True(slot.Door.Requires.Length == 0 || other.Script.IsLocked, $"{slot}: requirement without a lock");
            }
        }

        // No two slots share a door.
        var doors = slots.Select(x => (x.Room.Key, x.DoorId)).ToArray();
        Assert.Equal(doors.Length, doors.Distinct().Count());
    }

    [Fact]
    public void Slots_SkipTimedRuns()
    {
        var slots = DoorRules.GetSlots(RealMap, Table, DoorMode.Coop);
        foreach (var (_, rooms) in DoorRules.ProtectedRoutes)
        {
            for (var i = 0; i + 1 < rooms.Length; i++)
            {
                // The route is a path of doors in vanilla, and none of them is a slot.
                Assert.Contains(RealMap.GetRoom(rooms[i])!.Doors, x => x.Target == rooms[i + 1]);
                Assert.DoesNotContain(slots, x => (x.Room.Key, x.VanillaTarget) == (rooms[i], rooms[i + 1]) || (x.Room.Key, x.VanillaTarget) == (rooms[i + 1], rooms[i]));
            }
        }
    }

    [Fact]
    public void Slots_SoloIsSubsetWithoutBillyOrCoopRooms()
    {
        var coop = DoorRules.GetSlots(RealMap, Table, DoorMode.Coop).Select(x => x.ToString()).ToHashSet();
        var solo = DoorRules.GetSlots(RealMap, Table, DoorMode.Solo);
        Assert.NotEmpty(solo);
        Assert.True(solo.Length < coop.Count);
        var coopRooms = GetCoopRooms();
        foreach (var slot in solo)
        {
            Assert.Contains(slot.ToString(), coop);
            Assert.DoesNotContain(slot.Room.Key, coopRooms);
            Assert.DoesNotContain(slot.VanillaTarget, coopRooms);
        }
    }

    [Theory]
    [InlineData(DoorMode.Coop)]
    [InlineData(DoorMode.Solo)]
    public void Nodes_PartitionTheMap(DoorMode mode)
    {
        var nodes = DoorNodes.Create(RealMap, Table, mode);
        var slotDoors = nodes.Slots.Select(x => x.Door).ToHashSet();

        // Every room is in exactly one node, and every slot is in its room's node.
        Assert.Equal(RealMap.Rooms.Keys.Order(StringComparer.Ordinal), nodes.Nodes.SelectMany(x => x.Rooms).Order(StringComparer.Ordinal));
        foreach (var node in nodes.Nodes)
        {
            Assert.All(node.Rooms, x => Assert.Same(node, nodes.GetNode(x)));
            Assert.All(node.Slots, x => Assert.Contains(x.Room.Key, node.Rooms));
        }
        Assert.Equal(nodes.Slots.Length, nodes.Nodes.Sum(x => x.Slots.Length));

        foreach (var room in RealMap.Rooms.Values)
        {
            foreach (var door in room.Doors.Where(x => !slotDoors.Contains(x)))
            {
                // A plain door that stays joins its rooms into one node.
                if (door.Kind == null)
                    Assert.Same(nodes.GetNode(room.Key), nodes.GetNode(door.Target));

                // A one-way door or a door unlocked from this side attaches the node behind it.
                if (door.Kind is DoorKinds.OneWay or DoorKinds.Unlock && nodes.GetNode(door.Target) != nodes.GetNode(room.Key))
                    Assert.Contains(nodes.GetNode(door.Target), nodes.GetNode(room.Key).Attached);
            }
        }

        // The rooms of a node are joined by plain doors that stay, so the node is one piece.
        foreach (var node in nodes.Nodes)
        {
            var visited = new HashSet<string>();
            var queue = new Queue<string>([node.Rooms[0]]);
            while (queue.TryDequeue(out var key))
            {
                if (!visited.Add(key))
                    continue;
                foreach (var door in RealMap.GetRoom(key)!.Doors.Where(x => x.Kind == null && !slotDoors.Contains(x)))
                    queue.Enqueue(door.Target);
                foreach (var other in RealMap.Rooms.Values.Where(r => r.Doors.Any(x => x.Target == key && x.Kind == null && !slotDoors.Contains(x))))
                    queue.Enqueue(other.Key);
            }
            Assert.Equal(node.Rooms.Order(StringComparer.Ordinal), visited.Order(StringComparer.Ordinal));
        }

        // A game room's script serves all of its map rooms, so the map rooms of a room with slots
        // are in one node.
        foreach (var slot in nodes.Slots)
            Assert.Single(RealMap.Rooms.Values.Where(x => x.GameId == slot.Room.GameId).Select(x => nodes.GetNode(x.Key)).Distinct());
    }

    [Theory]
    [InlineData(DoorMode.Coop)]
    [InlineData(DoorMode.Solo)]
    public void Segments_MatchTheStory(DoorMode mode)
    {
        var nodes = DoorNodes.Create(RealMap, Table, mode);
        Assert.Equal(SegmentStarts, nodes.Segments.Select(x => x.StartRoom));
        Assert.Equal(Enumerable.Range(1, SegmentStarts.Length), nodes.Segments.Select(x => x.Number));

        // Only the facility and the plant have doors to reconnect: the train and the split sides keep
        // theirs.
        Assert.Equal(["sh1e", "pl0f"], nodes.Segments.Where(x => x.IsRandomized).Select(x => x.StartRoom));
        foreach (var segment in nodes.Segments)
            Assert.Contains(segment.StartRoom, segment.Start.Rooms);

        var withSave = nodes.Segments.Where(x => DoorRandomizer.HasAccessibleSave(RealMap, x.StartRoom)).Select(x => x.StartRoom).Order().ToArray();
        Assert.Equal(SaveSegmentStarts.Order(), withSave);
        foreach (var start in SaveSegmentStarts)
            Assert.True(HasAccessibleSave(RealMap, start, null, null), start);
    }

    /// <summary>
    /// Every seed can be played through, checked by an independent playthrough of the vanilla map
    /// with the door changes and the seed's key placements, and nothing outside the seed's rooms can
    /// be reached.
    /// </summary>
    [Theory]
    [InlineData(DoorMode.Coop, 1.0)]
    [InlineData(DoorMode.Coop, 0.5)]
    [InlineData(DoorMode.Coop, 0.25)]
    [InlineData(DoorMode.Solo, 1.0)]
    [InlineData(DoorMode.Solo, 0.5)]
    [InlineData(DoorMode.Solo, 0.25)]
    public void Seeds1000_AllCompletable(DoorMode mode, double rooms)
    {
        var slots = DoorRules.GetSlots(RealMap, Table, mode);
        SeedParallel.For(SeedCount, seed =>
        {
            var (doors, keys) = Re0Generator.RandomizeDoorsAndKeys(RealMap, Options(mode, rooms), seed);
            var (targets, requirements) = CheckChanges(doors.Changes, slots, seed);

            var reached = new HashSet<string>();
            var (completed, log) = PlaythroughChecker.Run(RealMap, keys.Placements, doorTargets: targets, doorRequirements: requirements, reached: reached);
            Assert.True(completed, $"Seed {seed} ({mode}, {rooms}) can not be completed:\n{string.Join("\n", doors.Changes)}\n{string.Join("\n", log)}");

            // Rooms left out can not be reached, and no key is placed there.
            var included = doors.Map.Rooms.Keys.ToHashSet();
            Assert.Equal(RealMap.Rooms.Keys.Where(x => !included.Contains(x)).Order(StringComparer.Ordinal), doors.ExcludedRooms);
            var outside = reached.Where(x => !included.Contains(x)).ToArray();
            Assert.True(outside.Length == 0, $"Seed {seed} ({mode}, {rooms}): {string.Join(", ", outside)} left out but reachable.");
            Assert.All(keys.Placements, x => Assert.Contains(x.Room, included));
        });
    }

    /// <summary>
    /// Every seed changes at least two thirds of the door sides in it: none is close to vanilla.
    /// </summary>
    [Theory]
    [InlineData(DoorMode.Coop, 1.0)]
    [InlineData(DoorMode.Coop, 0.0)]
    [InlineData(DoorMode.Solo, 1.0)]
    [InlineData(DoorMode.Solo, 0.0)]
    public void Seeds1000_NoneNearVanilla(DoorMode mode, double rooms)
    {
        var slots = DoorRules.GetSlots(RealMap, Table, mode).ToDictionary(x => (x.Room.Key, x.DoorId));
        var randomizer = new DoorRandomizer();
        var nodes = randomizer.GetNodes(RealMap, mode);
        SeedParallel.For(SeedCount, seed =>
        {
            var doors = randomizer.Randomize(nodes, Options(mode, rooms), new Rng(seed));
            var sides = doors.Map.Rooms.Values.SelectMany(r => r.Doors.Where(d => d.Id is int id && slots.ContainsKey((r.Key, id)))).Count() + doors.SealedSlots.Length;
            var vanilla = sides - doors.Changes.Length;
            Assert.True(vanilla * 3 <= sides, $"Seed {seed} ({mode}, {rooms}): {vanilla} of {sides} door sides are vanilla.");
        });
    }

    [Theory]
    [InlineData(DoorMode.Coop)]
    [InlineData(DoorMode.Solo)]
    public void RoomCount_ScalesWithOption(DoorMode mode)
    {
        var randomizer = new DoorRandomizer();
        var nodes = randomizer.GetNodes(RealMap, mode);
        var averages = new[] { 0.0, 0.25, 0.5, 0.75, 1.0 }
            .Select(rooms => Enumerable.Range(0, 40).Average(seed => randomizer.Randomize(nodes, Options(mode, rooms), new Rng(seed)).Map.Rooms.Count))
            .ToArray();
        for (var i = 1; i < averages.Length; i++)
            Assert.True(averages[i] > averages[i - 1], $"{mode}: average rooms {string.Join(", ", averages)}");

        // All the rooms can be used: at 1 only a few dead ends do not fit.
        Assert.True(averages[^1] >= RealMap.Rooms.Count - 10, $"{mode}: {averages[^1]} of {RealMap.Rooms.Count} rooms");
    }

    [Theory]
    [InlineData(DoorMode.Coop)]
    [InlineData(DoorMode.Solo)]
    public void Seeds_TypewriterReachableFromEachSegmentStart(DoorMode mode)
    {
        var slots = DoorRules.GetSlots(RealMap, Table, mode);
        SeedParallel.For(300, seed =>
        {
            var doors = new DoorRandomizer().Randomize(RealMap, Options(mode, seed % 2 == 0 ? 1 : 0.25), new Rng(seed));
            var (targets, requirements) = CheckChanges(doors.Changes, slots, seed);
            foreach (var start in SaveSegmentStarts)
                Assert.True(HasAccessibleSave(RealMap, start, targets, requirements), $"Seed {seed} ({mode}): no typewriter reachable from {start} without keys.");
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
                Assert.DoesNotContain(change.OldTarget, coopRooms);
                if (change.NewTarget != null)
                    Assert.DoesNotContain(change.NewTarget, coopRooms);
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
        Assert.Equal(20, layouts);
    }

    [Fact]
    public void Generate_Enabled_IsDeterministicAndLogged()
    {
        var config = Config("""{"doors/randomize": true, "doors/rooms": 0.5}""");
        var a = Re0Generator.Generate(RealMap, config, 99);
        var b = Re0Generator.Generate(RealMap, config, 99);
        Assert.NotEmpty(a.Doors);
        Assert.Equal(a.Doors.ToArray(), b.Doors.ToArray());
        Assert.Equal(a.Placements.ToArray(), b.Placements.ToArray());
        Assert.NotSame(RealMap, a.Map);

        // The vanilla map is not changed.
        Assert.Equal(Map.LoadEmbedded().ToJson(), RealMap.ToJson());

        // Items and enemies are only placed in the seed's rooms.
        var included = a.Map.Rooms.Keys.ToHashSet();
        Assert.True(included.Count < RealMap.Rooms.Count);
        Assert.All(a.Items, x => Assert.Contains(x.Room, included));
        var gameRooms = a.Map.Rooms.Values.Select(x => x.GameId).ToHashSet();
        Assert.All(a.Enemies, x => Assert.Contains(x.Room, gameRooms));

        var log = a.SpoilerLog;
        var roomSection = log[log.IndexOf("Rooms", StringComparison.Ordinal)..log.IndexOf("Doors", StringComparison.Ordinal)];
        Assert.Contains($"Left out: {string.Join(", ", a.DoorResult!.ExcludedRooms)}", roomSection);
        var doorSection = log[log.IndexOf("Doors", StringComparison.Ordinal)..log.IndexOf("Key Items", StringComparison.Ordinal)];
        foreach (var change in a.Doors)
            Assert.Contains($"door {change.DoorId} (was ", doorSection);
        Assert.Equal(a.Doors.Length, doorSection.Split('\n').Count(x => x.TrimStart().StartsWith("door ", StringComparison.Ordinal)));
        Assert.Equal(a.Doors.Count(x => x.IsSealed), doorSection.Split('\n').Count(x => x.TrimEnd().EndsWith("-> sealed", StringComparison.Ordinal)));

        var html = SpoilerLogHtml.Create(RealMap, 99, a, "test");
        Assert.Contains("<h2>Rooms</h2>", html);
        Assert.Contains("<h2>Doors</h2>", html);
        var off = SpoilerLogHtml.Create(RealMap, 99, Re0Generator.Generate(RealMap, TestMaps.DefaultConfig(RealMap), 99), "test");
        Assert.DoesNotContain("<h2>Doors</h2>", off);
        Assert.DoesNotContain("<h2>Rooms</h2>", off);
    }

    [Fact]
    public void Generate_SpoilerJson_ListsSealedDoors()
    {
        var generation = Re0Generator.Generate(RealMap, Config("""{"doors/randomize": true}"""), 5);
        var json = System.Text.Json.Nodes.JsonNode.Parse(SpoilerJson.Create(RealMap, 5, generation, "test"))!;
        var doors = json["doors"]!.AsArray();
        Assert.Equal(generation.Doors.Length, doors.Count);
        foreach (var (entry, change) in doors.Zip(generation.Doors))
        {
            Assert.Equal(change.ScriptRoom, (string)entry!["room"]!);
            Assert.Equal(change.IsSealed, (bool)entry["sealed"]!);
            if (change.IsSealed)
                Assert.Null(entry["newTarget"]);
            else
                Assert.Equal(RoomIds.GetCode(change.NewTargetRoomId), (string)entry["newTarget"]!);
        }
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
        Assert.Equal(0.5, DoorRandomizerOptions.FromConfiguration(Config("""{"doors/randomize": true, "doors/rooms": 0.5}""")).RoomFraction);
    }

    private static DoorSlot GetPartner(IEnumerable<DoorSlot> slots, DoorSlot slot) =>
        slots.Single(x => x.Room.Key == slot.VanillaTarget && x.VanillaTarget == slot.Room.Key);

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
    /// Checks that changes only touch slots, stay consistent with the script operands and are two-way
    /// (the door on the other side leads back to the door's own entry). Gets the door targets of the
    /// layout (null when sealed), and the requirements of each door that leads somewhere new: its own
    /// script's lock, from the door table.
    /// </summary>
    private static (Dictionary<(string Room, int DoorId), string?> Targets, Dictionary<(string Room, int DoorId), MapRequirement[]> Requirements) CheckChanges(
        IEnumerable<DoorChange> changes, IEnumerable<DoorSlot> slotList, int seed)
    {
        var slots = slotList.ToDictionary(x => (Room: x.Room.Key, x.DoorId), x => x.Entry);
        var targets = ToTargets(changes);
        var requirements = new Dictionary<(string, int), MapRequirement[]>();
        var byDoor = changes.ToDictionary(x => (x.Room, x.DoorId));
        foreach (var change in changes)
        {
            Assert.True(slots.ContainsKey((change.Room, change.DoorId)), $"Seed {seed}: {change} is not a slot.");
            Assert.Equal(RealMap.GetRoom(change.Room)!.GameId, change.ScriptRoom);
            var vanilla = Table.GetDoor(change.ScriptRoom, change.DoorId)!;
            Assert.Equal(vanilla.TargetRoomId, change.OldTargetRoomId);
            Assert.Equal(vanilla.TargetEntry, change.OldTargetEntry);
            Assert.Equal(vanilla.Offsets.ToArray(), change.Offsets.ToArray());
            var door = RealMap.GetRoom(change.Room)!.Doors.Single(x => x.Id == change.DoorId);
            Assert.Equal(door.Target, change.OldTarget);
            if (change.NewTarget == null)
                continue;

            requirements[(change.Room, change.DoorId)] = vanilla.IsLocked ? door.Requirements : [];
            Assert.Equal(RoomIds.GetIndex(RealMap.GetRoom(change.NewTarget)!.GameId), change.NewTargetRoomId);
            Assert.NotEqual(change.Room, change.NewTarget);

            // The door in the new room that arrives at this change's entry leads back here.
            var back = slots.Where(x => x.Key.Room == change.NewTarget && x.Value == change.NewTargetEntry).Select(x => x.Key).ToArray();
            Assert.True(back.Length == 1, $"Seed {seed}: {change} arrives at an entry that is not next to a slot.");
            var backTarget = byDoor.TryGetValue(back[0], out var backChange) ? backChange.NewTarget : RealMap.GetRoom(back[0].Room)!.Doors.Single(x => x.Id == back[0].DoorId).Target;
            var backEntry = backChange?.NewTargetEntry ?? Table.GetDoor(RealMap.GetRoom(back[0].Room)!.GameId, back[0].DoorId)!.TargetEntry;
            Assert.Equal(change.Room, backTarget);
            Assert.Equal(slots[(change.Room, change.DoorId)], backEntry);
        }
        return (targets, requirements);
    }

    private static Dictionary<(string Room, int DoorId), string?> ToTargets(IEnumerable<DoorChange> changes) =>
        changes.ToDictionary(x => (x.Room, x.DoorId), x => x.NewTarget);

    /// <summary>
    /// Whether a room tagged <c>save</c> can be reached from <paramref name="start"/> through doors with
    /// no requirement, using the given door targets (null: sealed) and requirements. A plain door
    /// listed on one side only can also be walked from its target.
    /// </summary>
    private static bool HasAccessibleSave(
        Map map,
        string start,
        IReadOnlyDictionary<(string Room, int DoorId), string?>? targets,
        IReadOnlyDictionary<(string Room, int DoorId), MapRequirement[]>? requirements)
    {
        string? Target(MapRoom room, MapDoor door) =>
            door.Id is int id && targets != null && targets.TryGetValue((room.Key, id), out var t) ? t : door.Target;
        bool IsFree(MapRoom room, MapDoor door) =>
            (door.Id is int id && requirements != null && requirements.TryGetValue((room.Key, id), out var r) ? r.Length : door.Requires.Length) == 0;

        var visited = new HashSet<string>();
        var queue = new Queue<string>([start]);
        while (queue.TryDequeue(out var key))
        {
            if (!visited.Add(key))
                continue;
            var room = map.GetRoom(key)!;
            if (room.Tags.Contains("save"))
                return true;
            foreach (var door in room.Doors.Where(x => IsFree(room, x) && x.Kind is null or "oneway" or "unlock" or "unblock"))
            {
                if (Target(room, door) is string target)
                    queue.Enqueue(target);
            }
            foreach (var other in map.Rooms.Values)
            {
                if (other.Doors.Any(x => x.Kind == null && IsFree(other, x) && Target(other, x) == key) &&
                    !room.Doors.Any(x => x.Kind == null && (x.Target == other.Key || Target(room, x) == other.Key)))
                {
                    queue.Enqueue(other.Key);
                }
            }
        }
        return false;
    }
}
