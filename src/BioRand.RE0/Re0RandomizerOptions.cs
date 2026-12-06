namespace IntelOrca.Biohazard.BioRand.RE0;

/// <summary>
/// Environment options for a randomizer run, as opposed to the user's
/// configuration which is part of <see cref="RandomizerInput"/>.
/// </summary>
public sealed class Re0RandomizerOptions
{
    /// <summary>
    /// Path to the Resident Evil 0 HD (PC) install directory. Not used yet.
    /// </summary>
    public string? GameInputPath { get; init; }

    /// <summary>
    /// Whether this is the beta randomizer (enables features still in testing).
    /// </summary>
    public bool Beta { get; init; }
}
