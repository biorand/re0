namespace IntelOrca.Biohazard.BioRand.RE0.Doors;

public enum DoorMode
{
    /// <summary>All rooms (default).</summary>
    Coop,

    /// <summary>Only rooms where Rebecca alone is needed: no Billy-only or two-character rooms, no splits.</summary>
    Solo,
}

public sealed class DoorRandomizerOptions
{
    public const string RandomizeKey = "doors/randomize";
    public const string ModeKey = "doors/mode";
    public const string RoomsKey = "doors/rooms";

    public static readonly string[] ModeOptions = ["coop", "solo"];

    /// <summary>
    /// Door randomization is on (experimental, off by default).
    /// </summary>
    public bool Enabled { get; init; }

    public DoorMode Mode { get; init; } = DoorMode.Coop;

    /// <summary>
    /// Fraction of the room nodes that can be left out of a seed (the nodes that are not the start or
    /// end of a story segment) that the seed includes. The start and end nodes, and the nodes they
    /// need, are always included.
    /// </summary>
    public double RoomFraction { get; init; } = 1;

    public static DoorRandomizerOptions FromConfiguration(RandomizerConfiguration config)
    {
        return new DoorRandomizerOptions
        {
            Enabled = config.GetValueOrDefault(RandomizeKey, false),
            Mode = ParseMode(config.GetValueOrDefault(ModeKey, "coop")),
            RoomFraction = Math.Clamp(config.GetValueOrDefault(RoomsKey, 1.0), 0, 1),
        };
    }

    public static DoorMode ParseMode(string? value) =>
        Enum.TryParse<DoorMode>(value, ignoreCase: true, out var mode) ? mode : DoorMode.Coop;
}
