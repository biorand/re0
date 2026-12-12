using System.Text.Json.Serialization;
using IntelOrca.Biohazard.BioRand.RE0.BotChannel;

namespace IntelOrca.Biohazard.BioRand.RE0.Bot.Playthrough;

[JsonConverter(typeof(JsonStringEnumConverter<StepOutcome>))]
public enum StepOutcome
{
    Pass,
    WrongTarget,
    Unreachable,
    Stuck,
    Error,
}

/// <summary>
/// Ends a step from inside the bot's frame loop.
/// </summary>
public sealed class StepAbortException(StepOutcome outcome, string message) : Exception(message)
{
    public StepOutcome Outcome => outcome;
}

public sealed class WatchdogLimits
{
    /// <summary>Frames a step may take in all, events included (5 minutes at 60 fps).</summary>
    public int FrameBudget { get; init; } = 18000;

    public TimeSpan WallBudget { get; init; } = TimeSpan.FromMinutes(10);

    /// <summary>Frames without progress, not counting events, cutscenes and door loads.</summary>
    public int NoProgressFrames { get; init; } = 900;

    /// <summary>Presses of one action (a door, an item) allowed without progress.</summary>
    public int MaxActionPresses { get; init; } = 3;
}

/// <summary>
/// Stops a step that loops. Progress is a game state the step has not been in before: another room or
/// entry, a 25-unit cell or 30° heading the player has not stood in, or a bag change. Progress resets
/// the no-progress timer and the press counts. An accepted message page resets only the timer, so an
/// action whose message comes back each time still reaches <see cref="WatchdogLimits.MaxActionPresses"/>.
/// Frames of events, cutscenes and door loads do not count as frames without progress
/// (<see cref="BotSnapshotExtensions.IsCinematic"/>, <see cref="BotSnapshotExtensions.IsTransitioning"/>).
/// </summary>
public sealed class StepWatchdog
{
    private const float CellSize = 25f;
    private const int YawBuckets = 12;
    private const int TailSize = 120;

    private readonly WatchdogLimits _limits;
    private readonly Func<TimeSpan> _clock;
    private readonly TimeSpan _startTime;
    private readonly HashSet<long> _seen = [];
    private readonly Dictionary<string, int> _presses = [];
    private readonly Queue<string> _tail = new();
    private uint? _startFrame;
    private uint _lastFrame;
    private int _lastPhase = -1;

    public StepWatchdog(WatchdogLimits? limits = null, Func<TimeSpan>? clock = null)
    {
        _limits = limits ?? new WatchdogLimits();
        var watch = System.Diagnostics.Stopwatch.StartNew();
        _clock = clock ?? (() => watch.Elapsed);
        _startTime = _clock();
    }

    public int Frames => _startFrame is uint start ? (int)(_lastFrame - start) : 0;

    public int IdleFrames { get; private set; }

    public int PausedFrames { get; private set; }

    public IReadOnlyDictionary<string, int> Presses => _presses;

    /// <summary>The last snapshots, one line each, for a dump.</summary>
    public IEnumerable<string> Tail => _tail;

    public void Observe(in BotSnapshot s)
    {
        if (_startFrame is null)
            _startFrame = _lastFrame = s.FrameNumber;
        int frames = (int)Math.Max(0, (long)s.FrameNumber - _lastFrame);
        _lastFrame = s.FrameNumber;
        Remember(s);

        if (s.Ui.DeadActive != 0)
            throw new StepAbortException(StepOutcome.Error, "the character died");
        if (Frames > _limits.FrameBudget)
            throw new StepAbortException(StepOutcome.Stuck, $"frame budget of {_limits.FrameBudget} frames used up");
        if (_clock() - _startTime > _limits.WallBudget)
            throw new StepAbortException(StepOutcome.Stuck, $"wall-clock budget of {_limits.WallBudget.TotalSeconds:0} s used up");

        int phase = s.Ui.MessagePhase;
        bool pageAccepted = _lastPhase is 2 or 4 && phase is not (2 or 4);
        _lastPhase = phase;
        if (s.IsCinematic() || s.IsTransitioning())
        {
            PausedFrames += frames;
            return;
        }
        if (_seen.Add(Fingerprint(s)))
        {
            Progress();
            return;
        }
        if (pageAccepted)
        {
            // A locked door's message or a take prompt that comes back is answered every time: that
            // keeps the step alive but is not progress for the action that opened it.
            IdleFrames = 0;
            return;
        }
        IdleFrames += frames;
        if (IdleFrames >= _limits.NoProgressFrames)
        {
            var u = s.ControlledUnit();
            throw new StepAbortException(StepOutcome.Stuck,
                FormattableString.Invariant($"no progress for {IdleFrames} frames in room {s.RoomId:x} at ({u.PosX:0},{u.PosZ:0}){(s.IsUiPaused() ? " with a message open" : "")}"));
        }
    }

    /// <summary>
    /// Counts a press of <paramref name="action"/>; more than <see cref="WatchdogLimits.MaxActionPresses"/>
    /// without progress in between ends the step.
    /// </summary>
    public void ActionPress(string action)
    {
        int count = _presses.GetValueOrDefault(action) + 1;
        _presses[action] = count;
        if (count > _limits.MaxActionPresses)
            throw new StepAbortException(StepOutcome.Stuck, $"{action} pressed {count} times without progress");
    }

    private void Progress()
    {
        IdleFrames = 0;
        _presses.Clear();
    }

    internal static long Fingerprint(in BotSnapshot s)
    {
        var u = s.ControlledUnit();
        var hash = new HashCode();
        hash.Add(s.RoomId);
        hash.Add(s.EntryIndex);
        hash.Add(s.ControlledChar);
        hash.Add((int)MathF.Floor(u.PosX / CellSize));
        hash.Add((int)MathF.Floor(u.PosZ / CellSize));
        hash.Add((int)MathF.Floor(TankSteering.WrapRad(u.Yaw) / (2 * MathF.PI) * YawBuckets + YawBuckets) % YawBuckets);
        // A message opening is not progress (it would forgive the press that opened it); a menu is.
        hash.Add(s.IsMenuOpen());
        hash.Add(BagHash(s.RebeccaBag));
        hash.Add(BagHash(s.BillyBag));
        return hash.ToHashCode();
    }

    private static int BagHash(in BotBagState bag)
    {
        var hash = new HashCode();
        for (int i = 0; i < BotProtocolConstants.BagSlotCount; i++)
        {
            var slot = bag.GetSlot(i);
            hash.Add(slot.ItemId);
            hash.Add(slot.Count);
        }
        return hash.ToHashCode();
    }

    private void Remember(in BotSnapshot s)
    {
        var u = s.ControlledUnit();
        var ui = s.Ui;
        _tail.Enqueue(FormattableString.Invariant(
            $"f{s.FrameNumber} room {s.RoomId:x}:{s.EntryIndex} pos {u.PosX:0.0},{u.PosZ:0.0} yaw {u.Yaw * 180 / MathF.PI:0} playable {(s.IsPlayable() ? 1 : 0)} msg ph{ui.MessagePhase} id{ui.MessageId} ch{ui.RequestChoice}/{ui.ChoiceCount} door{ui.DoorActive} ev{ui.EventActive} mov{ui.MovieActive} dead{ui.DeadActive} bag {BagText(s.RebeccaBag)}|{BagText(s.BillyBag)}"));
        while (_tail.Count > TailSize)
            _tail.Dequeue();
    }

    private static string BagText(in BotBagState bag)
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
}
