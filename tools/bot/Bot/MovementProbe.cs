using System.Diagnostics;
using System.Numerics;
using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;
using IntelOrca.Biohazard.BioRand.RE0.BotChannel;

namespace IntelOrca.Biohazard.BioRand.RE0.Bot;

public sealed record MotionSample(int Frame, float X, float Z, float YawDeg);

public sealed class MotionTrial
{
    public string Name { get; init; } = "";
    public string Keys { get; init; } = "";
    public int HeldFrames { get; init; }
    public int OnsetFrames { get; init; }
    public float SteadySpeed { get; init; }
    public float SteadyTurnDeg { get; init; }
    public float TotalYawDeg { get; init; }
    public float Distance { get; init; }
    public int SettledYawFrames { get; init; }
    public double WallMsPerFrame { get; init; }
    public List<MotionSample> Samples { get; init; } = [];

    public static MotionTrial From(string name, BotKeys keys, int held, List<MotionSample> samples, double wallMs)
    {
        var start = samples[0];
        int onset = samples.FindIndex(s => Moved(start, s) > 0.05f || MathF.Abs(YawDelta(start.YawDeg, s.YawDeg)) > 0.05f);
        var steps = samples.Skip(1).Zip(samples, (b, a) => (Dist: Moved(a, b), Turn: YawDelta(a.YawDeg, b.YawDeg))).ToList();
        int from = onset < 0 ? held : Math.Min(held, onset + Math.Max(4, (held - onset) / 3));
        var steady = steps.Skip(from).Take(Math.Max(0, held - from)).ToList();
        float total = 0;
        int lastTurn = 0;
        for (int i = 0; i < steps.Count; i++)
        {
            total += steps[i].Turn;
            if (MathF.Abs(steps[i].Turn) > 0.05f)
                lastTurn = i + 1;
        }
        return new MotionTrial
        {
            Name = name,
            Keys = keys.ToString(),
            HeldFrames = held,
            OnsetFrames = onset < 0 ? -1 : onset,
            SteadySpeed = Round(Median(steady.Select(s => s.Dist))),
            SteadyTurnDeg = Round(Median(steady.Select(s => MathF.Abs(s.Turn)))),
            TotalYawDeg = Round(total),
            Distance = Round(Moved(start, samples[^1])),
            SettledYawFrames = lastTurn,
            WallMsPerFrame = Math.Round(wallMs, 2),
            Samples = samples,
        };
    }

    private static float Moved(MotionSample a, MotionSample b) => Vector2.Distance(new(a.X, a.Z), new(b.X, b.Z));

    private static float YawDelta(float from, float to) => TankSteering.ToDeg(TankSteering.WrapRad(TankSteering.ToRad(to - from)));

    private static float Median(IEnumerable<float> values)
    {
        var sorted = values.OrderBy(v => v).ToList();
        return sorted.Count == 0 ? 0 : sorted[sorted.Count / 2];
    }

    private static float Round(float value) => MathF.Round(value, 3);
}

public sealed class MovementProbe(IBotGame game, Action<string>? log = null)
{
    private const uint WaitMs = 5000;

    public static readonly IReadOnlyList<(string Name, BotKeys Keys, int Frames)> Trials =
    [
        ("walk", BotKeys.Forward, 60),
        ("run", BotKeys.Forward | BotKeys.Run, 40),
        ("back", BotKeys.Back, 40),
        ("turn", BotKeys.TurnLeft, 60),
        ("walk-turn", BotKeys.Forward | BotKeys.TurnLeft, 60),
        ("run-turn", BotKeys.Forward | BotKeys.Run | BotKeys.TurnLeft, 60),
        ("quick-turn", BotKeys.Back | BotKeys.Run, 30),
        ("quick-turn-tap", BotKeys.Back | BotKeys.Run, 4),
        ("run-from-walk", BotKeys.Forward | BotKeys.Run, 30),
        ("turn-from-walk", BotKeys.TurnLeft, 40),
        ("quick-turn-from-run", BotKeys.Back | BotKeys.Run, 30),
    ];

    private BotSnapshot _last;

    public async Task<List<MotionTrial>> RunAsync(RoomMap room, int entry, CancellationToken ct = default)
    {
        _last = await game.GetSnapshotAsync(ct).ConfigureAwait(false);
        await game.WarpAsync(room.RoomId, entry, ct).ConfigureAwait(false);
        await WaitPlayableAsync(room.RoomId, ct).ConfigureAwait(false);
        var unit = _last.ControlledUnit();
        var (start, yaw, runway) = LongestRunway(room, room.ToLocal(unit.StagePosition()));
        var origin = room.ToStage(start);
        log?.Invoke($"probing from {start.X:0},{start.Z:0} heading {TankSteering.ToDeg(yaw):0} with {runway:0} units of floor ahead");
        var results = new List<MotionTrial>();
        foreach (var (name, keys, frames) in Trials)
        {
            var trial = await RunTrialAsync(name, keys, frames, origin, yaw, ct).ConfigureAwait(false);
            log?.Invoke($"{name}: onset {trial.OnsetFrames}, {trial.SteadySpeed}/frame, {trial.SteadyTurnDeg} deg/frame, yaw {trial.TotalYawDeg} in {trial.SettledYawFrames} frames, {trial.Distance} units, {trial.WallMsPerFrame} ms/frame");
            results.Add(trial);
        }
        return results;
    }

    private async Task<MotionTrial> RunTrialAsync(string name, BotKeys keys, int frames, Vector3 origin, float yaw, CancellationToken ct)
    {
        await game.ReleaseAsync(ct).ConfigureAwait(false);
        var before = name.EndsWith("-from-walk", StringComparison.Ordinal) ? BotKeys.Forward
            : name.EndsWith("-from-run", StringComparison.Ordinal) ? BotKeys.Forward | BotKeys.Run
            : BotKeys.None;
        await game.TeleportAsync(origin, yaw, ct).ConfigureAwait(false);
        await NextAsync(20, ct).ConfigureAwait(false);
        if (before != BotKeys.None)
        {
            await game.PressAsync(before, 32, ct).ConfigureAwait(false);
            await NextAsync(30, ct).ConfigureAwait(false);
        }
        var samples = new List<MotionSample> { Sample(0) };
        uint start = _last.FrameNumber;
        var clock = Stopwatch.StartNew();
        await game.PressAsync(keys, frames, ct).ConfigureAwait(false);
        int total = frames + 30;
        while (_last.FrameNumber - start < total)
        {
            await NextAsync(1, ct).ConfigureAwait(false);
            samples.Add(Sample((int)(_last.FrameNumber - start)));
        }
        double wallMs = clock.Elapsed.TotalMilliseconds / Math.Max(1, _last.FrameNumber - start);
        await game.ReleaseAsync(ct).ConfigureAwait(false);
        return MotionTrial.From(name, keys, frames, samples, wallMs);
    }

    public static (Vector3 Start, float Yaw, float Runway) LongestRunway(RoomMap room, Vector3 near)
    {
        var grid = new WalkGrid(room.Floor);
        int level = grid.NearestLevel(near.Y);
        var best = (Start: near, Yaw: 0f, Runway: -1f);
        foreach (var cell in grid.WalkableCells(level))
        {
            var from = grid.CenterOf(cell);
            for (int i = 0; i < 16; i++)
            {
                float yaw = TankSteering.WrapRad(i * MathF.Tau / 16);
                float runway = Runway(grid, level, from, yaw);
                if (runway > best.Runway + 1f)
                    best = (new Vector3(from.X, grid.LevelY(level), from.Y), yaw, runway);
            }
        }
        return best;
    }

    private static float Runway(WalkGrid grid, int level, Vector2 from, float yaw)
    {
        var dir = TankSteering.Forward(yaw);
        float length = 0;
        const float Step = 10f;
        while (length < 2000 && grid.IsWalkable(level, grid.CellOf(from + dir * (length + Step + WallMargin))))
            length += Step;
        return length;
    }

    private const float WallMargin = 30f;

    private MotionSample Sample(int frame)
    {
        var u = _last.ControlledUnit();
        return new MotionSample(frame, u.PosX, u.PosZ, TankSteering.ToDeg(u.Yaw));
    }

    private async Task WaitPlayableAsync(int roomId, CancellationToken ct)
    {
        int stable = 0;
        bool left = false;
        for (int i = 0; i < 1800 && stable < 10; i++)
        {
            await NextAsync(1, ct).ConfigureAwait(false);
            left |= !_last.IsPlayable();
            stable = left && _last.IsPlayable() && _last.RoomId == roomId ? stable + 1 : 0;
        }
        if (stable < 10)
            throw new SweepAbortedException($"room {roomId:x} did not become playable for the movement probe");
    }

    private async Task NextAsync(int frames, CancellationToken ct)
    {
        uint after = _last.FrameNumber + (uint)Math.Max(frames, 1) - 1;
        _last = await game.WaitFrameAsync(after, WaitMs, ct).ConfigureAwait(false)
            ?? throw new SweepAbortedException($"no game frame within {WaitMs} ms");
    }

    private static readonly JsonSerializerOptions s_json = new()
    {
        WriteIndented = true,
        PropertyNamingPolicy = JsonNamingPolicy.CamelCase,
        DefaultIgnoreCondition = JsonIgnoreCondition.WhenWritingNull,
    };

    public static string ToJson(IReadOnlyList<MotionTrial> trials) => JsonSerializer.Serialize(new { format = 1, trials }, s_json) + "\n";

    public static string ToMarkdown(IReadOnlyList<MotionTrial> trials)
    {
        var md = new StringBuilder();
        md.Append("| Trial | Keys | Held | Onset | Units/frame | Deg/frame | Total yaw | Yaw settled | Distance | ms/frame |\n");
        md.Append("|---|---|---|---|---|---|---|---|---|---|\n");
        foreach (var t in trials)
            md.Append($"| {t.Name} | {t.Keys} | {t.HeldFrames} | {t.OnsetFrames} | {t.SteadySpeed} | {t.SteadyTurnDeg} | {t.TotalYawDeg} | {t.SettledYawFrames} | {t.Distance} | {t.WallMsPerFrame} |\n");
        return md.ToString();
    }
}
