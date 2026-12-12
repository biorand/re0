namespace IntelOrca.Biohazard.BioRand.RE0;

/// <summary>
/// Environment options for a randomizer run, as opposed to the user's
/// configuration which is part of <see cref="RandomizerInput"/>.
/// </summary>
public sealed class Re0RandomizerOptions
{
    /// <summary>
    /// Path to the Resident Evil 0 HD (PC) install directory (the folder with <c>re0hd.exe</c>
    /// and <c>nativePC</c>). Vanilla game files are read from it and never written.
    /// </summary>
    public string? GameInputPath { get; init; }

    /// <summary>
    /// Whether this is the beta randomizer (enables features still in testing).
    /// </summary>
    public bool Beta { get; init; }

    /// <summary>
    /// When the seed is generated, for the header of the spoiler log (biorand/re0#147). Defaults to now (UTC).
    /// </summary>
    public DateTimeOffset? GeneratedAt { get; init; }

    /// <summary>
    /// <b>Test only.</b> Removes every enemy record of these rooms (room codes such as <c>tr06</c>)
    /// from the Easy, Normal and Hard tables, so automated in-game tests can walk a route safely. Not part of the
    /// configuration definition and never set by the agent.
    /// </summary>
    public IReadOnlyList<string> TestOnlyRemoveEnemiesInRooms { get; init; } = [];
}
