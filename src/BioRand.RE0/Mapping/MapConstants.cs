namespace IntelOrca.Biohazard.BioRand.RE0.Mapping;

public static class MapTags
{
    /// <summary>Room has a typewriter.</summary>
    public const string Save = "save";

    /// <summary>Room has an item box (unused by RE0, kept for schema parity).</summary>
    public const string Box = "box";

    /// <summary>Room is safe (no enemies).</summary>
    public const string Safe = "safe";

    /// <summary>Start room. Exactly one.</summary>
    public const string Begin = "begin";

    /// <summary>Final room. Exactly one.</summary>
    public const string End = "end";

    /// <summary>A door randomized seed may start in this room (checked after the loader's start warp).</summary>
    public const string DoorStart = "door-start";

    /// <summary>Last room of a segment (for door randomization).</summary>
    public const string SegmentEnd = "segment-end";
}

public static class DoorKinds
{
    /// <summary>Permanently or temporarily blocked. Treated as a wall.</summary>
    public const string Blocked = "blocked";

    /// <summary>Can be unblocked (from this side) to make a two-way passage.</summary>
    public const string Unblock = "unblock";

    /// <summary>Locked, but can be unlocked from the other side. Ignored from this side.</summary>
    public const string Locked = "locked";

    /// <summary>The other side of a <see cref="Locked"/> door: unlocks it without a key.</summary>
    public const string Unlock = "unlock";

    /// <summary>One way, but there is another way back.</summary>
    public const string OneWay = "oneway";

    /// <summary>One way with no way back: starts a new segment.</summary>
    public const string NoReturn = "noreturn";

    public static bool IsKnown(string? kind) =>
        kind is null or Blocked or Unblock or Locked or Unlock or OneWay or NoReturn;
}

public static class Characters
{
    public const string Rebecca = "rebecca";
    public const string Billy = "billy";

    public static readonly string[] All = [Rebecca, Billy];

    public static bool IsKnown(string? name) => name is Rebecca or Billy;

    public static int GetIndex(string name) => name switch
    {
        Rebecca => 0,
        Billy => 1,
        _ => throw new ArgumentException($"Unknown character: {name}", nameof(name)),
    };
}
