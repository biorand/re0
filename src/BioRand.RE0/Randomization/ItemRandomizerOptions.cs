namespace IntelOrca.Biohazard.BioRand.RE0.Randomization;

/// <summary>
/// Whether keys and items are randomized (biorand/re0#161). Both are on by default.
/// </summary>
public sealed class ItemRandomizerOptions
{
    public const string RandomizeKeysKey = "items/randomize-keys";
    public const string RandomizeItemsKey = "items/randomize-items";

    /// <summary>
    /// Keys are placed by <see cref="KeyRandomizer"/>. Off, every key stays at its vanilla location.
    /// </summary>
    public bool RandomizeKeys { get; init; } = true;

    /// <summary>
    /// Weapons, ammo, health and ink are placed by <see cref="ItemRandomizer"/>. Off, every location without a key
    /// keeps its vanilla item.
    /// </summary>
    public bool RandomizeItems { get; init; } = true;

    public static ItemRandomizerOptions FromConfiguration(RandomizerConfiguration config) => new()
    {
        RandomizeKeys = config.GetValueOrDefault(RandomizeKeysKey, true),
        RandomizeItems = config.GetValueOrDefault(RandomizeItemsKey, true),
    };
}
