using System.Text.Json.Serialization;

namespace IntelOrca.Biohazard.BioRand.RE0.Bot;

[JsonConverter(typeof(JsonStringEnumConverter<DoorOutcome>))]
public enum DoorOutcome
{
    Pass,
    WrongTarget,
    WrongEntry,
    Softlock,
    NoTransition,
    Ambiguous,
    Unreachable,
    Skipped,
    Error,
}

public sealed class DoorSweepResult
{
    public const string NotRunDetail = "not run: sweep aborted";
    public const string CrashDetail = "the game closed";
    public const string FrozenDetail = "the game stopped sending frames";
    // A door that lost the game (crash, freeze, softlock, stuck message) gets this many attempts, each in a fresh launch.
    public const int MaxCrashAttempts = 2;

    public string Room { get; init; } = "";
    public string? Scene { get; set; }
    public int Door { get; init; }
    public string Binding { get; set; } = "";
    public string Expected { get; init; } = "";
    public string Vanilla { get; init; } = "";
    public bool Randomized { get; init; }
    public bool HasRequirements { get; init; }
    public DoorOutcome Outcome { get; set; }
    public string? Arrived { get; set; }
    public int? FromEntry { get; set; }
    public float? SpawnError { get; set; }
    public float? ArrivalError { get; set; }
    public bool Teleported { get; set; }
    public int Recoveries { get; set; }
    public int Frames { get; set; }
    public int NavFrames { get; set; }
    public float PathLength { get; set; }
    public float GridPathLength { get; set; }
    public float Travelled { get; set; }
    public int CinematicFrames { get; set; }
    public int MenuFrames { get; set; }
    public int LoadingFrames { get; set; }
    public int SkipPresses { get; set; }
    public int MessagePresses { get; set; }
    public int WallMs { get; set; }
    public string Detail { get; set; } = "";
    public bool LostControl { get; set; }
    public bool Stuck { get; set; }
    public int Launch { get; set; } = 1;
    public int Attempts { get; set; } = 1;

    [JsonIgnore]
    public string Key => $"{Room}/{Door}";

    [JsonIgnore]
    public bool IsFailure => Outcome is DoorOutcome.WrongTarget or DoorOutcome.WrongEntry or DoorOutcome.Softlock or DoorOutcome.Error
        || (Outcome == DoorOutcome.NoTransition && !HasRequirements && Expected != "sealed");

    [JsonIgnore]
    public bool NotRun => Outcome == DoorOutcome.Skipped && Detail == NotRunDetail;

    [JsonIgnore]
    public bool Crashed => Outcome == DoorOutcome.Error &&
        (Detail.StartsWith(CrashDetail, StringComparison.Ordinal) || Detail.StartsWith(FrozenDetail, StringComparison.Ordinal));

    [JsonIgnore]
    public bool LostTheGame => Crashed || Outcome == DoorOutcome.Softlock || Stuck;

    // Done doors are not run again; every other door runs on the next launch (--resume).
    [JsonIgnore]
    public bool IsDone => !NotRun && !(LostTheGame && Attempts < MaxCrashAttempts);

    [JsonIgnore]
    public bool IsWarning => !IsFailure && Outcome is DoorOutcome.NoTransition or DoorOutcome.Unreachable or DoorOutcome.Ambiguous;
}

public sealed class DoorSweepSummary
{
    public int Doors { get; init; }
    public int Pass { get; init; }
    public int Failures { get; init; }
    public int Warnings { get; init; }
    public int Skipped { get; init; }
    public int NotRun { get; init; }
    // Doors that run on the next launch: not run yet, or lost the game with an attempt left.
    public int Remaining { get; init; }
    public List<string> Crashes { get; init; } = [];
    public int Launches { get; init; } = 1;
    public List<string> LostControlAfter { get; init; } = [];
    public Dictionary<string, int> ByOutcome { get; init; } = [];
    public bool Aborted { get; init; }
    public string? AbortReason { get; init; }

    public static DoorSweepSummary From(IReadOnlyCollection<DoorSweepResult> results, string? abortReason, int launches = 1) => new()
    {
        Doors = results.Count,
        Pass = results.Count(r => r.Outcome == DoorOutcome.Pass),
        Failures = results.Count(r => r.IsFailure),
        Warnings = results.Count(r => r.IsWarning),
        Skipped = results.Count(r => r.Outcome == DoorOutcome.Skipped),
        NotRun = results.Count(r => r.NotRun),
        Remaining = results.Count(r => !r.IsDone),
        Crashes = results.Where(r => r.Crashed).Select(r => $"{r.Key} ({r.Attempts} attempt{(r.Attempts == 1 ? "" : "s")})").ToList(),
        Launches = launches,
        LostControlAfter = results.Where(r => r.LostControl).Select(r => r.Key).ToList(),
        ByOutcome = results.GroupBy(r => r.Outcome.ToString()).OrderBy(g => g.Key, StringComparer.Ordinal).ToDictionary(g => g.Key, g => g.Count()),
        Aborted = abortReason is not null,
        AbortReason = abortReason,
    };
}
