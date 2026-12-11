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
    /// Environment variable with the Resident Evil HD Remaster (RE1HD) install directory, the default of
    /// <see cref="Re1hdGamePath"/>.
    /// </summary>
    public const string Re1hdGameDirVariable = "RE1HD_GAME_DIR";

    /// <summary>
    /// Path to a Resident Evil HD Remaster (PC) install directory, for the item box model of the <c>Box</c>
    /// item box mode (biorand/re0#132). Only read. Defaults to <see cref="Re1hdGameDirVariable"/>.
    /// </summary>
    public string? Re1hdGamePath { get; init; } = Environment.GetEnvironmentVariable(Re1hdGameDirVariable);

    /// <summary>
    /// Whether this is the beta randomizer (enables features still in testing).
    /// </summary>
    public bool Beta { get; init; }

    /// <summary>
    /// <b>Test only.</b> Removes every enemy record of these rooms (room codes such as <c>tr06</c>)
    /// from the Normal table, so automated in-game tests can walk a route safely. Not part of the
    /// configuration definition and never set by the agent.
    /// </summary>
    public IReadOnlyList<string> TestOnlyRemoveEnemiesInRooms { get; init; } = [];
}
