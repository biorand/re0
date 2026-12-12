using IntelOrca.Biohazard.BioRand.RE0.Doors;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Mod;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>
/// Door randomizer tests on the real map. Layouts are checked against the vanilla map plus the
/// door changes, and played through with the independent playthrough checker.
/// </summary>
[Collection(SeedTestCollection.Name)]
public sealed class DoorRandomizerTests
{
    private const int SeedCount = 300;

    private static readonly Map RealMap = Map.LoadEmbedded();
    private static readonly DoorTable Table = DoorTable.LoadEmbedded();
    private static readonly DoorPool Pool = new DoorRandomizer().GetPool(RealMap);

    private static RandomizerConfiguration Config(string json) =>
        TestMaps.DefaultConfig(RealMap) + RandomizerConfiguration.FromJson(json);

    private static DoorRandomizerOptions Options(double fraction) => new() { Enabled = true, RoomFraction = fraction };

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

        foreach (var generation in new[] { Re0Generator.Generate(RealMap, config, seed), Re0Generator.Generate(RealMap, Config("""{"doors/randomize": false, "doors/rooms-percent": 100}"""), seed) })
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

    /// <summary>
    /// The door randomizer's data comes from the map's tags: the end room, the start rooms, the
    /// rooms left out and the doors that are not randomized.
    /// </summary>
    [Fact]
    public void Pool_FollowsTheMapTags()
    {
        Assert.Equal("pl18", Pool.EndRoom);
        Assert.Contains(Pool.Rooms, x => x.Key == "pl18");
        Assert.NotEmpty(Pool.StartRooms);
        var poolRooms = Pool.Rooms.Select(x => x.Key).ToHashSet();
        foreach (var start in Pool.StartRooms)
        {
            Assert.Contains(start, poolRooms);
            Assert.True(RealMap.GetRoom(start)!.HasTag(MapTags.DoorStart));
        }
        foreach (var room in RealMap.Rooms.Values)
        {
            if (room.DoorRandoDisabled != null)
            {
                Assert.DoesNotContain(room.Key, poolRooms);
                Assert.Equal(room.DoorRandoDisabled, Pool.DisabledRooms[room.Key]);
                Assert.False(room.HasTag(MapTags.DoorStart), $"{room.Key} is a start room but left out.");
            }

            // Every room is either in the pool or left out with a reason.
            Assert.True(poolRooms.Contains(room.Key) ^ Pool.DisabledRooms.ContainsKey(room.Key), room.Key);
            foreach (var door in room.Doors.Where(x => x.Randomize == false))
            {
                Assert.False(string.IsNullOrWhiteSpace(door.Reason), $"{room.Key} door {door.Id}: no reason");
                Assert.DoesNotContain(DoorRules.GetDoorKey(room.Key, door.Id!.Value), Pool.Slots.Keys);
            }
        }

        // The train and the factory are left out, and so is the train's start.
        Assert.All(RealMap.Rooms.Values.Where(x => x.GameId.StartsWith("tr", StringComparison.Ordinal) || x.GameId.StartsWith("bt", StringComparison.Ordinal)),
            x => Assert.DoesNotContain(x.Key, poolRooms));
    }

    [Fact]
    public void Slots_ArePlainTwoWayDoors()
    {
        Assert.NotEmpty(Pool.Slots);
        foreach (var slot in Pool.Slots.Values)
        {
            var room = slot.Room;
            var other = RealMap.GetRoom(slot.Door.Target)!;
            var back = other.Doors.Single(x => x.Target == room.Key);
            Assert.Equal(room.Key, room.GameId);
            Assert.Single(RealMap.Rooms.Values, x => x.GameId == room.GameId);
            Assert.Null(room.Character);
            Assert.Null(room.Split);
            Assert.Null(room.DoorRandoDisabled);

            // Both sides are plain doors between the two rooms.
            Assert.Null(slot.Door.Kind);
            Assert.Null(back.Kind);
            Assert.NotEqual(false, slot.Door.Randomize);
            Assert.NotEqual(false, back.Randomize);

            // The script door is a plain door opcode, examined by the player, to the other room.
            Assert.Equal("door", slot.Script.Opcode);
            Assert.Equal(DoorTableDoor.ExamineTrigger, slot.Script.TriggerType);
            Assert.NotEqual(0, slot.Script.DoorModel);
            Assert.Equal(other.GameId, slot.Script.TargetRoom);

            // A slot's entry is where the other side's door arrives, and is a real entry of the room.
            var backScript = Table.GetDoor(other.GameId, back.Id)!;
            Assert.Equal(backScript.TargetEntry, slot.Entry);
            Assert.InRange(slot.Entry, 0, Table.GetRoom(room.GameId)!.EntryCount - 1);

            // A side is free only without a lock of its own, and a requirement it has is the
            // other side's lock.
            if (slot.IsFree)
            {
                Assert.False(slot.Script.IsLocked, slot.ToString());
                Assert.True(slot.Door.Requires.Length == 0 || backScript.IsLocked, slot.ToString());
            }
        }
    }

    /// <summary>
    /// Every layout is complete as it is built: the key randomizer routes the first layout of
    /// every seed (no layout is generated and thrown away), and the playthrough checker completes it.
    /// </summary>
    [Theory]
    [InlineData(0.0)]
    [InlineData(0.5)]
    [InlineData(1.0)]
    public void Seeds_AllCompletable(double fraction)
    {
        SeedParallel.For(SeedCount, seed =>
        {
            var doors = new DoorRandomizer().Randomize(RealMap, Options(fraction), Re0Generator.CreateRng(seed, "door"));
            var keys = new KeyRandomizer().Randomize(doors.Map, Re0Generator.CreateRng(seed, "key"));
            CheckLayout(doors, seed);
            var (completed, log) = PlaythroughChecker.Run(doors.Map, keys.Placements);
            Assert.True(completed, $"Seed {seed} ({fraction}) can not be completed:\n{string.Join("\n", doors.Changes)}\n{string.Join("\n", log)}");
        });
    }

    [Fact]
    public void Randomize_IsDeterministic()
    {
        for (var seed = 0; seed < 20; seed++)
        {
            var a = new DoorRandomizer().Randomize(RealMap, Options(0.5), new Rng(seed));
            var b = new DoorRandomizer().Randomize(RealMap, Options(0.5), new Rng(seed));
            Assert.Equal(a.Start, b.Start);
            Assert.Equal(a.Rooms.ToArray(), b.Rooms.ToArray());
            Assert.Equal(a.Changes.ToArray(), b.Changes.ToArray());
            Assert.Equal(a.Connections.ToArray(), b.Connections.ToArray());
            Assert.Equal(a.Map.ToJson(), b.Map.ToJson());
        }
    }

    [Fact]
    public void Layouts_Vary()
    {
        var results = Enumerable.Range(0, 20).Select(seed => new DoorRandomizer().Randomize(RealMap, Options(0.5), new Rng(seed))).ToArray();
        Assert.True(results.Select(x => string.Join(",", x.Changes)).Distinct().Count() == 20, "Two seeds have the same layout.");
        Assert.True(results.Select(x => x.Start.Room).Distinct().Count() > 5, "The start room hardly varies.");
        Assert.All(results, x => Assert.NotEmpty(x.Changes.Where(c => !c.IsSealed)));
    }

    [Fact]
    public void RoomFraction_ScalesTheRoomCount()
    {
        double Average(double fraction) => Enumerable.Range(0, 50)
            .Average(seed => new DoorRandomizer().Randomize(RealMap, Options(fraction), new Rng(seed)).Rooms.Length);
        var small = Average(0);
        var medium = Average(0.5);
        var large = Average(1);
        Assert.True(small < medium && medium < large, $"{small} {medium} {large}");

        // Even the smallest seed has a start, hubs and the end.
        Assert.All(Enumerable.Range(0, 50), seed =>
            Assert.True(new DoorRandomizer().Randomize(RealMap, Options(0), new Rng(seed)).Rooms.Length >= DoorRandomizer.HubCount + 2));
    }

    [Fact]
    public void Generate_Enabled_IsDeterministicAndLogged()
    {
        var config = Config("""{"doors/randomize": true, "doors/rooms-percent": 50}""");
        var a = Re0Generator.Generate(RealMap, config, 99);
        var b = Re0Generator.Generate(RealMap, config, 99);
        Assert.NotEmpty(a.Doors);
        Assert.Equal(a.Doors.ToArray(), b.Doors.ToArray());
        Assert.Equal(a.Placements.ToArray(), b.Placements.ToArray());
        Assert.Equal(a.Enemies.ToArray(), b.Enemies.ToArray());
        Assert.Equal(a.SpoilerLog, b.SpoilerLog);
        Assert.NotSame(RealMap, a.Map);

        // The vanilla map is not changed.
        Assert.Equal(Map.LoadEmbedded().ToJson(), RealMap.ToJson());

        // Keys and items are only placed in rooms of the seed.
        Assert.All(a.Placements, x => Assert.Contains(x.Location.Split('/')[0], a.DoorResult!.Rooms));

        var log = a.SpoilerLog;
        var doorSection = log[log.IndexOf("Doors", StringComparison.Ordinal)..log.IndexOf("Key Items", StringComparison.Ordinal)];
        Assert.Contains($"Start: {a.DoorResult!.Start.Room}", doorSection);
        foreach (var change in a.Doors)
            Assert.Contains($"door {change.DoorId} (was ", doorSection);
        Assert.Equal(a.Doors.Length, doorSection.Split('\n').Count(x => x.TrimStart().StartsWith("door ", StringComparison.Ordinal)));

        var html = SpoilerLogHtml.Create(RealMap, 99, a, "test");
        Assert.Contains("<h2>Doors</h2>", html);
        Assert.Contains("sealed", html);
        Assert.DoesNotContain("<h2>Doors</h2>", SpoilerLogHtml.Create(RealMap, 99, Re0Generator.Generate(RealMap, TestMaps.DefaultConfig(RealMap), 99), "test"));
    }

    [Fact]
    public void ModIni_NamesTheStartRoom()
    {
        var text = System.Text.Encoding.ASCII.GetString(Re0Randomizer.CreateModIni(1, "abc1234", new DoorStart("sh16", 0), new ItemBoxOptions()));
        Assert.Contains("start=sh16:0\n", text);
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
        Assert.Equal(100.0, config.GetValueOrDefault(DoorRandomizerOptions.RoomsKey, -1.0));
        var options = DoorRandomizerOptions.FromConfiguration(Config("""{"doors/randomize": true, "doors/rooms-percent": 25}"""));
        Assert.True(options.Enabled);
        Assert.Equal(0.25, options.RoomFraction);
    }

    /// <summary>
    /// Checks a layout against the vanilla map: the seed's map is the vanilla map of the seed's
    /// rooms with the changed doors retargeted or removed (sealed), every connection is two-way, every
    /// randomizable door of the seed is connected or sealed, and the end can be reached from the
    /// start through the doors (without requirements: the playthrough checker does the keys).
    /// </summary>
    private static void CheckLayout(DoorRandomizerResult doors, int seed)
    {
        var map = doors.Map;
        var rooms = doors.Rooms.ToHashSet();
        Assert.Equal(rooms.Order(StringComparer.Ordinal), map.Rooms.Keys.Order(StringComparer.Ordinal));
        Assert.Contains(Pool.EndRoom, rooms);
        Assert.Contains(doors.Start.Room, Pool.StartRooms);
        Assert.Equal(doors.Start.Room, map.BeginRoom!.Key);
        Assert.Equal(Pool.EndRoom, map.EndRoom!.Key);
        Assert.All(rooms, x => Assert.Contains(Pool.Rooms, r => r.Key == x));

        var changes = doors.Changes.ToDictionary(x => (x.Room, x.DoorId));
        foreach (var room in map.Rooms.Values)
        {
            var vanilla = RealMap.GetRoom(room.Key)!;
            foreach (var vanillaDoor in vanilla.Doors)
            {
                var door = room.Doors.SingleOrDefault(x => x.Id == vanillaDoor.Id && x.Id != null)
                    ?? room.Doors.SingleOrDefault(x => x.Id == null && x.Target == vanillaDoor.Target);
                var isSlot = vanillaDoor.Id is int id && Pool.Slots.ContainsKey(DoorRules.GetDoorKey(room.Key, id));
                if (vanillaDoor.Id is int doorId && changes.TryGetValue((room.Key, doorId), out var change))
                {
                    Assert.True(isSlot, $"Seed {seed}: {change} is not a randomizable door.");
                    var script = Table.GetDoor(room.GameId, doorId)!;
                    Assert.Equal(script.TargetRoomId, change.OldTargetRoomId);
                    Assert.Equal(script.TargetEntry, change.OldTargetEntry);
                    Assert.Equal(script.Offsets.ToArray(), change.Offsets.ToArray());
                    if (change.IsSealed)
                    {
                        Assert.Null(door);
                        continue;
                    }
                    Assert.True(Pool.Slots[DoorRules.GetDoorKey(room.Key, doorId)].IsFree, $"Seed {seed}: {change} is not free.");
                    Assert.Equal(change.NewTarget, door!.Target);
                    Assert.Equal(RoomIds.GetIndex(map.GetRoom(change.NewTarget!)!.GameId), change.NewTargetRoomId);
                    Assert.Empty(door.Requires);
                }
                else if (isSlot && rooms.Contains(vanillaDoor.Target))
                {
                    // A randomizable door that is not in the changes was connected to its vanilla
                    // other side.
                    Assert.True(Pool.Slots[DoorRules.GetDoorKey(room.Key, vanillaDoor.Id!.Value)].IsFree, $"Seed {seed}: {room.Key} door {vanillaDoor.Id} kept a locked vanilla door.");
                    Assert.Equal(vanillaDoor.Target, door!.Target);
                }
                else if (!isSlot && rooms.Contains(vanillaDoor.Target))
                {
                    // Doors that are not randomized stay as they are.
                    Assert.NotNull(door);
                    Assert.Equal(vanillaDoor.Target, door.Target);
                    Assert.Equal(vanillaDoor.Kind, door.Kind);
                }
                else
                {
                    // A door to a room that is not in the seed is gone.
                    Assert.True(door == null || rooms.Contains(door.Target), $"Seed {seed}: {room.Key} door {vanillaDoor.Id} leads out of the seed.");
                }
            }

            // Every door leads to a room of the seed.
            Assert.All(room.Doors, x => Assert.Contains(x.Target, rooms));
        }

        // Every randomizable door of the seed is connected (two-way) or sealed.
        var connected = new Dictionary<string, string>();
        foreach (var (a, b) in doors.Connections)
        {
            connected.Add(a, b);
            connected.Add(b, a);
        }
        foreach (var slot in Pool.Slots.Values.Where(x => rooms.Contains(x.Room.Key)))
        {
            var isSealed = changes.TryGetValue((slot.Room.Key, slot.DoorId), out var change) && change.IsSealed;
            Assert.True(connected.ContainsKey(slot.Key) ^ isSealed, $"Seed {seed}: {slot} is neither connected nor sealed.");
            if (!isSealed)
            {
                // The door on the other side leads back, and each side arrives next to the other.
                var other = Pool.Slots[connected[slot.Key]];
                Assert.Equal(slot.Key, connected[other.Key]);
                var door = map.GetRoom(slot.Room.Key)!.Doors.Single(x => x.Id == slot.DoorId);
                Assert.Equal(other.Room.Key, door.Target);
                var newEntry = change?.NewTargetEntry ?? slot.Script.TargetEntry;
                Assert.Equal(other.Entry, newEntry);
            }
        }

        // The end can be reached from the start through the doors.
        var reached = new HashSet<string>();
        var queue = new Queue<string>([doors.Start.Room]);
        while (queue.TryDequeue(out var key))
        {
            if (!reached.Add(key))
                continue;
            foreach (var door in map.GetRoom(key)!.Doors.Where(x => x.Kind is not (DoorKinds.Blocked or DoorKinds.Locked)))
                queue.Enqueue(door.Target);
        }
        Assert.True(reached.Contains(Pool.EndRoom), $"Seed {seed}: the end can not be reached from {doors.Start.Room}.");
        Assert.True(reached.SetEquals(rooms), $"Seed {seed}: rooms not reachable: {string.Join(", ", rooms.Except(reached))}");
    }
}
