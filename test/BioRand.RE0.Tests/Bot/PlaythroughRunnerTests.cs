using IntelOrca.Biohazard.BioRand.RE0.Bot;
using IntelOrca.Biohazard.BioRand.RE0.Bot.Playthrough;
using Xunit.Abstractions;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests.Bot;

/// <summary>
/// The playthrough runner on the simulated game, with the seed 21249 route: the seed's door changes
/// are the simulator's redirects and the route's keys lie at their room data positions.
/// </summary>
public sealed class PlaythroughRunnerTests(ITestOutputHelper output) : IDisposable
{
    private readonly string _out = Path.Combine(Path.GetTempPath(), $"playthrough-{Guid.NewGuid():N}");

    private static RoomCatalog Catalog => RoutePlannerTests.Catalog.Value;

    private static readonly Lazy<RoutePlan> s_plan = new(RoutePlannerTests.Seed21249);

    public void Dispose()
    {
        if (Directory.Exists(_out))
            Directory.Delete(_out, recursive: true);
    }

    private static SimulatedGame SeedGame(RoutePlan plan, string room, int entry)
    {
        var game = new SimulatedGame(Catalog, room, entry);
        foreach (var door in plan.Layout.Doors)
        {
            var key = $"{door.Room}/{door.DoorId}";
            if (door.IsSealed)
                game.SealedDoors.Add(key);
            else
                game.Redirects[key] = (door.Target!, door.Entry!.Value);
        }
        foreach (var step in plan.Steps.Where(s => s.Kind == RouteStepKind.Pickup))
            game.AddPickup(step.Room, step.LocationId!.Value, step.ItemId);
        return game;
    }

    private PlaythroughRunner Runner(SimulatedGame game, RoutePlan plan, int fromStep = 0, WatchdogLimits? limits = null) =>
        new(game, Catalog, plan, new PlaythroughOptions
        {
            FromStep = fromStep,
            Limits = limits ?? new WatchdogLimits(),
            Clock = () => TimeSpan.Zero,
            Log = output.WriteLine,
        });

    /// <summary>
    /// The route stops at the one step the room data has no plan for (Microfilm A on sh01's raised
    /// floor); with the item taken by hand, <c>--from-step</c> plays the rest to the end room.
    /// </summary>
    [Fact]
    public async Task Seed21249_PlaysTheWholeRoute()
    {
        var plan = s_plan.Value;
        var game = SeedGame(plan, "sh13", 0);
        game.KeyDoors["pl17/1"] = 102;
        int blocked = plan.Steps.FindIndex(s => s.Location == "sh01/5");

        var report = await Runner(game, plan).RunAsync(_out);

        Assert.Equal(blocked, report.StoppedAt);
        Assert.All(report.Results.Take(blocked), r => Assert.Equal(StepOutcome.Pass, r.Outcome));
        Assert.Equal(StepOutcome.Unreachable, report.Results[^1].Outcome);
        Assert.StartsWith("unplannable:", report.Results[^1].Detail);
        Assert.Equal(PlaythroughReport.ExitFailed, report.ExitCode);
        Assert.Equal([96, 127], game.Bag);

        game.Bag.Add(99);
        var resumed = await Runner(game, plan, blocked + 1).RunAsync(_out);

        Assert.True(resumed.Completed, resumed.Summary);
        Assert.Equal(0, resumed.ExitCode);
        Assert.Equal(plan.Steps.Count - blocked - 1, resumed.Results.Count);
        Assert.Equal("pl18", game.Room.Id);
        Assert.Equal([96, 127, 99, 102, 100], game.Bag);
        Assert.Empty(game.Warps);
        Assert.Equal(0, game.Teleports);
        Assert.True(File.Exists(Path.Combine(_out, "playthrough.md")));
        Assert.True(File.Exists(Path.Combine(_out, "playthrough.json")));
    }

    [Fact]
    public async Task FromStep_ResumesWhereTheBotStands()
    {
        var plan = s_plan.Value;
        int from = plan.Steps.FindIndex(s => s.Kind == RouteStepKind.Pickup && s.Location == "pl17/2");
        var step = plan.Steps[from];
        var game = SeedGame(plan, step.Room, step.FromEntry!.Value);
        game.Bag.AddRange([96, 127, 99]);

        var report = await Runner(game, plan, from).RunAsync(_out);

        Assert.True(report.Completed, report.Summary);
        Assert.Equal(from, report.Results[0].Index);
        Assert.Equal("pl18", game.Room.Id);
    }

    [Fact]
    public async Task FromStep_WithoutTheKeys_SaysTheBagIsNotRestored()
    {
        var plan = s_plan.Value;
        int from = plan.Steps.FindIndex(s => s.Kind == RouteStepKind.UseKey);
        var step = plan.Steps[from];
        var game = SeedGame(plan, step.Room, step.FromEntry!.Value);

        var report = await Runner(game, plan, from).RunAsync(_out);

        Assert.Equal(StepOutcome.Error, report.Results[0].Outcome);
        Assert.Equal($"item 102, 127 is not in a bag (--from-step {from} does not restore the bag: take the route's earlier pickups first)", report.Results[0].Detail);
    }

    /// <summary>The hint is for every step from <c>--from-step</c> on, not only the first: a later key can be missing too.</summary>
    [Fact]
    public async Task FromStep_LaterUseKeyWithoutTheKey_SaysTheBagIsNotRestored()
    {
        var plan = s_plan.Value;
        int from = plan.Steps.FindIndex(s => s.Kind == RouteStepKind.Pickup && s.Location == "pl17/2");
        int useKey = plan.Steps.FindIndex(s => s.Kind == RouteStepKind.UseKey);
        Assert.True(useKey > from);
        var step = plan.Steps[from];
        var game = SeedGame(plan, step.Room, step.FromEntry!.Value);
        game.Bag.AddRange([96, 99]);

        var report = await Runner(game, plan, from).RunAsync(_out);

        Assert.Equal(useKey, report.StoppedAt);
        var result = report.Results[^1];
        Assert.Equal(StepOutcome.Error, result.Outcome);
        Assert.Equal($"item 127 is not in a bag (--from-step {from} does not restore the bag: take the route's earlier pickups first)", result.Detail);
    }

    [Fact]
    public async Task FromStep_InTheWrongRoom_IsAnError()
    {
        var plan = s_plan.Value;
        var game = SeedGame(plan, "sh08", 0);

        var report = await Runner(game, plan, 0).RunAsync(_out);

        Assert.Equal(0, report.StoppedAt);
        Assert.Equal(StepOutcome.Error, report.Results[0].Outcome);
        Assert.Contains("step 0 starts in sh13", report.Results[0].Detail);
        Assert.Equal(PlaythroughReport.ExitError, report.ExitCode);
    }

    [Fact]
    public async Task LoopingTakePrompt_EndsStuckWithADump()
    {
        var plan = s_plan.Value;
        var game = SeedGame(plan, "sh13", 0);
        game.ReopeningPickupPrompt = true;

        var report = await Runner(game, plan).RunAsync(_out);

        var pickup = plan.Steps.First(s => s.Kind == RouteStepKind.Pickup);
        Assert.Equal(pickup.Index, report.StoppedAt);
        var result = report.Results[^1];
        Assert.Equal(StepOutcome.Stuck, result.Outcome);
        Assert.Equal(PlaythroughReport.ExitStuck, report.ExitCode);
        Assert.Contains($"--from-step {pickup.Index}", report.Summary);
        Assert.NotNull(result.Dump);
        var dump = File.ReadAllText(Path.Combine(_out, result.Dump!));
        Assert.Contains("\"snapshots\"", dump);
        Assert.Contains("\"trace\"", dump);
        Assert.Contains("ch0e/0", dump);
        Assert.True(game.PickupPrompts < 40, $"{game.PickupPrompts} prompts");
    }

    [Fact]
    public async Task NeverClosingTakePrompt_EndsStuck()
    {
        var plan = s_plan.Value;
        var game = SeedGame(plan, "sh13", 0);
        game.NeverClosingMessages = true;

        var report = await Runner(game, plan, limits: new WatchdogLimits { NoProgressFrames = 600 }).RunAsync(_out);

        Assert.Equal(StepOutcome.Stuck, report.Results[^1].Outcome);
        Assert.Equal(RouteStepKind.Pickup, report.Results[^1].Kind);
    }

    [Fact]
    public async Task FullBag_IsAnError()
    {
        var plan = s_plan.Value;
        var game = SeedGame(plan, "sh13", 0);
        game.Bag.AddRange([1, 2, 3, 4, 5, 6]);

        var report = await Runner(game, plan).RunAsync(_out);

        var result = report.Results[^1];
        Assert.Equal(RouteStepKind.Pickup, result.Kind);
        Assert.Equal(StepOutcome.Error, result.Outcome);
        Assert.Contains("bag full", result.Detail);
        Assert.Equal(PlaythroughReport.ExitError, report.ExitCode);
    }

    [Fact]
    public async Task MissingPickup_IsUnreachable()
    {
        var plan = s_plan.Value;
        var game = SeedGame(plan, "sh13", 0);
        game.Pickups.RemoveAll(p => p.Room == "ch0e");
        game.AddPickup("sh08", 6, 6);

        var report = await Runner(game, plan).RunAsync(_out);

        var result = report.Results[^1];
        Assert.Equal(StepOutcome.Unreachable, result.Outcome);
        Assert.Equal(PlaythroughReport.ExitFailed, report.ExitCode);
    }

    [Fact]
    public async Task WrongDoorTarget_StopsTheRun()
    {
        var plan = s_plan.Value;
        var game = SeedGame(plan, "sh13", 0);
        game.Redirects["sh13/0"] = ("ch0f", 0);

        var report = await Runner(game, plan).RunAsync(_out);

        Assert.Equal(0, report.StoppedAt);
        Assert.Equal(StepOutcome.WrongTarget, report.Results[0].Outcome);
        Assert.Equal("ch0f:0", report.Results[0].Arrived);
    }

    [Fact]
    public async Task LongEventDuringAStep_IsNotStuck()
    {
        var plan = s_plan.Value;
        var game = SeedGame(plan, "sh13", 0);
        game.WalkEvents["sh13"] = 1500;

        var report = await Runner(game, plan, limits: new WatchdogLimits { NoProgressFrames = 300 }).RunAsync(_out);

        Assert.Equal(StepOutcome.Pass, report.Results[0].Outcome);
        Assert.True(game.CinematicFramesPlayed >= 1500);
        Assert.Equal(plan.Steps.FindIndex(s => s.Location == "sh01/5"), report.StoppedAt);
    }

    /// <summary>
    /// The route has Rebecca carry the keys for pl17's door; in the game they are in Billy's bag, so the
    /// door would not open for her. The step stops instead of walking up to the door.
    /// </summary>
    [Fact]
    public async Task KeyInThePartnersBag_IsAnError()
    {
        var plan = s_plan.Value;
        int from = plan.Steps.FindIndex(s => s.Kind == RouteStepKind.UseKey);
        var step = plan.Steps[from];
        var game = SeedGame(plan, step.Room, step.FromEntry!.Value);
        game.Bag.AddRange([96, 99]);
        game.BillyBag.AddRange(step.Needs);

        var report = await Runner(game, plan, from).RunAsync(_out);

        Assert.Equal(from, report.StoppedAt);
        Assert.Equal(StepOutcome.Error, report.Results[0].Outcome);
        Assert.Equal("item 102, 127 is in the partner's bag, not rebecca's", report.Results[0].Detail);
        Assert.Equal(step.Room, game.Room.Id);
    }

    [Fact]
    public async Task SwitchPartner_TakesControl()
    {
        var plan = s_plan.Value;
        var game = SeedGame(plan, "sh13", 0);
        var sweeper = new DoorSweeper(game, Catalog);
        await sweeper.RefreshAsync(default);

        var result = await sweeper.SwitchPartnerAsync("billy", default);

        Assert.Equal(StepOutcome.Pass, result.Outcome);
        Assert.Equal(1, game.Controlled);
        Assert.Equal("already billy", (await sweeper.SwitchPartnerAsync("billy", default)).Detail);
    }

    [Fact]
    public async Task Cli_Route_PrintsTheSteps()
    {
        Directory.CreateDirectory(_out);
        var spoiler = Path.Combine(_out, "spoiler.json");
        File.WriteAllText(spoiler, SeedLayoutTests.Spoiler(21249, 0.5));
        var stdout = new StringWriter();
        var stderr = new StringWriter();

        int code = await BotCli.RunAsync(["route", "--spoiler", spoiler, "--rooms-dir", DoorSweepTests.RoomsDirectory()], stdout, stderr);

        Assert.Equal(BotCli.ExitOk, code);
        Assert.Contains("start sh13:0, 43 steps, 1 unplannable", stdout.ToString());
        Assert.Contains("40: UseKey pl17/1 [102,127] -> pl20:0", stdout.ToString());

        code = await BotCli.RunAsync(["playthrough", "--rooms-dir", DoorSweepTests.RoomsDirectory()], stdout, stderr);
        Assert.Equal(BotCli.ExitUsage, code);
        Assert.Contains("playthrough needs --spoiler", stderr.ToString());
    }
}
