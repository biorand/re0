namespace IntelOrca.Biohazard.BioRand.RE0.Doors;

/// <summary>
/// Who plays a door-randomized seed (biorand/re0#164).
/// </summary>
public enum DoorMode
{
    /// <summary>Rebecca and Billy, together from the start room (default).</summary>
    Coop,

    /// <summary>
    /// Rebecca alone until the end piece: the loader does not bring Billy into the party at the start, only when she
    /// enters the end piece (its rooms need both). Every other room of the seed has no <c>character(billy)</c>
    /// requirement.
    /// </summary>
    Solo,
}

public sealed class DoorRandomizerOptions
{
    public const string RandomizeKey = "doors/randomize";
    public const string RoomsKey = "doors/rooms-percent";
    public const string ModeKey = "doors/mode";

    public static readonly string[] ModeOptions = [.. Enum.GetNames<DoorMode>()];

    /// <summary>
    /// The character Solo is played with.
    /// </summary>
    public const string SoloCharacter = "rebecca";

    /// <summary>
    /// Door randomization is on (off by default).
    /// </summary>
    public bool Enabled { get; init; }

    /// <summary>
    /// How many rooms are in a seed, as a fraction of the rooms the door randomizer can use
    /// (classic's <c>doors/rooms</c>). The start, the end and <see cref="DoorRandomizer.HubCount"/>
    /// hubs are always in, so 0 gives the smallest seed. A seed can only hold as many rooms as there
    /// are free doors to connect them, so 1 is "as many as fit". The option (<see cref="RoomsKey"/>) is a
    /// percentage, 0-100 (biorand/re0#161).
    /// </summary>
    public double RoomFraction { get; init; }

    public DoorMode Mode { get; init; } = DoorMode.Coop;

    public static DoorRandomizerOptions FromConfiguration(RandomizerConfiguration config)
    {
        return new DoorRandomizerOptions
        {
            Enabled = config.GetValueOrDefault(RandomizeKey, false),
            RoomFraction = Math.Clamp(config.GetValueOrDefault(RoomsKey, 100.0) / 100, 0, 1),
            Mode = ParseMode(config.GetValueOrDefault(ModeKey, nameof(DoorMode.Coop))),
        };
    }

    /// <summary>
    /// By name, ignoring case (the old <c>doors/mode</c> of biorand/re0#69 used <c>coop</c> and <c>solo</c>); anything
    /// else is Co-op.
    /// </summary>
    public static DoorMode ParseMode(string? value) =>
        Enum.GetValues<DoorMode>().FirstOrDefault(x => string.Equals(x.ToString(), value, StringComparison.OrdinalIgnoreCase), DoorMode.Coop);
}
