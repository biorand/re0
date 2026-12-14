using System.Globalization;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace IntelOrca.Biohazard.BioRand.RE0.Bot;

public sealed record SweepBenchmark
{
    public string Label { get; init; } = "";
    public string Kind { get; init; } = "live";
    public string? Date { get; init; }
    public string? Commit { get; init; }
    public string? Seed { get; init; }
    public int Doors { get; init; }
    public int Attempted { get; init; }
    public int Passed { get; init; }
    public double SuccessRate { get; init; }
    public double MeanFrames { get; init; }
    public int P95Frames { get; init; }
    public int TotalFrames { get; init; }
    public int? NavFrames { get; init; }
    public int? CinematicFrames { get; init; }
    public int? MenuFrames { get; init; }
    public int? LoadingFrames { get; init; }
    public int Stuck { get; init; }
    public double? PathRatio { get; init; }
    public double? WallSeconds { get; init; }
    public int Launches { get; init; } = 1;
    public List<string> DoorSet { get; init; } = [];

    public static SweepBenchmark From(IEnumerable<DoorSweepResult> results, string label, string kind = "live", int launches = 1, IReadOnlySet<string>? doorSet = null)
    {
        var all = results.Where(r => doorSet is null || doorSet.Contains(r.Key)).ToList();
        var attempted = all.Where(r => r.Outcome != DoorOutcome.Skipped).ToList();
        var passed = attempted.Where(r => r.Outcome == DoorOutcome.Pass).ToList();
        var frames = passed.Select(r => r.Frames).OrderBy(f => f).ToList();
        var measured = attempted.Where(r => r.GridPathLength > 0 && r.Travelled > 0).ToList();
        bool hasPhases = attempted.Any(r => r.LoadingFrames > 0 || r.CinematicFrames > 0 || r.MenuFrames > 0);
        bool hasWall = kind != "simulated" && attempted.Any(r => r.WallMs > 0);
        return new SweepBenchmark
        {
            Label = label,
            Kind = kind,
            Doors = all.Count,
            Attempted = attempted.Count,
            Passed = passed.Count,
            SuccessRate = attempted.Count == 0 ? 0 : Math.Round((double)passed.Count / attempted.Count, 3),
            MeanFrames = frames.Count == 0 ? 0 : Math.Round(frames.Average(), 1),
            P95Frames = Percentile(frames, 0.95),
            TotalFrames = attempted.Sum(r => r.Frames),
            NavFrames = hasPhases ? attempted.Sum(r => r.NavFrames) : null,
            CinematicFrames = hasPhases ? attempted.Sum(r => r.CinematicFrames) : null,
            MenuFrames = hasPhases ? attempted.Sum(r => r.MenuFrames) : null,
            LoadingFrames = hasPhases ? attempted.Sum(r => r.LoadingFrames) : null,
            Stuck = attempted.Sum(r => r.Recoveries) + attempted.Count(r => r.Detail.Contains("stuck at", StringComparison.Ordinal)),
            PathRatio = measured.Count == 0 ? null : Math.Round(measured.Sum(r => r.Travelled) / measured.Sum(r => r.GridPathLength), 3),
            WallSeconds = hasWall ? Math.Round(attempted.Sum(r => r.WallMs) / 1000.0, 1) : null,
            Launches = launches,
            DoorSet = all.Select(r => r.Key).ToList(),
        };
    }

    public static int Percentile(IReadOnlyList<int> sorted, double p)
    {
        if (sorted.Count == 0)
            return 0;
        int index = (int)Math.Ceiling(p * sorted.Count) - 1;
        return sorted[Math.Clamp(index, 0, sorted.Count - 1)];
    }

    private static readonly JsonSerializerOptions s_json = new()
    {
        PropertyNamingPolicy = JsonNamingPolicy.CamelCase,
        DefaultIgnoreCondition = JsonIgnoreCondition.WhenWritingNull,
    };

    public string ToJsonLine() => JsonSerializer.Serialize(this, s_json);

    // The commit of the bot that ran, for the benchmark line: `git describe --always --dirty` in the bot's
    // directory (inside the checkout it was built from), "-dirty" when the working tree had changes. Null without git.
    public static string? GitCommit(string directory)
    {
        try
        {
            var info = new System.Diagnostics.ProcessStartInfo("git", ["-C", directory, "describe", "--always", "--dirty", "--abbrev=7"])
            {
                RedirectStandardOutput = true,
                RedirectStandardError = true,
                UseShellExecute = false,
            };
            using var git = System.Diagnostics.Process.Start(info);
            if (git is null)
                return null;
            string output = git.StandardOutput.ReadToEnd().Trim();
            git.WaitForExit();
            return git.ExitCode == 0 && output.Length > 0 ? output : null;
        }
        catch (System.ComponentModel.Win32Exception)
        {
            return null;
        }
    }

    public static IReadOnlyList<SweepBenchmark> ReadHistory(string path) =>
        File.ReadLines(path)
            .Where(line => !string.IsNullOrWhiteSpace(line))
            .Select(line => JsonSerializer.Deserialize<SweepBenchmark>(line, s_json)!)
            .ToList();

    public const string TableHeader =
        "| Run | Doors | Success | Mean frames/door | p95 | Nav frames | Cinematic frames | Menu/message frames | Door/loading frames | Stuck | Path vs grid | Wall clock |\n" +
        "|---|---|---|---|---|---|---|---|---|---|---|---|\n";

    public string ToTableRow() => string.Create(CultureInfo.InvariantCulture,
        $"| {Label} | {Attempted} | {Passed}/{Attempted} ({SuccessRate:P0}) | {MeanFrames:0} | {P95Frames} | {Show(NavFrames)} | {Show(CinematicFrames)} | {Show(MenuFrames)} | {Show(LoadingFrames)} | {Stuck} | {(PathRatio is double r ? r.ToString("0.00", CultureInfo.InvariantCulture) : "-")} | {(WallSeconds is double w ? $"{w:0} s" : "-")} |\n");

    private static string Show(int? value) => value?.ToString(CultureInfo.InvariantCulture) ?? "-";
}
