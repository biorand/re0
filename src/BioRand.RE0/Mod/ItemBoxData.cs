namespace IntelOrca.Biohazard.BioRand.RE0.Mod;

/// <summary>
/// The item box's files built from Resident Evil HD Remaster (RE1HD), embedded in the assembly
/// (<c>data/itembox/</c>, biorand/re0#158) so that making a seed needs neither RE1HD nor a conversion:
/// the box archive (<see cref="ItemBoxModel.BuildArc(string, string, float)"/>, biorand/re0#132) and the
/// box list's files (<see cref="ItemBoxList.BuildFiles(string)"/>, biorand/re0#133). Each is stored at its
/// path in the mod. <see cref="Build"/> makes them again from the two games, with
/// <c>tools/itembox-data/build.cs</c>.
/// </summary>
public static class ItemBoxData
{
    /// <summary>The folder under <c>data/</c>.</summary>
    public const string Directory = "itembox";

    /// <summary>The box archive's path in the mod: <c>nativePC/arc/game/ia/ia7f/ia7f.arc</c>.</summary>
    public static string BoxArcPath => ModBuilder.GetModPath(ItemBoxModel.ArcPath);

    /// <summary>The box list's paths in the mod: the GUI file and its textures.</summary>
    public static IReadOnlyList<string> ListPaths { get; } =
    [
        ModBuilder.GetModPath(ItemBoxList.GuiPath + ".gui"),
        .. ItemBoxList.TexturePaths.Select(x => ModBuilder.GetModPath(x + ".tex")),
    ];

    /// <summary>Every file, by its path in the mod.</summary>
    public static IReadOnlyList<string> Paths { get; } = [BoxArcPath, .. ListPaths];

    /// <summary>The embedded box archive.</summary>
    public static byte[] GetBoxArc() => EmbeddedData.GetBytes($"{Directory}/{BoxArcPath}");

    /// <summary>The embedded box list files, by their path in the mod.</summary>
    public static IEnumerable<(string ModPath, byte[] Data)> GetListFiles() =>
        ListPaths.Select(x => (x, EmbeddedData.GetBytes($"{Directory}/{x}")));

    /// <summary>
    /// The files built from the games, by their path in the mod: the box archive needs RE0's crate
    /// (<paramref name="re0GamePath"/>) and RE1HD's room archive, the list RE1HD's map archive. Both
    /// folders are only read.
    /// </summary>
    public static IReadOnlyList<(string ModPath, byte[] Data)> Build(string re0GamePath, string re1hdGamePath)
    {
        var list = ItemBoxList.BuildFiles(re1hdGamePath, re0GamePath).ToDictionary(x => ModBuilder.GetModPath(x.Path), x => x.Data);
        var result = new List<(string, byte[])> { (BoxArcPath, ItemBoxModel.BuildArc(re0GamePath, re1hdGamePath)) };
        foreach (var path in ListPaths)
            result.Add((path, list[path]));
        return result;
    }
}
