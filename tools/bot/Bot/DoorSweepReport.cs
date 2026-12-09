using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace IntelOrca.Biohazard.BioRand.RE0.Bot;

public sealed class DoorSweepReport
{
    public const int FormatVersion = 1;

    public DoorSweepReport(IReadOnlyList<DoorSweepResult> results, string? abortReason)
    {
        Results = results;
        Summary = DoorSweepSummary.From(results, abortReason);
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
        md.Append($"{s.Doors} doors: {s.Pass} passed, {s.Failures} failed, {s.Warnings} warnings, {s.Skipped} skipped.");
        if (s.Aborted)
            md.Append($" **Aborted**: {s.AbortReason}.");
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
