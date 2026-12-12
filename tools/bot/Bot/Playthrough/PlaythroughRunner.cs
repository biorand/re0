using System.Text.Json;
using IntelOrca.Biohazard.BioRand.RE0.BotChannel;

namespace IntelOrca.Biohazard.BioRand.RE0.Bot.Playthrough;

public sealed class PlaythroughOptions
{
    public int FromStep { get; init; }
    public WatchdogLimits Limits { get; init; } = new();
    public Func<TimeSpan>? Clock { get; init; }
    public string? Spoiler { get; init; }
    public int TraceTail { get; init; } = 400;
    public bool CheckControls { get; init; } = true;
    public Action<string>? Log { get; init; }
    public Action<string>? Trace { get; init; }
}

/// <summary>
/// Plays a <see cref="RoutePlan"/> in the game step by step, without warps, and stops at the first step
/// that does not pass. Each step runs under a <see cref="StepWatchdog"/>; a step that ends Stuck or with
/// an error leaves a dump next to the report.
/// </summary>
public sealed class PlaythroughRunner(IBotGame game, RoomCatalog catalog, RoutePlan plan, PlaythroughOptions? options = null)
{
    private readonly PlaythroughOptions _options = options ?? new PlaythroughOptions();
    private readonly Queue<string> _trace = new();

    public async Task<PlaythroughReport> RunAsync(string outDirectory, CancellationToken ct = default)
    {
        var steps = plan.Steps;
        var report = new PlaythroughReport { Spoiler = _options.Spoiler, TotalSteps = steps.Count, FromStep = _options.FromStep };
        if (_options.FromStep < 0 || _options.FromStep >= steps.Count)
            throw new ArgumentOutOfRangeException(nameof(options), $"--from-step must be 0..{steps.Count - 1}.");

        var sweeper = new DoorSweeper(game, catalog, new DoorSweepOptions
        {
            TeleportFallback = false,
            GiveDoorItems = false,
            CheckControls = _options.CheckControls,
            Log = _options.Log,
            Trace = Trace,
        });

        StepWatchdog? watchdog = null;
        for (int i = _options.FromStep; i < steps.Count; i++)
        {
            var step = steps[i];
            var result = new StepResult { Index = i, Kind = step.Kind, Step = step.Describe() };
            watchdog = new StepWatchdog(_options.Limits, _options.Clock);
            sweeper.Watchdog = watchdog;
            var clock = System.Diagnostics.Stopwatch.StartNew();
            try
            {
                if (i == _options.FromStep)
                    await StartAsync(sweeper, step, ct).ConfigureAwait(false);
                await RunStepAsync(sweeper, step, result, ct).ConfigureAwait(false);
            }
            catch (StepAbortException ex)
            {
                result.Outcome = ex.Outcome;
                result.Detail = Append(result.Detail, ex.Message);
                await TryReleaseAsync(ct).ConfigureAwait(false);
            }
            catch (Exception ex) when (ex is SweepAbortedException or IOException or EndOfStreamException or ObjectDisposedException or TimeoutException or BotChannelException)
            {
                result.Outcome = StepOutcome.Error;
                result.Detail = Append(result.Detail, $"bot channel: {ex.Message}");
            }
            catch (Exception ex) when (ex is not OperationCanceledException)
            {
                result.Outcome = StepOutcome.Error;
                result.Detail = Append(result.Detail, $"{ex.GetType().Name}: {ex.Message}");
                Trace($"step {i} threw {ex}");
                await TryReleaseAsync(ct).ConfigureAwait(false);
            }
            finally
            {
                sweeper.Watchdog = null;
            }
            result.Frames = watchdog.Frames;
            result.WallMs = (int)clock.ElapsedMilliseconds;
            result.Bags = BagText(sweeper.Last);
            report.Results.Add(result);
            Log($"{i}: {result.Step} -> {result.Outcome} {result.Arrived} {result.Detail}");
            if (result.Outcome != StepOutcome.Pass)
            {
                report.StoppedAt = i;
                result.Dump = WriteDump(outDirectory, step, result, watchdog);
                break;
            }
        }
        await TryReleaseAsync(ct).ConfigureAwait(false);
        report.Write(outDirectory);
        return report;
    }

    private async Task StartAsync(DoorSweeper sweeper, RouteStep step, CancellationToken ct)
    {
        var s = await sweeper.RefreshAsync(ct).ConfigureAwait(false);
        try
        {
            await game.SetInvincibleAsync(true, ct).ConfigureAwait(false);
        }
        catch (BotChannelException ex)
        {
            Log($"invincibility not set: {ex.Message}");
        }
        var scene = catalog.Get(s.GetSceneCode());
        var start = catalog.Get(step.Room);
        bool same = start is not null && (s.RoomId == start.RoomId
            || scene is not null && string.Equals(scene.CanonicalId, start.CanonicalId, StringComparison.OrdinalIgnoreCase));
        if (!same)
            throw new StepAbortException(StepOutcome.Error, $"the game is in {s.GetSceneCode()}:{s.EntryIndex}; step {step.Index} starts in {step.Room}");
    }

    private async Task RunStepAsync(DoorSweeper sweeper, RouteStep step, StepResult result, CancellationToken ct)
    {
        if (step.Unplannable is not null)
        {
            result.Outcome = StepOutcome.Unreachable;
            result.Detail = $"unplannable: {step.Unplannable}";
            return;
        }
        var missing = step.Needs.Where(item => DoorSweeper.CountInBags(sweeper.Last, item) == 0).ToList();
        if (missing.Count > 0)
        {
            result.Outcome = StepOutcome.Error;
            result.Detail = $"item {string.Join(", ", missing)} is not in a bag";
            if (_options.FromStep > 0 && step.Index >= _options.FromStep)
                result.Detail += $" (--from-step {_options.FromStep} does not restore the bag: take the route's earlier pickups first)";
            return;
        }
        // The route plans who carries each key (a SwitchPartner step before a key the partner carries);
        // the controlled character uses it, so a key in the other bag means the route and the game differ.
        var controlled = sweeper.Last.ControlledChar == 1 ? sweeper.Last.BillyBag : sweeper.Last.RebeccaBag;
        var partnerOnly = step.Needs.Where(item => !Holds(controlled, item)).ToList();
        if (partnerOnly.Count > 0)
        {
            result.Outcome = StepOutcome.Error;
            result.Detail = $"item {string.Join(", ", partnerOnly)} is in the partner's bag, not {(sweeper.Last.ControlledChar == 1 ? "billy" : "rebecca")}'s";
            return;
        }
        var room = catalog.Get(step.Room);
        switch (step.Kind)
        {
            case RouteStepKind.Walk:
            case RouteStepKind.UseKey:
            case RouteStepKind.NoReturn:
            {
                var door = room!.Doors.First(d => d.DoorId == step.Door);
                var expected = new ExpectedDoor(room, door, door.Target, door.TargetEntry, step.Target,
                    step.Target is null ? null : catalog.Get(step.Target)?.RoomId, step.TargetEntry,
                    Sealed: false, Randomized: !string.Equals(door.Target, step.Target, StringComparison.OrdinalIgnoreCase) || door.TargetEntry != step.TargetEntry);
                if (step.Character == "both" && (sweeper.Last.RebeccaUnit.Present == 0 || sweeper.Last.BillyUnit.Present == 0))
                    result.Detail = Append(result.Detail, "door needs both characters and the partner is not in the room");
                var door2 = await sweeper.WalkDoorAsync(expected, ct).ConfigureAwait(false);
                result.Arrived = door2.Arrived;
                result.Outcome = door2.Outcome switch
                {
                    DoorOutcome.Pass => StepOutcome.Pass,
                    DoorOutcome.WrongTarget or DoorOutcome.WrongEntry => StepOutcome.WrongTarget,
                    DoorOutcome.Softlock => StepOutcome.Stuck,
                    DoorOutcome.Error => door2.Stuck ? StepOutcome.Stuck : StepOutcome.Error,
                    _ => StepOutcome.Unreachable,
                };
                result.Detail = Append(result.Detail, $"{door2.Outcome}{(door2.Detail.Length > 0 ? $": {door2.Detail}" : "")}");
                if (result.Outcome == StepOutcome.Pass)
                {
                    var kept = step.BagRemove.Where(item => DoorSweeper.CountInBags(sweeper.Last, item) > 0).ToList();
                    if (kept.Count > 0)
                        result.Detail = Append(result.Detail, $"item {string.Join(", ", kept)} still in a bag after the door");
                }
                break;
            }
            case RouteStepKind.Pickup:
            {
                var r = await sweeper.PickUpAsync(room!, step.LocationId ?? -1, step.ItemId, ct).ConfigureAwait(false);
                result.Outcome = r.Outcome;
                result.Detail = Append(result.Detail, r.Detail);
                break;
            }
            case RouteStepKind.SwitchPartner:
            {
                await sweeper.RefreshAsync(ct).ConfigureAwait(false);
                var r = await sweeper.SwitchPartnerAsync(step.Character ?? "rebecca", ct).ConfigureAwait(false);
                result.Outcome = r.Outcome;
                result.Detail = Append(result.Detail, r.Detail);
                break;
            }
            case RouteStepKind.Puzzle:
            {
                // The room data has the zone (UseItemPlanner); using an item takes the inventory menu.
                var plan = UseItemPlanner.Plan(room!, step.Needs[0]);
                result.Outcome = StepOutcome.Unreachable;
                result.Detail = Append(result.Detail, $"the bot can not use items from the inventory yet (item {step.Needs[0]} at zone b[{plan.Zone?.Index}])");
                break;
            }
            default:
                result.Outcome = StepOutcome.Unreachable;
                result.Detail = $"the bot has no action for {step.Kind}";
                break;
        }
    }

    private string WriteDump(string directory, RouteStep step, StepResult result, StepWatchdog watchdog)
    {
        Directory.CreateDirectory(directory);
        var name = $"playthrough-dump-{step.Index:000}.json";
        var json = JsonSerializer.Serialize(new
        {
            step,
            result = new { result.Outcome, result.Detail, result.Arrived, result.Frames, result.WallMs, result.Bags },
            resume = $"--from-step {step.Index}",
            watchdog = new { watchdog.Frames, watchdog.IdleFrames, watchdog.PausedFrames, watchdog.Presses },
            snapshots = watchdog.Tail,
            trace = _trace,
        }, RouteStep.JsonOptions);
        File.WriteAllText(Path.Combine(directory, name), json);
        return name;
    }

    private void Trace(string line)
    {
        _trace.Enqueue(line);
        while (_trace.Count > _options.TraceTail)
            _trace.Dequeue();
        _options.Trace?.Invoke(line);
    }

    private async Task TryReleaseAsync(CancellationToken ct)
    {
        try
        {
            await game.ReleaseAsync(ct).ConfigureAwait(false);
        }
        catch (Exception ex) when (ex is IOException or ObjectDisposedException or BotChannelException)
        {
        }
    }

    private static bool Holds(in BotBagState bag, int itemId)
    {
        for (int i = 0; i < BotProtocolConstants.BagSlotCount; i++)
        {
            if (bag.GetSlot(i).ItemId == itemId)
                return true;
        }
        return false;
    }

    private static string BagText(in BotSnapshot s)
    {
        static string One(in BotBagState bag)
        {
            var items = new List<string>();
            for (int i = 0; i < BotProtocolConstants.BagSlotCount; i++)
            {
                var slot = bag.GetSlot(i);
                if (slot.ItemId != 0)
                    items.Add($"{slot.ItemId}x{slot.Count}");
            }
            return string.Join(",", items);
        }
        return $"rebecca [{One(s.RebeccaBag)}] billy [{One(s.BillyBag)}]";
    }

    private static string Append(string detail, string text) => string.IsNullOrEmpty(detail) ? text : $"{detail}; {text}";

    private void Log(string message) => _options.Log?.Invoke(message);
}
