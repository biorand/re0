using System.Collections.Concurrent;
using IntelOrca.Biohazard.BioRand.RE0.Bot;
using IntelOrca.Biohazard.BioRand.RE0.Bot.Playthrough;
using IntelOrca.Biohazard.BioRand.RE0.Doors;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;
using Xunit.Abstractions;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests.Bot;

[Collection(SeedTestCollection.Name)]
public sealed class RoutePlannerTests(ITestOutputHelper output)
{
    private static readonly Map RealMap = Map.LoadEmbedded();
    internal static readonly Lazy<RoomCatalog> Catalog = new(() => RoomCatalog.LoadDirectory(DoorSweepTests.RoomsDirectory()));

    internal static readonly string[] Seed21249Rooms =
        ["sh13", "ch0e", "sh04", "sh08", "sh01", "dm03", "sh16", "sh0f", "sh17", "ch0f", "pl06", "pl21", "ch06", "pl17", "sh03", "pl20", "pl18"];

    internal static SeedLayout Layout21249() =>
        SeedLayout.FromSeed(RealMap, new DoorRandomizerOptions { Enabled = true, RoomFraction = 0.5 }, 21249);

    internal static RoutePlan Seed21249() => RoutePlanner.Build(Layout21249(), Catalog.Value);

    [Fact]
    public void Seed21249_ReproducesCheckerRoute()
    {
        var plan = Seed21249();
        foreach (var step in plan.Steps)
            output.WriteLine(step.ToString());

        Assert.True(plan.Playthrough.Completed);
        Assert.Equal(Seed21249Rooms, plan.RoomOrder());
        var pickups = plan.Steps.Where(s => s.Kind == RouteStepKind.Pickup).Select(s => (s.Location, s.ItemId));
        Assert.Equal([("ch0e/0", 96), ("sh08/8", 127), ("sh01/5", 99), ("pl17/2", 102), ("pl20/2", 100)], pickups);
        // Microfilm A lies on a sh01 table (y 80); the bot takes it from the floor beside it.
        Assert.Empty(plan.Unplannable);

        var useKey = Assert.Single(plan.Steps, s => s.Kind == RouteStepKind.UseKey);
        Assert.Equal("UseKey pl17/1 [102,127] -> pl20:0", useKey.Describe());
        var last = plan.Steps[^1];
        Assert.Equal("NoReturn pl20/2 -> pl18:0", last.Describe());
        Assert.Equal("Walk sh13/0 -> ch0e:0", plan.Steps[0].Describe());
        Assert.Equal(0, plan.Steps[0].FromEntry);

        AssertChain(plan);
        // Each pickup comes before the key is needed.
        int keyStep = plan.Steps.IndexOf(useKey);
        Assert.All(useKey.Needs, item => Assert.Contains(plan.Steps.Take(keyStep), s => s.Kind == RouteStepKind.Pickup && s.ItemId == item));
    }

    /// <summary>Every step starts where the step before it ends. Pickups and partner switches stay in their room (no Target).</summary>
    private static void AssertChain(RoutePlan plan)
    {
        for (int i = 1; i < plan.Steps.Count; i++)
        {
            var previous = plan.Steps[i - 1];
            var expectedRoom = previous.Kind is RouteStepKind.Pickup or RouteStepKind.SwitchPartner ? previous.Room : previous.Target;
            Assert.Equal(expectedRoom, plan.Steps[i].Room);
        }
    }

    [Fact]
    public void Seed21249_FromSpoiler_SameSteps()
    {
        var spoiler = SeedLayoutTests.Spoiler(21249, 0.5);
        var fromSpoiler = RoutePlanner.FromSpoiler(spoiler, Catalog.Value, RealMap);
        Assert.Equal(Seed21249().Steps.Select(s => s.ToString()), fromSpoiler.Steps.Select(s => s.ToString()));
    }

    [Fact]
    public void Steps_RoundTripAsJson()
    {
        var json = Seed21249().ToJson();
        Assert.Contains("\"kind\": \"UseKey\"", json, StringComparison.OrdinalIgnoreCase);
        Assert.Contains("\"location\": \"pl20/2\"", json, StringComparison.OrdinalIgnoreCase);
    }

    /// <summary>
    /// sh1c, sh0b and sh08 with their real door ids: sh1c unlocks the door to sh0b (sh0b's side is
    /// locked), and sh1c's door to sh08 needs the key in sh0b. The checker enters sh0b, takes the key, and
    /// enters sh08 from sh1c, so the route has to walk back through the door it unlocked.
    /// </summary>
    private static SeedLayout UnlockLayout(string kind)
    {
        var lockedKind = kind == DoorKinds.Unlock ? DoorKinds.Locked : DoorKinds.Blocked;
        var map = Map.FromJson($$"""
            {
              "items": { "57": { "name": "Key", "kind": "key/reusable" } },
              "characters": { "rebecca": { "join": "sh1c" }, "billy": { "join": "sh1c" } },
              "rooms": {
                "sh1c": { "name": "sh1c", "tags": ["begin"], "doors": [
                  { "target": "sh08", "id": 0, "requires": ["item(57)"] },
                  { "target": "sh0b", "id": 1, "kind": "{{kind}}" } ] },
                "sh0b": { "name": "sh0b", "doors": [{ "target": "sh1c", "id": 3, "kind": "{{lockedKind}}" }],
                  "items": [{ "id": 0, "item": 57 }] },
                "sh08": { "name": "sh08", "tags": ["end"], "doors": [{ "target": "sh1c", "id": 1, "requires": ["item(57)"] }] }
              }
            }
            """);
        return new SeedLayout(map, "sh1c", 0, [new ItemPlacement("sh0b/0", "sh0b", 0, 57, 1, true)], []);
    }

    [Theory]
    [InlineData(DoorKinds.Unlock)]
    [InlineData(DoorKinds.Unblock)]
    public void OpenedDoor_IsWalkedBack(string kind)
    {
        var plan = RoutePlanner.Build(UnlockLayout(kind), Catalog.Value);
        foreach (var step in plan.Steps)
            output.WriteLine(step.ToString());

        Assert.Equal(["sh1c", "sh0b", "sh08"], plan.RoomOrder());
        Assert.DoesNotContain(plan.Steps, s => s.Unplannable?.StartsWith("no open way", StringComparison.Ordinal) == true);
        Assert.Equal(
            ["Walk sh1c/1 -> sh0b:3", "Pickup sh0b/0 item 57", "Walk sh0b/3 -> sh1c:1", "UseKey sh1c/0 [57] -> sh08:1"],
            plan.Steps.Select(s => s.Describe()));
    }

    /// <summary>
    /// The room data of sh1c, sh0b and sh08 with door characters changed: the room data has one
    /// character door (pl0b door 2, Rebecca's), too few to route a key into Billy's bag.
    /// </summary>
    private static RoomCatalog CatalogWithDoorCharacters(params (string Room, int Door, string Character)[] doors)
    {
        var rooms = new[] { "sh1c", "sh0b", "sh08" }
            .Select(id => RoomMap.Load(Path.Combine(DoorSweepTests.RoomsDirectory(), $"{id}.json")))
            .ToList();
        foreach (var (room, door, character) in doors)
            rooms.Single(r => r.Id == room).Doors.Single(d => d.DoorId == door).Character = character;
        return new RoomCatalog(rooms);
    }

    /// <summary>
    /// Billy goes through sh1c's door to sh0b (his door) and takes key 57 into his bag; Rebecca's door
    /// takes the bot back to sh1c. The door to sh08 needs 57, which only Billy carries: the route
    /// switches to him before it.
    /// </summary>
    [Fact]
    public void KeyInThePartnersBag_SwitchesBeforeTheDoor()
    {
        var catalog = CatalogWithDoorCharacters(("sh1c", 1, "billy"), ("sh0b", 3, "rebecca"));

        var plan = RoutePlanner.Build(UnlockLayout(DoorKinds.Unlock), catalog);
        foreach (var step in plan.Steps)
            output.WriteLine(step.ToString());

        Assert.Equal(
            ["SwitchPartner", "Walk", "Pickup", "SwitchPartner", "Walk", "SwitchPartner", "UseKey"],
            plan.Steps.Select(s => s.Kind.ToString()));
        Assert.Equal(["billy", "rebecca", "billy"], plan.Steps.Where(s => s.Kind == RouteStepKind.SwitchPartner).Select(s => s.Character));
        Assert.Null(plan.Steps[^1].Unplannable);
        Assert.All(plan.Steps.Where(s => s.Kind == RouteStepKind.SwitchPartner), s => Assert.Null(s.Target));
        AssertChain(plan);
    }

    /// <summary>
    /// Billy joins in sh08 but his door is in the start room, sh1c: SwitchCharacter fails before he has
    /// joined, so the door is unplannable and the route has no switch to him.
    /// </summary>
    [Fact]
    public void CharacterDoor_BeforeThePartnerJoins_IsUnplannable()
    {
        var map = Map.FromJson("""
            {
              "items": { "57": { "name": "Key", "kind": "key/reusable" } },
              "characters": { "rebecca": { "join": "sh1c" }, "billy": { "join": "sh08" } },
              "rooms": {
                "sh1c": { "name": "sh1c", "tags": ["begin"], "doors": [
                  { "target": "sh08", "id": 0, "requires": ["item(57)"] },
                  { "target": "sh0b", "id": 1 } ] },
                "sh0b": { "name": "sh0b", "doors": [{ "target": "sh1c", "id": 3 }],
                  "items": [{ "id": 0, "item": 57 }] },
                "sh08": { "name": "sh08", "tags": ["end"], "doors": [{ "target": "sh1c", "id": 1, "requires": ["item(57)"] }] }
              }
            }
            """);
        var layout = new SeedLayout(map, "sh1c", 0, [new ItemPlacement("sh0b/0", "sh0b", 0, 57, 1, true)], []);
        var catalog = CatalogWithDoorCharacters(("sh1c", 1, "billy"));

        var plan = RoutePlanner.Build(layout, catalog);
        foreach (var step in plan.Steps)
            output.WriteLine(step.ToString());

        Assert.DoesNotContain(plan.Steps, s => s.Kind == RouteStepKind.SwitchPartner);
        var door = plan.Steps.First(s => s.Room == "sh1c" && s.Door == 1);
        Assert.Contains("billy has not joined yet", door.Unplannable);
    }

    /// <summary>The same, but the door to sh08 is Rebecca's: she can not use the key in Billy's bag.</summary>
    [Fact]
    public void KeyInThePartnersBag_ForACharactersDoor_IsUnplannable()
    {
        var catalog = CatalogWithDoorCharacters(("sh1c", 1, "billy"), ("sh0b", 3, "rebecca"), ("sh1c", 0, "rebecca"));

        var plan = RoutePlanner.Build(UnlockLayout(DoorKinds.Unlock), catalog);

        var useKey = plan.Steps[^1];
        Assert.Equal(RouteStepKind.UseKey, useKey.Kind);
        Assert.Equal("the door is rebecca's and item 57 is in billy's bag; the bot does not trade items", useKey.Unplannable);
    }

    /// <summary>
    /// sh0b is entered from sh08 (an invented plain door) and sh1c later from sh08 with key 57. Key 58 in
    /// sh0b needs key 59 from sh1c, so the route goes back from sh1c to sh0b: through sh1c's unlock door,
    /// which the checker never used, and back through sh0b's side, now open.
    /// </summary>
    [Fact]
    public void UnlockDoorBetweenEnteredRooms_IsUsed()
    {
        var map = Map.FromJson("""
            {
              "items": {
                "57": { "name": "Key A", "kind": "key/reusable" },
                "58": { "name": "Key B", "kind": "key/reusable" },
                "59": { "name": "Key C", "kind": "key/reusable" }
              },
              "characters": { "rebecca": { "join": "sh08" }, "billy": { "join": "sh08" } },
              "rooms": {
                "sh08": { "name": "sh08", "tags": ["begin"], "doors": [
                  { "target": "sh0b" },
                  { "target": "sh1c", "id": 1, "requires": ["item(57)"] } ] },
                "sh0b": { "name": "sh0b", "doors": [
                  { "target": "sh08" },
                  { "target": "sh1c", "id": 3, "kind": "locked" } ],
                  "items": [{ "id": 0, "item": 57 }, { "id": 1, "item": 58, "requires": ["item(59)"] }] },
                "sh1c": { "name": "sh1c", "doors": [
                  { "target": "sh08", "id": 0, "requires": ["item(57)"] },
                  { "target": "sh0b", "id": 1, "kind": "unlock" },
                  { "target": "sh07", "id": 2, "requires": ["item(58)"] } ],
                  "items": [{ "id": 0, "item": 59 }] },
                "sh07": { "name": "sh07", "tags": ["end"], "doors": [{ "target": "sh1c", "id": 0, "requires": ["item(58)"] }] }
              }
            }
            """);
        var layout = new SeedLayout(map, "sh08", 0,
        [
            new ItemPlacement("sh0b/0", "sh0b", 0, 57, 1, true),
            new ItemPlacement("sh0b/1", "sh0b", 1, 58, 1, true),
            new ItemPlacement("sh1c/0", "sh1c", 0, 59, 1, true),
        ], []);

        var plan = RoutePlanner.Build(layout, Catalog.Value);
        foreach (var step in plan.Steps)
            output.WriteLine(step.ToString());

        var steps = plan.Steps.Select(s => s.Describe()).ToList();
        int fromSh1c = steps.IndexOf("Pickup sh1c/0 item 59");
        Assert.True(fromSh1c >= 0);
        Assert.Equal(["Walk sh1c/1 -> sh0b:3", "Pickup sh0b/1 item 58", "Walk sh0b/3 -> sh1c:1"], steps.Skip(fromSh1c + 1).Take(3));
        Assert.DoesNotContain(plan.Steps, s => s.Unplannable?.StartsWith("no open way", StringComparison.Ordinal) == true);
    }

    /// <summary>
    /// Map door ids are script door ids: every map door with an id in a door randomizer room has the
    /// room data door of that id, leading to the same room.
    /// </summary>
    [Fact]
    public void MapDoorIds_MatchRoomData()
    {
        var pool = DoorRules.GetPool(RealMap, DoorTable.LoadEmbedded());
        var problems = new List<string>();
        foreach (var room in pool.Rooms)
        {
            var data = Catalog.Value.Get(room.GameId);
            Assert.NotNull(data);
            foreach (var door in room.Doors.Where(d => d.Id is not null))
            {
                var target = RealMap.GetRoom(door.Target)?.GameId ?? door.Target;
                var dataDoor = data!.Doors.FirstOrDefault(d => d.DoorId == door.Id);
                if (dataDoor is null || !string.Equals(Catalog.Value.Get(dataDoor.Target)?.CanonicalId ?? dataDoor.Target, target, StringComparison.OrdinalIgnoreCase))
                    problems.Add($"{room.Key} door {door.Id} -> {door.Target}: room data has {dataDoor?.Target ?? "no door"}");
            }
        }
        Assert.Empty(problems);
    }

    /// <summary>
    /// Over many seeds, the route enters rooms in the checker's order, and every door and pickup step
    /// either has a plan in the room data or says why not.
    /// </summary>
    [Theory]
    [InlineData(0.5, 60)]
    [InlineData(1.0, 30)]
    public void ManySeeds_EveryStepPlannedOrExplained(double fraction, int seeds)
    {
        var reasons = new ConcurrentDictionary<string, int>();
        var counts = new ConcurrentBag<(int Steps, int Unplannable)>();
        SeedParallel.For(seeds, i =>
        {
            int seed = 500 + i * 13;
            var plan = RoutePlanner.Build(SeedLayout.FromSeed(RealMap, new DoorRandomizerOptions { Enabled = true, RoomFraction = fraction }, seed), Catalog.Value);
            Assert.True(plan.Playthrough.Completed, $"seed {seed}");
            var entered = plan.Playthrough.Events
                .Where(e => e.Kind == PlaythroughEventKind.Enter)
                .Select(e => plan.Layout.Map.GetRoom(e.Room)!.GameId)
                .ToList();
            Assert.Equal(entered, plan.RoomOrder());
            // A flag a door on the route needs has a step that sets it, before the door.
            var doorFlags = plan.Playthrough.Events
                .Where(e => e.Kind is PlaythroughEventKind.Enter or PlaythroughEventKind.NoReturn or PlaythroughEventKind.Drop)
                .SelectMany(e => e.Requirements)
                .Where(r => r.Kind == MapRequirementKind.Flag)
                .Select(r => r.Value)
                .Distinct();
            foreach (var flag in doorFlags)
                Assert.Contains(plan.Steps, s => s.Kind == RouteStepKind.Puzzle && s.Flag == flag);
            foreach (var step in plan.Steps)
            {
                if (step.Unplannable is string reason)
                {
                    Assert.False(string.IsNullOrWhiteSpace(reason));
                    reasons.AddOrUpdate(Normalize(step, reason), 1, (_, n) => n + 1);
                    continue;
                }
                var scene = Catalog.Value.Get(step.Room)!;
                if (step.IsDoor)
                    Assert.True(DoorPlanner.Plan(scene, scene.Doors.First(d => d.DoorId == step.Door)).IsPlayable, $"seed {seed}: {step}");
                else if (step.Kind == RouteStepKind.Pickup)
                    Assert.True(PickupPlanner.Plan(scene, step.LocationId!.Value).IsPlayable, $"seed {seed}: {step}");
            }
            counts.Add((plan.Steps.Count, plan.Steps.Count(s => s.Unplannable is not null)));
        });
        int steps = counts.Sum(c => c.Steps);
        int unplannable = counts.Sum(c => c.Unplannable);
        output.WriteLine($"{seeds} seeds ({fraction}): {steps} steps, {unplannable} unplannable, {counts.Count(c => c.Unplannable == 0)} seeds fully planned");
        foreach (var (reason, n) in reasons.OrderByDescending(x => x.Value))
            output.WriteLine($"{n,5}  {reason}");
        // Steps the bot can not play, with why. A puzzle that needs an item is one: the zone is in the
        // room data, but the bot does not drive the inventory menu.
        string[] expected = fraction == 1.0
            ? ["Puzzle ch06: puzzle chamber-sterilized: the bot can not use items from the inventory yet (ch06 item 96 at b[2])"]
            : [];
        Assert.Equal(expected, reasons.Keys.Order(StringComparer.Ordinal));
        // The planner always finds the room-data door for a map move.
        Assert.DoesNotContain(reasons.Keys, r => r.Contains("in the room data (map door", StringComparison.Ordinal));
    }

    private static string Normalize(RouteStep step, string reason) => $"{step.Kind} {step.Key}: {reason}";
}
