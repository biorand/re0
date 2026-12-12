using IntelOrca.Biohazard.BioRand.RE0.Mapping;

namespace IntelOrca.Biohazard.BioRand.RE0.Randomization;

public enum PlaythroughEventKind
{
    /// <summary>
    /// <see cref="PlaythroughEvent.Room"/> becomes reachable. <see cref="PlaythroughEvent.From"/> is null for the
    /// start room and for rooms reached by the no-return exit, split or drop just before.
    /// </summary>
    Enter,
    /// <summary>A key is picked up.</summary>
    PickUp,
    /// <summary>A key is found at a location it can not be taken out of.</summary>
    KeyStuckInRoom,
    /// <summary>A flag is set (a puzzle or event in <see cref="PlaythroughEvent.Room"/>).</summary>
    Flag,
    /// <summary>A no-return door is taken: every room behind it is left.</summary>
    NoReturn,
    /// <summary>A story split is taken.</summary>
    Split,
    /// <summary>A one-way drop into <see cref="PlaythroughEvent.Room"/>.</summary>
    Drop,
    Trapped,
    Escaped,
}

/// <summary>
/// One step of a <see cref="PlaythroughChecker"/> run. Map room keys throughout.
/// </summary>
public sealed record PlaythroughEvent(PlaythroughEventKind Kind, string Room)
{
    /// <summary>The room the move starts in.</summary>
    public string? From { get; init; }

    /// <summary>
    /// The map door id of the move: a door of <see cref="From"/>, or of <see cref="Room"/> when
    /// <see cref="Reversed"/> (a plain door listed only on the entered room's side).
    /// </summary>
    public int? DoorId { get; init; }

    public bool Reversed { get; init; }

    public MapRequirement[] Requirements { get; init; } = [];

    /// <summary>The location id (<c>room/index</c>) of a pick-up.</summary>
    public string? Location { get; init; }

    public int LocationId { get; init; }

    public int ItemId { get; init; }

    public int Count { get; init; }

    /// <summary>The character on a split side, or the one who drops.</summary>
    public string? Character { get; init; }

    public string? Flag { get; init; }

    public string? Split { get; init; }

    public override string ToString() => Kind switch
    {
        PlaythroughEventKind.Enter => From is null ? $"Enter {Room}" : $"Enter {Room} from {From}{(DoorId is int d ? $" door {d}{(Reversed ? " (reverse)" : "")}" : "")}",
        PlaythroughEventKind.PickUp or PlaythroughEventKind.KeyStuckInRoom => $"{Kind} {ItemId} at {Location}",
        PlaythroughEventKind.Flag => $"Flag {Flag} in {Room}",
        _ => $"{Kind} {From}->{Room}",
    };
}

public sealed record PlaythroughResult(bool Completed, IReadOnlyList<string> Log, IReadOnlyList<PlaythroughEvent> Events);
