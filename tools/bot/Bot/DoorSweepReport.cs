using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace IntelOrca.Biohazard.BioRand.RE0.Bot;

public sealed class DoorSweepReport
{
    public const int FormatVersion = 1;

    public DoorSweepReport(IReadOnlyList<DoorSweepResult> results, string? abortReason, int launches = 1)
    {
        Results = results;
        Summary = DoorSweepSummary.From(results, abortReason, launches);
    }

    public static DoorSweepReport Load(string path)
    {
        var file = JsonSerializer.Deserialize<ReportFile>(File.ReadAllText(path), s_json)
            ?? throw new InvalidDataException($"{path} is not a door sweep report.");
        return new DoorSweepReport(file.Results, file.Summary?.AbortReason, file.Summary?.Launches ?? 1);
    }

    public DoorSweepReport Resume(DoorSweepReport next)
    {
        int launch = Summary.Launches + 1;
        var fresh = next.Results.ToDictionary(r => r.Key, StringComparer.OrdinalIgnoreCase);
        foreach (var r in fresh.Values)
            r.Launch = launch;
        var merged = Results.Select(r => !r.IsDone && fresh.Remove(r.Key, out var redo) ? Retried(r, redo) : r).Concat(fresh.Values).ToList();
        return new DoorSweepReport(merged, next.Summary.AbortReason, launch);
    }

    public bool NeedsRestart => Summary.Aborted && Summary.Remaining > 0;

    private static DoorSweepResult Retried(DoorSweepResult before, DoorSweepResult redo)
    {
        if (before.LostTheGame)
        {
            redo.Attempts = before.Attempts + 1;
            redo.Detail = $"{redo.Detail}; attempt {redo.Attempts} after {(before.Crashed ? "a crash" : "a softlock")}";
        }
        return redo;
    }

    private sealed class ReportFile
    {
        public DoorSweepSummary? Summary { get; init; }
        public List<DoorSweepResult> Results { get; init; } = [];
    }

    public DoorSweepSummary Summary { get; }

    public IReadOnlyList<DoorSweepResult> Results { get; }

    public bool HasFailures => Summary.Failures > 0 || Summary.Aborted;

    private static readonly JsonSerializerOptions s_json = new()
    {
        WriteIndented = true,
        PropertyNamingPolicy = JsonNamingPolicy.CamelCase,
        DefaultIgnoreCondition = JsonIgnoreCondition.WhenWritingNull,
    };

    public string ToJson() => JsonSerializer.Serialize(new
    {
        format = FormatVersion,
        summary = Summary,
        results = Results,
    }, s_json) + "\n";

    public string ToMarkdown()
    {
        var md = new StringBuilder();
        var s = Summary;
        md.Append("## Door sweep\n\n");
        md.Append($"{s.Doors} doors: {s.Pass} passed, {s.Failures} failed, {s.Warnings} warnings, {s.Skipped} skipped, {s.Launches} game launch{(s.Launches == 1 ? "" : "es")}.");
        if (s.Aborted)
            md.Append($" **Aborted**: {s.AbortReason}{(s.Remaining > 0 ? $" ({s.Remaining} doors left)" : "")}.");
        if (s.Crashes.Count > 0)
            md.Append($" The game closed at: {string.Join(", ", s.Crashes.Select(k => $"`{k}`"))}.");
        if (s.LostControlAfter.Count > 0)
            md.Append($" The game needed a restart after: {string.Join(", ", s.LostControlAfter.Select(k => $"`{k}`"))}.");
        md.Append("\n\n");

        var failures = Results.Where(r => r.IsFailure).ToList();
        md.Append("### Broken doors\n\n");
        if (failures.Count == 0)
            md.Append("None.\n");
        foreach (var r in failures)
            md.Append($"- `{r.Key}` expected {r.Expected}: **{r.Outcome}**{Arrival(r)}, {r.Detail}\n");

        var warnings = Results.Where(r => r.IsWarning).ToList();
        if (warnings.Count > 0)
        {
            md.Append("\n### Not verified\n\n");
            foreach (var r in warnings)
                md.Append($"- `{r.Key}` expected {r.Expected}: {r.Outcome}, {r.Detail}\n");
        }

        md.Append("\n### All doors\n\n");
        md.Append("| Door | Binding | Expected | Arrived | Outcome | From | Notes |\n");
        md.Append("|---|---|---|---|---|---|---|\n");
        foreach (var r in Results)
        {
            var notes = new List<string>();
            if (r.Randomized)
                notes.Add($"randomized (vanilla {r.Vanilla})");
            if (r.Teleported)
                notes.Add("teleported to the door");
            if (r.Recoveries > 0)
                notes.Add($"{r.Recoveries} unstuck");
            if (!string.IsNullOrEmpty(r.Detail))
                notes.Add(r.Detail);
            md.Append($"| `{r.Key}` | {r.Binding} | {r.Expected} | {r.Arrived ?? "-"} | {r.Outcome} | {(r.FromEntry is int e ? $"{r.Scene ?? r.Room}:{e}" : "-")} | {string.Join("; ", notes).Replace("|", "\\|")} |\n");
        }
        return md.ToString();
    }

    public void Write(string directory)
    {
        Directory.CreateDirectory(directory);
        File.WriteAllText(Path.Combine(directory, "door-sweep.json"), ToJson());
        File.WriteAllText(Path.Combine(directory, "door-sweep.md"), ToMarkdown());
    }

    private static string Arrival(DoorSweepResult r) => r.Arrived is null ? "" : $" (arrived {r.Arrived})";
}
