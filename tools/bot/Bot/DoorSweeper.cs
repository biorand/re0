using System.Numerics;
using IntelOrca.Biohazard.BioRand.RE0.BotChannel;

namespace IntelOrca.Biohazard.BioRand.RE0.Bot;

public sealed class DoorSweepOptions
{
    public uint WaitTimeoutMs { get; init; } = 5000;
    public int PlayableTimeoutFrames { get; init; } = 900;
    public int NavigateFrameBudget { get; init; } = 2400;
    public int InteractWaitFrames { get; init; } = 30;
    public int TransitionTimeoutFrames { get; init; } = 1800;
    public int StableFrames { get; init; } = 5;
    public int SettleTimeoutFrames { get; init; } = 1200;
    public int MaxWaitFrames { get; init; } = 7200;
    public int MaxMessagePresses { get; init; } = 24;
    public float WaypointRadius { get; init; } = 14f;
    public float SpawnTolerance { get; init; } = 60f;
    public float ArrivalTolerance { get; init; } = 80f;
    public bool TeleportFallback { get; init; } = true;
    public int MaxRecoveries { get; init; } = 3;
    public bool CheckControls { get; init; } = true;
    public bool GiveDoorItems { get; init; } = true;
    public bool Run { get; init; } = true;
    public bool FarthestEntryFirst { get; init; }
    public float WalkApproachDistance { get; init; } = 70f;
    public IRouteProvider Routes { get; init; } = GridRouteProvider.Instance;
    public Action<string>? Log { get; init; }
    public Action<string>? Trace { get; init; }
}

public class SweepAbortedException(string message) : Exception(message);

public sealed class RestartNeededException(string message) : SweepAbortedException(message);

// No frame within WaitTimeoutMs: the game froze or closed. Recorded like a crash, so the door gets a second attempt.
public sealed class GameFrozenException(string message) : SweepAbortedException(message);

// The control-type check failed (CheckControlsAsync): the door is not run, and the launch ends.
public sealed class ControlTypeException(string message) : SweepAbortedException(message);

public sealed class DoorStuckException(string message) : Exception(message);

public sealed partial class DoorSweeper
{
    private const int StuckWindowFrames = 60;
    private const float StuckDistance = 6f;
    private const int MaxModalPresses = 4;
    private const int TurnProbeFrames = 30;
    private const int MaxEntryTries = 3;
    private const int MaxNoControlDoors = 3;
    private const int SettleQuietFrames = 60;
    private const int TapFrames = 2;
    private const int MessageQuietFrames = 15;
    private const int ControlRetryFrames = 10;
    private const int MessagePressGapFrames = 6;
    private const int MaxUnreadyMessageFrames = 60;

    private readonly IBotGame _game;
    private readonly RoomCatalog _catalog;
    private readonly DoorSweepOptions _options;
    private BotSnapshot _last;
    private bool _controlsChecked;
    private BotKeys _lastKeys;
    private DoorSweepResult? _current;
    private int _noControlStreak;
    private int _pausedMessagePresses;
    private int _unreadyMessageFrames;
    private int _skipsAtDoorPress;
    private bool _pressedEventMessage;
    private IReadOnlyList<ExpectedDoor> _doors = [];

    public DoorSweeper(IBotGame game, RoomCatalog catalog, DoorSweepOptions? options = null)
    {
        _game = game;
        _catalog = catalog;
        _options = options ?? new DoorSweepOptions();
    }

    public async Task<DoorSweepReport> RunAsync(IReadOnlyList<ExpectedDoor> doors, CancellationToken cancellationToken = default)
    {
        _doors = doors;
        var results = new List<DoorSweepResult>();
        string? abortReason = null;
        try
        {
            _last = await _game.GetSnapshotAsync(cancellationToken).ConfigureAwait(false);
            await TrySetInvincibleAsync(cancellationToken).ConfigureAwait(false);
        }
        catch (Exception ex) when (IsChannelFailure(ex))
        {
            abortReason = $"bot channel failed before the sweep: {ex.Message}";
        }

        foreach (var door in doors)
        {
            if (abortReason is not null)
            {
                var notRun = NewResult(door);
                notRun.Outcome = DoorOutcome.Skipped;
                notRun.Detail = DoorSweepResult.NotRunDetail;
                results.Add(notRun);
                continue;
            }
            DoorSweepResult result;
            try
            {
                result = await SweepDoorAsync(door, cancellationToken).ConfigureAwait(false);
            }
            catch (SweepAbortedException ex) when (ex is RestartNeededException or ControlTypeException)
            {
                result = NewResult(door);
                result.Outcome = DoorOutcome.Skipped;
                result.Detail = DoorSweepResult.NotRunDetail;
                abortReason = ex.Message;
            }
            catch (GameFrozenException ex)
            {
                result = NewResult(door);
                result.Outcome = DoorOutcome.Error;
                result.Detail = $"{DoorSweepResult.FrozenDetail} ({ex.Message})";
                abortReason = $"{ex.Message} at {door.Key}";
            }
            catch (SweepAbortedException ex)
            {
                result = NewResult(door);
                result.Outcome = DoorOutcome.Error;
                result.Detail = ex.Message;
                abortReason = ex.Message;
            }
            catch (Exception ex) when (IsChannelFailure(ex))
            {
                result = NewResult(door);
                result.Outcome = DoorOutcome.Error;
                result.Detail = $"{DoorSweepResult.CrashDetail} (bot channel: {ex.Message})";
                abortReason = $"bot channel failed at {door.Key} (did the game exit?)";
            }
            results.Add(result);
            Log($"{result.Key} -> {result.Outcome} {result.Arrived} {result.Detail}");
            if (abortReason is null && result.LostControl)
                abortReason = $"no control after arriving through {result.Key}; the game needs a restart";

            if (abortReason is null && (result.Outcome == DoorOutcome.Softlock || result.Stuck))
            {
                try
                {
                    if (await WaitPlayableAsync(_ => true, WaitLimit.Fixed(_options.PlayableTimeoutFrames), cancellationToken).ConfigureAwait(false) is null)
                        abortReason = $"the game stayed unplayable after {result.Key}";
                }
                catch (Exception ex) when (IsChannelFailure(ex) || ex is GameFrozenException)
                {
                    abortReason = $"bot channel failed after {result.Key}: {ex.Message}";
                }
            }
        }

        try
        {
            await _game.ReleaseAsync(cancellationToken).ConfigureAwait(false);
        }
        catch (Exception ex) when (IsChannelFailure(ex))
        {
        }
        return new DoorSweepReport(results, abortReason);
    }

    private async Task<DoorSweepResult> SweepDoorAsync(ExpectedDoor expected, CancellationToken ct)
    {
        var result = NewResult(expected);
        uint startFrame = _last.FrameNumber;
        var clock = System.Diagnostics.Stopwatch.StartNew();
        _current = result;
        _pausedMessagePresses = 0;
        _unreadyMessageFrames = 0;
        try
        {
            await SweepDoorCoreAsync(expected, result, ct).ConfigureAwait(false);
        }
        catch (DoorStuckException ex)
        {
            result.Outcome = DoorOutcome.Error;
            result.Stuck = true;
            result.Detail = AppendDetail(result.Detail, $"stuck: {ex.Message}");
            await _game.ReleaseAsync(ct).ConfigureAwait(false);
        }
        finally
        {
            _current = null;
            result.Frames = (int)(_last.FrameNumber - startFrame);
            result.WallMs = (int)clock.ElapsedMilliseconds;
        }
        return result;
    }

    private async Task SweepDoorCoreAsync(ExpectedDoor expected, DoorSweepResult result, CancellationToken ct)
    {
        var room = expected.Room;
        var plan = DoorPlanner.Plan(room, expected.Door);
        result.Binding = plan.Binding?.CondName ?? "";
        if (!plan.IsPlayable)
        {
            result.Outcome = DoorOutcome.Skipped;
            result.Detail = plan.Problem ?? "no plan";
            return;
        }
        if (!CanControlCharacter(expected.Door.Character))
        {
            result.Outcome = DoorOutcome.Skipped;
            result.Detail = $"door is for character '{expected.Door.Character}'";
            return;
        }

        var (arrived, entryIndex, warpFailed) = await WarpIntoControlAsync(room, plan, result, ct).ConfigureAwait(false);
        if (arrived is null)
        {
            result.Outcome = warpFailed ? DoorOutcome.Error : DoorOutcome.Unreachable;
            return;
        }

        var scene = SceneMap(arrived.Value, room);
        result.Scene = scene.Id;
        if (!ReferenceEquals(scene, room))
        {
            var door = scene.Doors.FirstOrDefault(d => d.DoorId == expected.Door.DoorId) ?? expected.Door;
            plan = DoorPlanner.Plan(scene, door);
            if (!plan.IsPlayable)
            {
                result.Outcome = DoorOutcome.Skipped;
                result.Detail = $"variant {scene.Id}: {plan.Problem}";
                return;
            }
        }

        if (scene.GetEntry(entryIndex) is { Pos: not null } spawnEntry)
        {
            var local = scene.ToLocal(arrived.Value.ControlledUnit().StagePosition());
            result.SpawnError = Round(DistanceXZ(local, spawnEntry.Position));
            if (result.SpawnError > _options.SpawnTolerance)
                Log($"{expected.Key}: spawn {local} is {result.SpawnError} from entry {entryIndex} {spawnEntry.Position}");
        }

        if (_options.CheckControls && !_controlsChecked)
        {
            await CheckControlsAsync(ct).ConfigureAwait(false);
            _controlsChecked = true;
        }

        await GiveDoorItemsAsync(plan.Door, result, ct).ConfigureAwait(false);
        await WalkThroughDoorAsync(expected, plan, scene, result, ct).ConfigureAwait(false);
    }

    /// <summary>
    /// Walks from where the player stands in <paramref name="scene"/> to the door, goes through it and
    /// checks where it leads.
    /// </summary>
    private async Task WalkThroughDoorAsync(ExpectedDoor expected, DoorPlan plan, RoomMap scene, DoorSweepResult result, CancellationToken ct)
    {
        var grid = new WalkGrid(scene.Floor);
        var nav = await NavigateAsync(plan.ToNavGoal(), grid, scene, result, ct).ConfigureAwait(false);
        if (nav == NavResult.Stuck)
        {
            result.Outcome = DoorOutcome.Softlock;
            return;
        }
        if (nav == NavResult.Failed)
        {
            if (!_options.TeleportFallback)
            {
                result.Outcome = DoorOutcome.Unreachable;
                result.Detail = AppendDetail(result.Detail, "steering did not reach the door");
                return;
            }
            // Moving the player while an event script runs is untested in the game.
            if (!_last.IsPlayable())
            {
                result.Outcome = DoorOutcome.Unreachable;
                result.Detail = AppendDetail(result.Detail, "no teleport during an event");
                return;
            }
            await TeleportToGoalAsync(plan, grid, scene, ct).ConfigureAwait(false);
            result.Teleported = true;
        }

        _skipsAtDoorPress = result.SkipPresses;
        var response = nav == NavResult.Transitioned
            ? DoorResponse.Transition
            : await InteractAsync(plan, scene, result, expected.Sealed && !GivesDoorItems(plan.Door), ct).ConfigureAwait(false);
        if (response == DoorResponse.Stuck)
        {
            result.Outcome = DoorOutcome.Softlock;
            return;
        }
        if (response != DoorResponse.Transition)
        {
            if (expected.Sealed && response == DoorResponse.Message && OwnLock(plan.Door) is { } ownLock)
            {
                result.Outcome = DoorOutcome.Ambiguous;
                result.Detail = AppendDetail(result.Detail, $"sealed not verified: a message and no transition, which the door's own lock ({ownLock}) gives too");
            }
            else if (expected.Sealed && response == DoorResponse.Message)
            {
                result.Outcome = DoorOutcome.Pass;
                result.Detail = AppendDetail(result.Detail, "sealed: a message and no transition");
            }
            else if (plan.IsZoneOutOfReach)
            {
                result.Outcome = DoorOutcome.Unreachable;
                result.Detail = AppendDetail(result.Detail, $"no transition; the door zone is {plan.ApproachGap:0} units from the nearest walkable cell");
            }
            else
            {
                result.Outcome = DoorOutcome.NoTransition;
                result.Detail = AppendDetail(result.Detail, expected.Sealed
                    ? "sealed not verified: no trigger answered the press"
                    : expected.Door.HasRequirements
                        ? "no transition (door has key/item/flag requirements)"
                        : "no transition");
            }
            if (!await RegainControlAsync(result, ct).ConfigureAwait(false))
                result.Detail = AppendDetail(result.Detail, "still no control after the door attempt");
            return;
        }

        int sourceRoom = scene.RoomId;
        BotSnapshot? spawn = null;
        void Capture(in BotSnapshot s)
        {
            if (spawn is null && IsKnownScene(s) && (s.RoomId != sourceRoom || !s.IsTransitioning()))
                spawn = s;
        }
        if (_last.RoomId != sourceRoom)
            Capture(_last);
        var arrival = WaitLimit.EventAware(_options.TransitionTimeoutFrames, _options.MaxWaitFrames);
        var landed = await WaitPlayableAsync(s =>
        {
            Capture(s);
            return true;
        }, arrival, ct).ConfigureAwait(false);
        if (landed is null)
        {
            result.Outcome = DoorOutcome.Softlock;
            result.Detail = AppendDetail(result.Detail, DescribeExpiry(arrival, "not playable", "the door"));
            result.Arrived = $"{_last.GetSceneCode()}:{_last.EntryIndex}";
            return;
        }
        Verify(expected, landed.Value, spawn?.RoomId == landed.Value.RoomId ? spawn.Value : landed.Value, result);
        await SettleAfterArrivalAsync(arrival, result, ct).ConfigureAwait(false);
    }

    private async Task SettleAfterArrivalAsync(WaitLimit arrival, DoorSweepResult result, CancellationToken ct)
    {
        var limit = WaitLimit.EventAware(_options.SettleTimeoutFrames, _options.MaxWaitFrames);
        limit.CarryEventFrom(arrival);
        while (!limit.Expired(_last))
        {
            if (!_last.IsPlayable())
            {
                if (!await SkipInterruptionAsync(ct).ConfigureAwait(false))
                    await NextAsync(1, ct).ConfigureAwait(false);
                continue;
            }
            if (await CanTurnAsync(ct).ConfigureAwait(false))
            {
                uint waited = _last.FrameNumber - limit.Start;
                int skips = result.SkipPresses - _skipsAtDoorPress;
                if (skips > 0 || waited > SettleQuietFrames)
                    result.Detail = AppendDetail(result.Detail, $"control returned {waited} frames after arrival{(skips > 0 ? $" after {skips} skip presses" : "")}");
                return;
            }
            if (!_last.IsPlayable())
                continue;
            await TapAsync(BotKeys.Cancel, ct).ConfigureAwait(false);
            await NextAsync(ControlRetryFrames, ct).ConfigureAwait(false);
        }
        result.Detail = AppendDetail(result.Detail, DescribeExpiry(limit, "no control", "arrival"));
        result.LostControl = true;
        if (!result.IsFailure)
            result.Outcome = DoorOutcome.Softlock;
    }

    private bool IsKnownScene(in BotSnapshot s) =>
        _catalog.GetCanonical(s.RoomId) is not null || _catalog.Get(s.GetSceneCode())?.RoomId == s.RoomId;

    private string? OwnLock(RoomDoor door)
    {
        if (door.FlagsRead.Count > 0)
            return "flags";
        return !_options.GiveDoorItems && (door.Keys.Count > 0 || door.ItemsChecked.Count > 0) ? "key items not given" : null;
    }

    private void Verify(ExpectedDoor expected, BotSnapshot landed, BotSnapshot spawn, DoorSweepResult result)
    {
        string sceneCode = landed.GetSceneCode();
        result.Arrived = $"{sceneCode}:{landed.EntryIndex}";
        if (expected.Sealed)
        {
            result.Outcome = DoorOutcome.WrongTarget;
            result.Detail = AppendDetail(result.Detail, "sealed door led somewhere");
            return;
        }
        var arrivedScene = _catalog.Get(sceneCode);
        string arrivedCanonical = arrivedScene?.CanonicalId ?? sceneCode;
        bool roomOk = string.Equals(arrivedCanonical, expected.Target, StringComparison.OrdinalIgnoreCase)
            || string.Equals(sceneCode, expected.Target, StringComparison.OrdinalIgnoreCase)
            || (expected.TargetRoomId is int id && landed.RoomId == id);
        if (!roomOk && SharedTriggerSibling(expected, arrivedCanonical, landed.EntryIndex) is { } sibling)
        {
            result.Outcome = DoorOutcome.Ambiguous;
            result.Detail = AppendDetail(result.Detail, $"trigger zone shared with door {sibling.DoorId}, which leads to {result.Arrived}");
            return;
        }
        if (!roomOk)
        {
            result.Outcome = DoorOutcome.WrongTarget;
            result.Detail = AppendDetail(result.Detail, $"expected {expected.ExpectedText}, arrived {result.Arrived}");
            return;
        }
        if (expected.TargetEntry is int entry && landed.EntryIndex != entry)
        {
            result.Outcome = DoorOutcome.WrongEntry;
            result.Detail = AppendDetail(result.Detail, $"expected entry {entry}, arrived {result.Arrived}");
            return;
        }
        if (arrivedScene?.GetEntry(landed.EntryIndex) is { Pos: not null } e)
        {
            var local = arrivedScene.ToLocal(spawn.ControlledUnit().StagePosition());
            result.ArrivalError = Round(DistanceXZ(local, e.Position));
            if (result.ArrivalError > _options.ArrivalTolerance)
            {
                result.Outcome = DoorOutcome.WrongEntry;
                result.Detail = AppendDetail(result.Detail, $"arrived {result.ArrivalError} units from entry {landed.EntryIndex}");
                return;
            }
        }
        result.Outcome = DoorOutcome.Pass;
    }

    private RoomDoor? SharedTriggerSibling(ExpectedDoor expected, string arrivedRoom, int arrivedEntry)
    {
        var zones = expected.Door.Bindings.Select(b => (b.ZoneLayer, b.Zone)).ToHashSet();
        foreach (var other in expected.Room.Doors.Where(d => d.DoorId != expected.Door.DoorId))
        {
            if (!other.Bindings.Any(b => zones.Contains((b.ZoneLayer, b.Zone))))
                continue;
            var planned = _doors.FirstOrDefault(d => d.Room == expected.Room && d.Door.DoorId == other.DoorId);
            string? target = planned is null ? other.Target : planned.Target;
            int? entry = planned is null ? other.TargetEntry : planned.TargetEntry;
            if (string.Equals(target, arrivedRoom, StringComparison.OrdinalIgnoreCase) && entry == arrivedEntry)
                return other;
        }
        return null;
    }

    private enum DoorResponse
    {
        None,
        Message,
        Transition,
        Stuck,
    }

    private enum NavResult
    {
        Arrived,
        Transitioned,
        Failed,
        Stuck,
    }

    /// <summary>
    /// Whether the player stands on a goal cell of the goal's floor level: a player on a balcony above a
    /// ground goal cell has the same XZ but is not there.
    /// </summary>
    internal static bool IsAtGoal(NavGoal goal, WalkGrid grid, Vector2 position, float y)
    {
        var cell = grid.CellOf(position);
        return goal.Goals.Contains(cell)
            && Vector2.Distance(position, grid.CenterOf(cell)) <= grid.CellSize * 0.6f
            && (grid.LevelCount == 0 || grid.NearestLevel(y) == goal.Level);
    }

    private async Task<NavResult> NavigateAsync(NavGoal goal, WalkGrid grid, RoomMap scene, DoorSweepResult result, CancellationToken ct)
    {
        int budget = _options.NavigateFrameBudget;
        uint start = _last.FrameNumber;
        int recoveries = 0;
        IReadOnlyList<Vector2>? waypoints = null;
        int index = 0;
        var windowStart = LocalXZ(scene);
        uint windowFrame = _last.FrameNumber;
        bool forwardInWindow = false;
        int turnSign = 1;
        int eventFrames = 0;

        while (_last.FrameNumber - start < budget)
        {
            if (_last.IsTransitioning())
                return NavResult.Transitioned;
            if (!_last.IsPlayable())
            {
                int roomBefore = _last.RoomId;
                int cinematicBefore = result.CinematicFrames;
                int eventFramesLeft = _options.MaxWaitFrames - eventFrames;
                var limit = WaitLimit.EventAware(_options.PlayableTimeoutFrames, _options.MaxWaitFrames,
                    () => result.CinematicFrames - cinematicBefore > eventFramesLeft);
                if (await WaitPlayableAsync(_ => true, limit, ct).ConfigureAwait(false) is null)
                {
                    if (_last.IsTransitioning() || _last.RoomId != roomBefore && !_last.IsCinematic())
                        return NavResult.Transitioned;
                    if (limit.EventCapReached)
                    {
                        result.Detail = AppendDetail(result.Detail, $"event time cap of {_options.MaxWaitFrames} frames reached during the walk");
                        return NavResult.Failed;
                    }
                    result.Detail = AppendDetail(result.Detail, DescribeExpiry(limit, "not playable", "the walk was interrupted"));
                    return NavResult.Stuck;
                }
                if (_last.RoomId != roomBefore)
                    return NavResult.Transitioned;
                int cinematic = result.CinematicFrames - cinematicBefore;
                if (cinematic > 0)
                {
                    eventFrames += cinematic;
                    start += (uint)cinematic;
                    windowStart = LocalXZ(scene);
                    windowFrame = _last.FrameNumber;
                    forwardInWindow = false;
                }
                waypoints = null;
                continue;
            }

            var position = LocalXZ(scene);
            if (IsAtGoal(goal, grid, position, scene.ToLocal(_last.ControlledUnit().StagePosition()).Y))
                return NavResult.Arrived;

            if (waypoints is null)
            {
                var key = new RouteKey(scene.Id, result.FromEntry ?? -1, goal.Name);
                var route = _options.Routes.Plan(new RouteRequest(key, scene, grid, goal, position, scene.ToLocal(_last.ControlledUnit().StagePosition()).Y));
                if (route is null)
                {
                    result.Detail = AppendDetail(result.Detail, $"no path from ({position.X:0},{position.Y:0})");
                    return NavResult.Failed;
                }
                waypoints = route.Waypoints;
                index = 0;
                if (result.PathLength == 0)
                {
                    result.PathLength = Round(route.Length);
                    result.GridPathLength = Round(route.GridLength);
                }
            }

            while (index < waypoints.Count - 1 && Vector2.Distance(position, waypoints[index]) <= _options.WaypointRadius)
                index++;
            var target = waypoints[index];
            bool last = index == waypoints.Count - 1;
            bool allowRun = _options.Run && (!last || Vector2.Distance(position, target) > _options.WalkApproachDistance);
            var command = TankSteering.Steer(position, _last.ControlledUnit().Yaw, target, last ? 6f : _options.WaypointRadius, Model, allowRun, _lastKeys);
            if (command.IsIdle)
            {
                if (last)
                    return NavResult.Arrived;
                index++;
                continue;
            }
            forwardInWindow |= (command.Keys & BotKeys.Forward) != 0;
            await StepAsync(command, ct).ConfigureAwait(false);
            var moved = LocalXZ(scene);
            result.Travelled = Round(result.Travelled + Vector2.Distance(position, moved));
            result.NavFrames = (int)(_last.FrameNumber - start);

            if (_last.FrameNumber - windowFrame >= StuckWindowFrames)
            {
                var now = LocalXZ(scene);
                if (forwardInWindow && Vector2.Distance(now, windowStart) < StuckDistance)
                {
                    recoveries++;
                    result.Recoveries = recoveries;
                    if (recoveries > _options.MaxRecoveries)
                    {
                        result.Detail = AppendDetail(result.Detail, $"stuck at ({now.X:0},{now.Y:0})");
                        return NavResult.Failed;
                    }
                    await RecoverAsync(turnSign, ct).ConfigureAwait(false);
                    turnSign = -turnSign;
                    waypoints = null;
                }
                windowStart = LocalXZ(scene);
                windowFrame = _last.FrameNumber;
                forwardInWindow = false;
            }
        }
        result.Detail = AppendDetail(result.Detail, $"navigation budget of {budget} frames used up");
        return NavResult.Failed;
    }

    private async Task RecoverAsync(int turnSign, CancellationToken ct)
    {
        await StepAsync(BotKeys.Back, 15, ct).ConfigureAwait(false);
        await StepAsync(turnSign > 0 ? BotKeys.TurnLeft : BotKeys.TurnRight, 30, ct).ConfigureAwait(false);
        await StepAsync(BotKeys.Forward, 20, ct).ConfigureAwait(false);
    }

    private async Task TeleportToGoalAsync(DoorPlan plan, WalkGrid grid, RoomMap scene, CancellationToken ct)
    {
        var zoneCenter = new Vector2(plan.Zone!.Center[0], plan.Zone.Center[2]);
        var goal = plan.Goals.OrderBy(c => plan.Zone.Bounds.DistanceXZ(grid.CenterOf(c))).ThenBy(c => c.Z).ThenBy(c => c.X).First();
        var xz = grid.CenterOf(goal);
        var local = new Vector3(xz.X, grid.LevelY(plan.Level), xz.Y);
        float yaw = TankSteering.HeadingTo(xz, plan.Interaction == DoorInteraction.WalkIn ? zoneCenter : plan.Zone.Bounds.ClosestPointXZ(xz));
        await _game.TeleportAsync(scene.ToStage(local), yaw, ct).ConfigureAwait(false);
        await NextAsync(10, ct).ConfigureAwait(false);
    }

    private bool GivesDoorItems(RoomDoor door) => _options.GiveDoorItems && (door.Keys.Count > 0 || door.ItemsChecked.Count > 0);

    private async Task GiveDoorItemsAsync(RoomDoor door, DoorSweepResult result, CancellationToken ct)
    {
        if (!GivesDoorItems(door))
            return;
        var items = door.Keys.Concat(door.ItemsChecked).Distinct().ToList();
        await _game.ClearBagAsync(ct).ConfigureAwait(false);
        foreach (var item in items)
            await _game.GiveItemAsync(item, 1, ct).ConfigureAwait(false);
        await NextAsync(4, ct).ConfigureAwait(false);
        result.Detail = AppendDetail(result.Detail, $"gave item {string.Join(", ", items)}");
    }

    private async Task<DoorResponse> InteractAsync(DoorPlan plan, RoomMap scene, DoorSweepResult result, bool stopAtMessage, CancellationToken ct)
    {
        if (plan.Interaction == DoorInteraction.WalkIn)
        {
            var center = new Vector2(plan.Zone!.Center[0], plan.Zone.Center[2]);
            _skipsAtDoorPress = result.SkipPresses;
            uint start = _last.FrameNumber;
            while (_last.FrameNumber - start < 300)
            {
                if (_last.IsTransitioning() || _last.RoomId != scene.RoomId && _last.RoomId >= 0)
                    return DoorResponse.Transition;
                var command = TankSteering.Steer(LocalXZ(scene), _last.ControlledUnit().Yaw, center, 4f, Model, allowRun: false, _lastKeys);
                if (command.IsIdle)
                    await StepAsync(BotKeys.Forward, 4, ct).ConfigureAwait(false);
                else
                    await StepAsync(command with { Frames = Math.Max(command.Frames, 4) }, ct).ConfigureAwait(false);
            }
            return await WaitTransitionStartAsync(scene.RoomId, _options.InteractWaitFrames, result, ct).ConfigureAwait(false);
        }

        bool message = false;
        for (int attempt = 0; attempt < 3; attempt++)
        {
            var position = LocalXZ(scene);
            var face = attempt == 1
                ? new Vector2(plan.Zone!.Center[0], plan.Zone.Center[2])
                : plan.FacePoint(position);
            await FaceAsync(scene, face, ct).ConfigureAwait(false);
            if (attempt < 2)
                await StepAsync(BotKeys.Forward, attempt == 0 ? 12 : 20, ct).ConfigureAwait(false);
            else
                await StepAsync(BotKeys.Back, 6, ct).ConfigureAwait(false);
            await FaceAsync(scene, face, ct).ConfigureAwait(false);
            if (_last.IsTransitioning())
                return DoorResponse.Transition;
            _skipsAtDoorPress = result.SkipPresses;
            _pressedEventMessage = false;
            Watchdog?.ActionPress($"door {plan.Door.DoorId}");
            await TapAsync(BotKeys.Interact, ct).ConfigureAwait(false);
            var response = await AfterInteractAsync(scene.RoomId, result, ct).ConfigureAwait(false);
            if (response is DoorResponse.Transition or DoorResponse.Stuck)
                return response;
            message |= response == DoorResponse.Message;
            if (stopAtMessage && message)
                break;
            // The door answered with an event; another press plays it again.
            if (_pressedEventMessage)
            {
                message = true;
                result.Detail = AppendDetail(result.Detail, "not retried: the door press played an event with a message");
                break;
            }
        }
        return message ? DoorResponse.Message : DoorResponse.None;
    }

    private async Task<DoorResponse> AfterInteractAsync(int startRoom, DoorSweepResult result, CancellationToken ct)
    {
        var limit = WaitLimit.EventAware(_options.TransitionTimeoutFrames, _options.MaxWaitFrames);
        uint quietFrom = _last.FrameNumber;
        bool sawMessage = false;
        while (!limit.Expired(_last))
        {
            if (_last.IsTransitioning())
                return DoorResponse.Transition;
            if (_last.RoomId != startRoom)
            {
                var change = await IsDoorRoomChangeAsync(startRoom, result, ct).ConfigureAwait(false);
                if (change != DoorResponse.None)
                    return change;
                return sawMessage ? DoorResponse.Message : DoorResponse.None;
            }
            if (!_last.IsPlayable())
            {
                if (_last.IsUiPaused() && !sawMessage)
                {
                    sawMessage = true;
                    result.Detail = AppendDetail(result.Detail, "pressed through a message");
                }
                if (!await SkipInterruptionAsync(ct).ConfigureAwait(false))
                    await NextAsync(1, ct).ConfigureAwait(false);
                quietFrom = _last.FrameNumber;
                continue;
            }
            if (_last.FrameNumber - quietFrom >= (sawMessage ? MessageQuietFrames : _options.InteractWaitFrames))
                break;
            await NextAsync(1, ct).ConfigureAwait(false);
        }
        if (limit.MaxReached)
        {
            result.Detail = AppendDetail(result.Detail, DescribeExpiry(limit, "no control", "the door press"));
            return DoorResponse.Stuck;
        }
        return sawMessage ? DoorResponse.Message : DoorResponse.None;
    }

    private async Task<bool> CanTurnAsync(CancellationToken ct)
    {
        if (!_last.IsPlayable())
            return false;
        float before = _last.ControlledUnit().Yaw;
        TraceKeys(BotKeys.TurnLeft, TurnProbeFrames + 2);
        await _game.PressAsync(BotKeys.TurnLeft, TurnProbeFrames + 2, ct).ConfigureAwait(false);
        bool turned = false;
        for (int i = 0; i < TurnProbeFrames && !turned; i++)
        {
            await NextAsync(1, ct).ConfigureAwait(false);
            turned = MathF.Abs(TankSteering.WrapRad(_last.ControlledUnit().Yaw - before)) >= TankSteering.ToRad(1f);
        }
        await _game.ReleaseAsync(ct).ConfigureAwait(false);
        await NextAsync(2, ct).ConfigureAwait(false);
        return turned;
    }

    private async Task<(BotSnapshot? Arrived, int Entry, bool WarpFailed)> WarpIntoControlAsync(
        RoomMap room, DoorPlan plan, DoorSweepResult result, CancellationToken ct)
    {
        var routes = _options.FarthestEntryFirst
            ? plan.Routes.OrderByDescending(r => r.Length(new WalkGrid(room.Floor))).ToList()
            : plan.Routes;
        var entries = routes.Select(r => r.Entry.Index).Distinct().Take(MaxEntryTries).ToList();
        if (entries.Count == 0)
            entries.Add((room.Entries.FirstOrDefault(e => e.IsUsable) ?? room.Entries.FirstOrDefault())?.Index ?? 0);
        bool warpFailed = false;
        foreach (int entry in entries)
        {
            result.FromEntry = entry;
            var arrived = await WarpAsync(room, entry, ct).ConfigureAwait(false);
            if (arrived is null)
            {
                warpFailed = true;
                result.Detail = AppendDetail(result.Detail, $"warp to {room.Id}:{entry} did not become playable");
                continue;
            }
            if (await RegainControlAsync(result, ct).ConfigureAwait(false))
            {
                _noControlStreak = 0;
                return (arrived, entry, false);
            }
            result.Detail = AppendDetail(result.Detail, $"no control after warp to {room.Id}:{entry}");
        }
        if (!warpFailed && ++_noControlStreak >= MaxNoControlDoors)
            throw new SweepAbortedException($"no control after the warps of {MaxNoControlDoors} doors in a row (a menu or message is stuck open)");
        return (null, entries[^1], warpFailed);
    }

    private async Task<bool> RegainControlAsync(DoorSweepResult? result, CancellationToken ct)
    {
        for (int press = 0; press < MaxModalPresses; press++)
        {
            if (!_last.IsPlayable())
            {
                if (_last.IsTransitioning() || !await SkipInterruptionAsync(ct).ConfigureAwait(false))
                    return true;
                continue;
            }
            if (await CanTurnAsync(ct).ConfigureAwait(false))
                return true;
            if (result is not null)
                result.Detail = AppendDetail(result.Detail, "pressed interact to regain control");
            await TapAsync(BotKeys.Interact, ct).ConfigureAwait(false);
            await NextAsync(ControlRetryFrames, ct).ConfigureAwait(false);
        }
        return !_last.IsPlayable() || await CanTurnAsync(ct).ConfigureAwait(false);
    }

    private async Task FaceAsync(RoomMap scene, Vector2 point, CancellationToken ct)
    {
        for (int i = 0; i < 4; i++)
        {
            var position = LocalXZ(scene);
            if (Vector2.Distance(position, point) < 1f)
                return;
            var command = TankSteering.Face(_last.ControlledUnit().Yaw, TankSteering.HeadingTo(position, point), Model, _lastKeys);
            if (command.IsIdle)
                return;
            await StepAsync(command.Keys, command.Frames, ct).ConfigureAwait(false);
        }
    }

    private async Task<DoorResponse> WaitTransitionStartAsync(int startRoom, int frames, DoorSweepResult result, CancellationToken ct)
    {
        uint start = _last.FrameNumber;
        while (_last.FrameNumber - start < frames)
        {
            if (_last.IsTransitioning())
                return DoorResponse.Transition;
            if (_last.RoomId != startRoom)
                return await IsDoorRoomChangeAsync(startRoom, result, ct).ConfigureAwait(false);
            await NextAsync(1, ct).ConfigureAwait(false);
        }
        if (_last.IsTransitioning())
            return DoorResponse.Transition;
        return _last.RoomId != startRoom
            ? await IsDoorRoomChangeAsync(startRoom, result, ct).ConfigureAwait(false)
            : DoorResponse.None;
    }

    private async Task<DoorResponse> IsDoorRoomChangeAsync(int startRoom, DoorSweepResult result, CancellationToken ct)
    {
        if (_catalog.GetCanonical(_last.RoomId) is not null)
            return DoorResponse.Transition;
        int eventRoom = _last.RoomId;
        var limit = WaitLimit.EventAware(_options.TransitionTimeoutFrames, _options.MaxWaitFrames);
        var landed = await WaitPlayableAsync(_ => true, limit, ct).ConfigureAwait(false);
        if (landed is null && limit.MaxReached && _last.IsCinematic() && !_last.IsTransitioning())
        {
            result.Detail = AppendDetail(result.Detail, DescribeExpiry(limit, "not playable", "the door press"));
            return DoorResponse.Stuck;
        }
        if (landed is null || _last.RoomId != startRoom)
            return DoorResponse.Transition;
        result.Detail = AppendDetail(result.Detail, $"event {eventRoom:x} played instead of the door");
        return DoorResponse.None;
    }

    // Walking forward must move along the facing (tank controls). A wall can deflect one sample: the character
    // slides along it (live, seed 12401 tr05/0: dot 0.79), so the check fails only on two low readings taken
    // on different headings (at least MinHeadingGapDeg apart), or on one reading against the facing. The
    // samples face 0°, +180° and +270° from the start: a corner can deflect the first heading and block the
    // second, but not also the third.
    private async Task CheckControlsAsync(CancellationToken ct)
    {
        const float MinHeadingGapDeg = 45f;
        int[] turnsDeg = [0, 180, 90];
        var low = new List<float>();
        var lowYaws = new List<float>();
        foreach (int turnDeg in turnsDeg)
        {
            if (turnDeg > 0)
            {
                int frames = TankSteering.Model.TurnWindUpFrames + (int)MathF.Round(turnDeg / TankSteering.Model.TurnRateDeg);
                await StepAsync(BotKeys.TurnLeft, frames, ct).ConfigureAwait(false);
            }
            var unit = _last.ControlledUnit();
            var before = new Vector2(unit.PosX, unit.PosZ);
            var forward = TankSteering.Forward(unit.Yaw);
            await StepAsync(BotKeys.Forward, 20, ct).ConfigureAwait(false);
            await NextAsync(6, ct).ConfigureAwait(false);
            var after = new Vector2(_last.ControlledUnit().PosX, _last.ControlledUnit().PosZ);
            var moved = after - before;
            if (moved.Length() < 4f)
                continue;
            float dot = Vector2.Dot(Vector2.Normalize(moved), forward);
            if (dot >= 0.8f)
            {
                Log($"controls ok (moved {moved.Length():0.0} along the facing, dot {dot:0.00}{(low.Count > 0 ? $"; earlier sample {low[0]:0.00}, a wall" : "")})");
                return;
            }
            // The same heading again is the same wall, not a second reading.
            if (dot >= 0 && lowYaws.Any(y => MathF.Abs(TankSteering.ToDeg(TankSteering.WrapRad(unit.Yaw - y))) < MinHeadingGapDeg))
                continue;
            low.Add(dot);
            lowYaws.Add(unit.Yaw);
            // A wall slide follows the facing's projection on the wall (dot >= 0); moving against the facing
            // is never a wall. Camera-relative controls give that on one of two opposite headings.
            if (low.Count >= 2 || dot < 0)
            {
                throw new ControlTypeException(
                    $"walking forward moved the character off its facing ({(dot < 0 ? "against it" : "on two headings")}, dot {string.Join(", ", low.Select(d => d.ToString("0.00", System.Globalization.CultureInfo.InvariantCulture)))}): set Control Type to Original (tank controls)");
            }
        }
        Log(low.Count > 0
            ? $"controls check inconclusive: one low reading (dot {low[0]:0.00}), the other samples did not move"
            : "controls check inconclusive: the character did not move");
    }

    private async Task<BotSnapshot?> WarpAsync(RoomMap room, int entry, CancellationToken ct)
    {
        await _game.ReleaseAsync(ct).ConfigureAwait(false);
        if (!_last.IsPlayable())
        {
            var limit = WaitLimit.EventAware(_options.PlayableTimeoutFrames, _options.MaxWaitFrames);
            if (await WaitPlayableAsync(_ => true, limit, ct).ConfigureAwait(false) is null)
                throw new RestartNeededException($"cannot warp to {room.Id}:{entry}: the current room is not playable");
        }
        uint warpFrame = _last.FrameNumber;
        await _game.WarpAsync(room.RoomId, entry, ct).ConfigureAwait(false);
        bool left = false;
        return await WaitPlayableAsync(s =>
        {
            left |= s.IsTransitioning() || !s.IsPlayable();
            return left && s.FrameNumber > warpFrame && MatchesRoom(s, room);
        }, WaitLimit.EventAware(_options.PlayableTimeoutFrames, _options.MaxWaitFrames), ct).ConfigureAwait(false);
    }

    private bool MatchesRoom(in BotSnapshot s, RoomMap room)
    {
        if (s.RoomId == room.RoomId)
            return true;
        var scene = _catalog.Get(s.GetSceneCode());
        return scene is not null && string.Equals(scene.CanonicalId, room.CanonicalId, StringComparison.OrdinalIgnoreCase);
    }

    // The clock starts at the first Expired call.
    private sealed class WaitLimit
    {
        private readonly int _idleFrames;
        private readonly int _maxFrames;
        private readonly bool _eventAware;
        private readonly Func<bool>? _eventCap;
        private uint? _start;
        private uint _idleStart;

        private WaitLimit(int idleFrames, int maxFrames, bool eventAware, Func<bool>? eventCap = null)
        {
            _idleFrames = idleFrames;
            _maxFrames = maxFrames;
            _eventAware = eventAware;
            _eventCap = eventCap;
        }

        public static WaitLimit Fixed(int frames) => new(frames, frames, eventAware: false);

        public static WaitLimit EventAware(int idleFrames, int maxFrames, Func<bool>? eventCap = null) =>
            new(idleFrames, maxFrames, eventAware: true, eventCap);

        public uint Start => _start ?? 0;
        public uint? LastCinematicFrame { get; private set; }
        public bool MaxReached { get; private set; }
        public bool EventCapReached { get; private set; }
        public int Frames => MaxReached ? _maxFrames : _idleFrames;

        public void CarryEventFrom(WaitLimit earlier) => LastCinematicFrame = earlier.LastCinematicFrame;

        public bool Expired(in BotSnapshot s)
        {
            if (_start is null)
                _start = _idleStart = s.FrameNumber;
            if (_eventAware && s.IsCinematic())
            {
                _idleStart = s.FrameNumber;
                LastCinematicFrame = s.FrameNumber;
            }
            MaxReached = s.FrameNumber - Start >= _maxFrames;
            EventCapReached = _eventCap?.Invoke() == true;
            return EventCapReached || MaxReached || s.FrameNumber - _idleStart >= _idleFrames;
        }
    }

    private string DescribeExpiry(WaitLimit limit, string failure, string since)
    {
        if (limit.MaxReached && _last.IsCinematic())
            return $"event did not end {limit.Frames} frames after {since}";
        if (limit.LastCinematicFrame is uint eventEnd && !_last.IsCinematic())
            return $"{failure} {_last.FrameNumber - eventEnd} frames after the event ended";
        return $"{failure} {limit.Frames} frames after {since}";
    }

    private async Task<BotSnapshot?> WaitPlayableAsync(Func<BotSnapshot, bool> match, WaitLimit limit, CancellationToken ct)
    {
        int stable = 0;
        while (!limit.Expired(_last))
        {
            var s = await NextAsync(1, ct).ConfigureAwait(false);
            bool matched = match(s);
            if (s.IsPlayable() && matched)
            {
                if (++stable >= _options.StableFrames)
                    return s;
                continue;
            }
            stable = 0;
            if (!s.IsTransitioning())
                await SkipInterruptionAsync(ct).ConfigureAwait(false);
        }
        return null;
    }

    private async Task<bool> SkipInterruptionAsync(CancellationToken ct)
    {
        if (_last.IsSkippableCinematic())
        {
            CountSkipPress();
            await TapAsync(BotKeys.Cancel, ct).ConfigureAwait(false);
            return true;
        }
        if (_last.IsCinematic())
        {
            if (!_last.IsMessageWaitingForPress())
                return false;
            _pressedEventMessage = true;
            await PressThroughMessageAsync(ct).ConfigureAwait(false);
            return true;
        }
        if (_last.IsMenuOpen())
        {
            await TapAsync(BotKeys.Cancel, ct).ConfigureAwait(false);
            return true;
        }
        if (_last.IsUiPaused())
        {
            if (!_last.IsPausedPageWaiting() && _unreadyMessageFrames < MaxUnreadyMessageFrames)
            {
                await NextAsync(1, ct).ConfigureAwait(false);
                return true;
            }
            if (_current is not null && ++_pausedMessagePresses > _options.MaxMessagePresses)
                throw new DoorStuckException($"a message was still open after {_options.MaxMessagePresses} presses (it reopens or never closes)");
            await PressThroughMessageAsync(ct).ConfigureAwait(false);
            await NextAsync(MessagePressGapFrames, ct).ConfigureAwait(false);
            return true;
        }
        return false;
    }

    private async Task PressThroughMessageAsync(CancellationToken ct)
    {
        if (_current is not null)
            _current.MessagePresses++;
        CountSkipPress();
        await TapAsync(BotKeys.Interact, ct).ConfigureAwait(false);
    }

    private void CountSkipPress()
    {
        if (_current is not null)
            _current.SkipPresses++;
    }

    private async Task TapAsync(BotKeys keys, CancellationToken ct)
    {
        TraceKeys(keys, TapFrames);
        await _game.PressAsync(keys, TapFrames, ct).ConfigureAwait(false);
        await NextAsync(TapFrames + 1, ct).ConfigureAwait(false);
    }

    private async Task<BotSnapshot> StepAsync(BotKeys keys, int frames, CancellationToken ct)
    {
        frames = Math.Max(frames, 1);
        TraceKeys(keys, frames + 2);
        _lastKeys = keys;
        await _game.PressAsync(keys, frames + 2, ct).ConfigureAwait(false);
        return await NextAsync(frames, ct).ConfigureAwait(false);
    }

    private async Task<BotSnapshot> StepAsync(SteerCommand command, CancellationToken ct)
    {
        int frames = Math.Max(command.Frames, 1);
        int hold = Math.Clamp(command.KeyFrames, 1, frames);
        int ttl = hold == frames ? frames + 2 : hold;
        TraceKeys(command.Keys, ttl);
        _lastKeys = command.Kind == SteerKind.QuickTurn ? BotKeys.None : command.Keys;
        await _game.PressAsync(command.Keys, ttl, ct).ConfigureAwait(false);
        return await NextAsync(frames, ct).ConfigureAwait(false);
    }

    private MovementModel Model => TankSteering.Model;

    private async Task<BotSnapshot> NextAsync(int frames, CancellationToken ct)
    {
        uint before = _last.FrameNumber;
        uint after = before + (uint)Math.Max(frames, 1) - 1;
        var s = await _game.WaitFrameAsync(after, _options.WaitTimeoutMs, ct).ConfigureAwait(false);
        _last = s ?? throw new GameFrozenException($"no game frame within {_options.WaitTimeoutMs} ms");
        Account(_last, (int)(_last.FrameNumber - before));
        Watchdog?.Observe(_last);
        _unreadyMessageFrames = _last.IsUiPaused() && !_last.IsPausedPageWaiting()
            ? _unreadyMessageFrames + (int)(_last.FrameNumber - before)
            : 0;
        TraceSnapshot(_last);
        return _last;
    }

    private void Account(in BotSnapshot s, int frames)
    {
        if (_current is null || frames <= 0)
            return;
        if (s.IsCinematic())
            _current.CinematicFrames += frames;
        else if (s.IsUiPaused() || s.IsMenuOpen())
            _current.MenuFrames += frames;
        else if (s.IsTransitioning())
            _current.LoadingFrames += frames;
    }

    private void TraceKeys(BotKeys keys, int frames) => _options.Trace?.Invoke($"keys {keys} x{frames}");

    private void TraceSnapshot(BotSnapshot s)
    {
        if (_options.Trace is null)
            return;
        var u = s.ControlledUnit();
        var ui = s.Ui;
        _options.Trace(FormattableString.Invariant(
            $"f{s.FrameNumber} room {s.RoomId:x}:{s.EntryIndex} flags {s.SnapshotFlags:x} pos {u.PosX:0.0},{u.PosY:0.0},{u.PosZ:0.0} yaw {u.Yaw * 180 / MathF.PI:0.0} msg v{ui.MessageVisible} ph{ui.MessagePhase} g{ui.MessageGroup} id{ui.MessageId} ch{ui.RequestChoice}/{ui.ChoiceType}/{ui.ChoiceCount}/{ui.ChoiceCursor} door{ui.DoorActive} ev{ui.EventActive}/{ui.EventSkippable} mov{ui.MovieActive} dead{ui.DeadActive} pause{ui.PauseOpen} map{ui.MapOpen} file{ui.FileOpen} sub{ui.SubMenuMode} inv{ui.InventoryOpen} fd{ui.FadeDone} fade{ui.FadeColor:x} area{s.GameArea}"));
    }

    private async Task TrySetInvincibleAsync(CancellationToken ct)
    {
        try
        {
            await _game.SetInvincibleAsync(true, ct).ConfigureAwait(false);
        }
        catch (BotChannelException ex)
        {
            Log($"invincibility not set: {ex.Message}");
        }
    }

    private bool CanControlCharacter(string character) => character switch
    {
        "rebecca" => _last.ControlledChar == 0,
        "billy" => _last.ControlledChar == 1,
        _ => true,
    };

    private RoomMap SceneMap(in BotSnapshot s, RoomMap fallback)
    {
        var code = s.GetSceneCode();
        return _catalog.Get(code) is { } scene && string.Equals(scene.CanonicalId, fallback.CanonicalId, StringComparison.OrdinalIgnoreCase)
            ? scene
            : fallback;
    }

    private Vector2 LocalXZ(RoomMap scene)
    {
        var local = scene.ToLocal(_last.ControlledUnit().StagePosition());
        return new Vector2(local.X, local.Z);
    }

    private static float DistanceXZ(Vector3 a, Vector3 b) => Vector2.Distance(new Vector2(a.X, a.Z), new Vector2(b.X, b.Z));

    private static float Round(float value) => MathF.Round(value, 1);

    private static string AppendDetail(string detail, string text) => string.IsNullOrEmpty(detail) ? text : $"{detail}; {text}";

    private static DoorSweepResult NewResult(ExpectedDoor door) => new()
    {
        Room = door.Room.Id,
        Door = door.Door.DoorId,
        Expected = door.ExpectedText,
        Vanilla = $"{door.VanillaTarget}:{door.VanillaEntry}",
        Randomized = door.Randomized,
        HasRequirements = door.Door.HasRequirements,
    };

    private static bool IsChannelFailure(Exception ex) =>
        ex is IOException or EndOfStreamException or ObjectDisposedException or TimeoutException or BotChannelException;

    private void Log(string message) => _options.Log?.Invoke(message);
}
