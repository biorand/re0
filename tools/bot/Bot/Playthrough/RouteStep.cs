using System.Text.Json;
using System.Text.Json.Serialization;

namespace IntelOrca.Biohazard.BioRand.RE0.Bot.Playthrough;

[JsonConverter(typeof(JsonStringEnumConverter<RouteStepKind>))]
public enum RouteStepKind
{
    /// <summary>Walk to a door of <see cref="RouteStep.Room"/> and go through it.</summary>
    Walk,
    /// <summary>A door that takes key items (<see cref="RouteStep.Needs"/>) the first time.</summary>
    UseKey,
    /// <summary>Walk to an item and take it.</summary>
    Pickup,
    /// <summary>Solve a puzzle or trigger an event (with <see cref="RouteStep.Needs"/>, if any) to set <see cref="RouteStep.Flag"/>.</summary>
    Puzzle,
    /// <summary>Take control of <see cref="RouteStep.Character"/>.</summary>
    SwitchPartner,
    /// <summary>A door (or split or drop) that leaves every room behind.</summary>
    NoReturn,
}

/// <summary>
/// One step of a playthrough route, with what the game should show after it. Rooms are scene codes
/// (data/rooms ids), doors are door ids of <see cref="Room"/>.
/// </summary>
public sealed class RouteStep
{
    public int Index { get; set; }
    public RouteStepKind Kind { get; init; }

    /// <summary>The room the step starts and (for pickups) happens in.</summary>
    public string Room { get; init; } = "";

    /// <summary>The entry the bot came into <see cref="Room"/> through; null at a resumed start.</summary>
    public int? FromEntry { get; init; }

    public int? Door { get; init; }

    /// <summary>Expected landing room of a door step.</summary>
    public string? Target { get; init; }

    public int? TargetEntry { get; init; }

    /// <summary>Map location (<c>room/index</c>) of a pickup.</summary>
    public string? Location { get; init; }

    public int? LocationId { get; init; }

    /// <summary>The item a pickup takes.</summary>
    public int ItemId { get; init; }

    /// <summary>Items that must be in a bag before the step.</summary>
    public List<int> Needs { get; init; } = [];

    /// <summary>Items the step adds to the bag.</summary>
    public List<int> BagAdd { get; init; } = [];

    /// <summary>Items the step uses up.</summary>
    public List<int> BagRemove { get; init; } = [];

    /// <summary>
    /// The character to switch to, or a door's character restriction (<c>both</c>: the partner must be with you).
    /// </summary>
    public string? Character { get; init; }

    public string? Flag { get; init; }

    /// <summary>Why the bot can not do this step from the room data; null when it has a plan.</summary>
    public string? Unplannable { get; set; }

    [JsonIgnore]
    public bool IsDoor => Kind is RouteStepKind.Walk or RouteStepKind.UseKey or RouteStepKind.NoReturn && Door is not null;

    [JsonIgnore]
    public string Key => Kind == RouteStepKind.Pickup ? Location ?? Room : Door is int d ? $"{Room}/{d}" : Room;

    public string Describe() => Kind switch
    {
        RouteStepKind.Walk => $"Walk {Room}/{Door} -> {Target}:{TargetEntry}",
        RouteStepKind.UseKey => $"UseKey {Room}/{Door} [{string.Join(",", Needs)}] -> {Target}:{TargetEntry}",
        RouteStepKind.NoReturn => Door is int d ? $"NoReturn {Room}/{d} -> {Target}:{TargetEntry}" : $"NoReturn {Room} -> {Target}",
        RouteStepKind.Pickup => $"Pickup {Location} item {ItemId}",
        RouteStepKind.Puzzle => $"Puzzle {Room} [{string.Join(",", Needs)}] -> flag {Flag}",
        RouteStepKind.SwitchPartner => $"SwitchPartner {Character}",
        _ => Kind.ToString(),
    };

    public override string ToString() => $"{Index}: {Describe()}{(Unplannable is null ? "" : $" (unplannable: {Unplannable})")}";

    public static readonly JsonSerializerOptions JsonOptions = new()
    {
        WriteIndented = true,
        DefaultIgnoreCondition = JsonIgnoreCondition.WhenWritingNull,
    };
}
