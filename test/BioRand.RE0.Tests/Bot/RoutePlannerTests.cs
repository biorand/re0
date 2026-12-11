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

        // Every step starts where the step before it ends.
        for (int i = 1; i < plan.Steps.Count; i++)
        {
            var previous = plan.Steps[i - 1];
            var expectedRoom = previous.Kind == RouteStepKind.Pickup ? previous.Room : previous.Target;
            Assert.Equal(expectedRoom, plan.Steps[i].Room);
        }
        // Each pickup comes before the key is needed.
        int keyStep = plan.Steps.IndexOf(useKey);
        Assert.All(useKey.Needs, item => Assert.Contains(plan.Steps.Take(keyStep), s => s.Kind == RouteStepKind.Pickup && s.ItemId == item));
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
        // Steps the room data can not plan, with why. None are left on these seeds.
        string[] expected = [];
        Assert.Equal(expected, reasons.Keys.Order(StringComparer.Ordinal));
        // The planner always finds the room-data door for a map move.
        Assert.DoesNotContain(reasons.Keys, r => r.Contains("in the room data (map door", StringComparison.Ordinal));
    }

    private static string Normalize(RouteStep step, string reason) => $"{step.Kind} {step.Key}: {reason}";
}
