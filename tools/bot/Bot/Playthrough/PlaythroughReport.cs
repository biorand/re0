using System.Text;
using System.Text.Json;

namespace IntelOrca.Biohazard.BioRand.RE0.Bot.Playthrough;

public sealed class StepResult
{
    public int Index { get; init; }
    public RouteStepKind Kind { get; init; }
    public string Step { get; init; } = "";
    public StepOutcome Outcome { get; set; }
    public string? Arrived { get; set; }
    public string Detail { get; set; } = "";
    public int Frames { get; set; }
    public int WallMs { get; set; }
    public string? Bags { get; set; }
    public string? Dump { get; set; }
}

public sealed class PlaythroughReport
{
    public const int ExitOk = 0;
    public const int ExitFailed = 1;
    public const int ExitStuck = 4;
    public const int ExitError = 5;

    public string? Spoiler { get; init; }
    public int TotalSteps { get; init; }
    public int FromStep { get; init; }
    public List<StepResult> Results { get; init; } = [];

    /// <summary>The step the run stopped at, when one did not pass.</summary>
    public int? StoppedAt { get; set; }

    public bool Completed => StoppedAt is null && FromStep + Results.Count == TotalSteps;

    public StepOutcome? Failure => StoppedAt is int i ? Results.FirstOrDefault(r => r.Index == i)?.Outcome : null;

    public int ExitCode => Completed ? ExitOk : Failure switch
    {
        StepOutcome.Stuck => ExitStuck,
        StepOutcome.Error => ExitError,
        _ => ExitFailed,
    };

    public string Summary => Completed
        ? $"{Results.Count} steps passed"
        : $"stopped at step {StoppedAt} ({Failure}) after {Results.Count(r => r.Outcome == StepOutcome.Pass)} passed; resume with --from-step {StoppedAt}";

    private static readonly JsonSerializerOptions s_json = new() { WriteIndented = true };

    public string ToJson() => JsonSerializer.Serialize(new
    {
        spoiler = Spoiler,
        totalSteps = TotalSteps,
        fromStep = FromStep,
        completed = Completed,
        stoppedAt = StoppedAt,
        resumeFrom = StoppedAt,
        exitCode = ExitCode,
        summary = Summary,
        results = Results,
    }, s_json);

    public string ToMarkdown()
    {
        var sb = new StringBuilder();
        sb.AppendLine("# Playthrough");
        sb.AppendLine();
        if (Spoiler is not null)
            sb.AppendLine($"Spoiler: `{Spoiler}`  ");
        sb.AppendLine($"Steps {FromStep}..{TotalSteps - 1}: {Summary}.");
        sb.AppendLine();
        sb.AppendLine("| # | Step | Outcome | Arrived | Frames | Detail |");
        sb.AppendLine("|---|------|---------|---------|-------:|--------|");
        foreach (var r in Results)
            sb.AppendLine($"| {r.Index} | {r.Step} | {r.Outcome} | {r.Arrived} | {r.Frames} | {Escape(r.Detail)}{(r.Dump is null ? "" : $" (dump: `{r.Dump}`)")} |");
        return sb.ToString();
    }

    public void Write(string directory)
    {
        Directory.CreateDirectory(directory);
        File.WriteAllText(Path.Combine(directory, "playthrough.json"), ToJson());
        File.WriteAllText(Path.Combine(directory, "playthrough.md"), ToMarkdown());
    }

    private static string Escape(string text) => text.Replace("|", "\\|").Replace("\n", " ");
}
