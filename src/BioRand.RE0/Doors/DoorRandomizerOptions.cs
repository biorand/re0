namespace IntelOrca.Biohazard.BioRand.RE0.Doors;

public sealed class DoorRandomizerOptions
{
    public const string RandomizeKey = "doors/randomize";
    public const string RoomsKey = "doors/rooms";

    /// <summary>
    /// Door randomization is on (experimental, off by default).
    /// </summary>
    public bool Enabled { get; init; }

    /// <summary>
    /// How many rooms are in a seed, as a fraction of the rooms the door randomizer can use
    /// (classic's <c>doors/rooms</c>). The start, the end and <see cref="DoorRandomizer.HubCount"/>
    /// hubs are always in, so 0 gives the smallest seed. A seed can only hold as many rooms as there
    /// are free doors to connect them, so 1 is "as many as fit".
    /// </summary>
    public double RoomFraction { get; init; }

    public static DoorRandomizerOptions FromConfiguration(RandomizerConfiguration config)
    {
        return new DoorRandomizerOptions
        {
            Enabled = config.GetValueOrDefault(RandomizeKey, false),
            RoomFraction = Math.Clamp(config.GetValueOrDefault(RoomsKey, 0.0), 0, 1),
        };
    }
}
