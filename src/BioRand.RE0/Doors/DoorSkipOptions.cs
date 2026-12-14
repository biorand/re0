namespace IntelOrca.Biohazard.BioRand.RE0.Doors;

/// <summary>
/// What happens to the door animation played between rooms (biorand/re0#138). The loader reads it from the mod's
/// <c>mod.ini</c> (<c>door_skip=</c>, see the Loader wiki page). It works with or without door randomization.
/// </summary>
public enum DoorSkip
{
    /// <summary>The vanilla door animation.</summary>
    Off,

    /// <summary>
    /// No door animation: every door is the plain fade the game uses for vents (door model 0), straight to the next
    /// room.
    /// </summary>
    Always,

    /// <summary>The door plays as usual, and the action button cuts it short.</summary>
    OnPress,
}

public static class DoorSkipOptions
{
    public const string Key = "doors/skip";

    /// <summary>
    /// The dropdown's options, in <see cref="DoorSkip"/> order.
    /// </summary>
    public static readonly string[] Options = ["Off", "Always", "On press"];

    public static DoorSkip FromConfiguration(RandomizerConfiguration config) =>
        Parse(config.GetValueOrDefault(Key, Options[0]));

    /// <summary>
    /// By name, ignoring case and spaces (<c>On press</c> or <c>OnPress</c>); anything else is <see cref="DoorSkip.Off"/>.
    /// </summary>
    public static DoorSkip Parse(string? name)
    {
        var compact = (name ?? "").Replace(" ", "", StringComparison.Ordinal);
        // By name only: Enum.TryParse would also take numbers.
        return Enum.GetValues<DoorSkip>()
            .FirstOrDefault(x => string.Equals(x.ToString(), compact, StringComparison.OrdinalIgnoreCase), DoorSkip.Off);
    }

    /// <summary>
    /// The <c>mod.ini</c> line for a setting, or <c>null</c> for <see cref="DoorSkip.Off"/> (the loader's default).
    /// </summary>
    public static string? ToModIni(DoorSkip skip) => skip switch
    {
        DoorSkip.Off => null,
        DoorSkip.Always => "door_skip=always\n",
        DoorSkip.OnPress => "door_skip=press\n",
        _ => throw new ArgumentOutOfRangeException(nameof(skip)),
    };
}
