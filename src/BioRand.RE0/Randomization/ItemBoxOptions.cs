using System.Text;

namespace IntelOrca.Biohazard.BioRand.RE0.Randomization;

/// <summary>
/// Where the item box is (biorand/re0#129). <see cref="None"/> keeps the vanilla game.
/// </summary>
public enum ItemBoxMode
{
    /// <summary>No item box (vanilla).</summary>
    None,

    /// <summary>The box opens from any typewriter, with or without an ink ribbon.</summary>
    Typewriter,

    /// <summary>
    /// An item box (the model from Resident Evil HD Remaster) stands in every typewriter room and opens when
    /// examined; typewriters only save (biorand/re0#132). Needs an RE1HD install to generate.
    /// </summary>
    Box,
}

/// <summary>
/// The item box settings. The loader reads them from <see cref="SeedIniFileName"/> in the mod.
/// </summary>
public sealed class ItemBoxOptions
{
    public const string ModeKey = "itembox/mode";
    public const string AllowLeaveKey = "itembox/allow-leave";
    public const string ListKey = "itembox/list";

    /// <summary>
    /// Loader settings of the seed, at the root of the mod. See the Item Box and Loader wiki pages.
    /// </summary>
    public const string SeedIniFileName = "seed.ini";

    public static readonly string[] ModeOptions = [.. Enum.GetNames<ItemBoxMode>()];

    public ItemBoxMode Mode { get; init; }

    /// <summary>
    /// Whether the inventory's Leave option still drops items on the floor while there is an item box.
    /// </summary>
    public bool AllowLeave { get; init; }

    /// <summary>
    /// Whether the mod has the box list from Resident Evil HD Remaster (biorand/re0#133). Without it, the loader
    /// opens the box in the game's own partner bag window (biorand/re0#161).
    /// </summary>
    public bool List { get; init; } = true;

    public bool Enabled => Mode != ItemBoxMode.None;

    public static ItemBoxOptions FromConfiguration(RandomizerConfiguration config)
    {
        var name = config.GetValueOrDefault(ModeKey, nameof(ItemBoxMode.None));
        // By name only: Enum.TryParse would also take numbers.
        var mode = Enum.GetValues<ItemBoxMode>()
            .FirstOrDefault(x => string.Equals(x.ToString(), name, StringComparison.OrdinalIgnoreCase), ItemBoxMode.None);
        return new ItemBoxOptions
        {
            Mode = mode,
            AllowLeave = config.GetValueOrDefault(AllowLeaveKey, false),
            List = config.GetValueOrDefault(ListKey, true),
        };
    }

    /// <summary>
    /// The loader's name for a mode in <see cref="SeedIniFileName"/>.
    /// </summary>
    public static string GetLoaderName(ItemBoxMode mode) => mode switch
    {
        ItemBoxMode.None => "none",
        ItemBoxMode.Typewriter => "typewriter",
        ItemBoxMode.Box => "box",
        _ => throw new ArgumentOutOfRangeException(nameof(mode)),
    };

    /// <summary>
    /// The <see cref="SeedIniFileName"/> lines for these settings.
    /// </summary>
    public string ToSeedIni()
    {
        var sb = new StringBuilder();
        sb.Append("# BioRand: loader settings of this seed\n");
        sb.Append($"item_box={GetLoaderName(Mode)}\n");
        sb.Append($"allow_leave={(AllowLeave ? 1 : 0)}\n");
        return sb.ToString();
    }
}
