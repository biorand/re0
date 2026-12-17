using System.Text;

namespace IntelOrca.Biohazard.BioRand.RE0.Randomization;

/// <summary>
/// Whether the seed places item boxes (biorand/re0#132). The item box at the typewriters is not the seed's: it is the
/// player's loader setting (Options &gt; Enhanced &gt; Item box), and the loader adds the typewriter's choices itself.
/// A profile that still says <c>Typewriter</c> reads as <see cref="None"/>.
/// </summary>
public enum ItemBoxMode
{
    /// <summary>No item boxes in the rooms.</summary>
    None,

    /// <summary>
    /// An item box (the model from Resident Evil HD Remaster) stands in every typewriter room and opens when
    /// examined; typewriters only save (biorand/re0#132). The loader runs in box mode for it, whatever its own
    /// item box setting says.
    /// </summary>
    Box,
}

/// <summary>
/// The item box settings of a seed. The loader reads <c>item_box=box</c> from the mod's <c>mod.ini</c>
/// (<see cref="Re0Randomizer.ModIniFileName"/>); the typewriter box and Leave are the loader's Enhanced options.
/// </summary>
public sealed class ItemBoxOptions
{
    public const string ModeKey = "itembox/mode";
    public const string ListKey = "itembox/list";

    public static readonly string[] ModeOptions = [.. Enum.GetNames<ItemBoxMode>()];

    public ItemBoxMode Mode { get; init; }

    /// <summary>
    /// Whether the mod has the box list from Resident Evil HD Remaster (biorand/re0#133), for any item box the loader
    /// opens: the seed's boxes or the loader's typewriter box, which the player can turn on at any time. Without it,
    /// the loader opens the box in the game's own partner bag window (biorand/re0#161).
    /// </summary>
    public bool List { get; init; } = true;

    /// <summary>Whether the seed places item boxes, and so has <c>item_box</c> in <c>mod.ini</c>.</summary>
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
            List = config.GetValueOrDefault(ListKey, true),
        };
    }

    /// <summary>
    /// The loader's name for a mode in <c>mod.ini</c>.
    /// </summary>
    public static string GetLoaderName(ItemBoxMode mode) => mode switch
    {
        ItemBoxMode.None => "none",
        ItemBoxMode.Box => "box",
        _ => throw new ArgumentOutOfRangeException(nameof(mode)),
    };

    /// <summary>
    /// The <c>mod.ini</c> lines for these settings. The loader ignores a mod's <c>allow_leave</c> now, so there is none.
    /// </summary>
    public string ToModIni()
    {
        var sb = new StringBuilder();
        sb.Append($"item_box={GetLoaderName(Mode)}\n");
        return sb.ToString();
    }
}
