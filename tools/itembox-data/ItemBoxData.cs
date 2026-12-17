namespace IntelOrca.Biohazard.BioRand.RE0.ItemBox;

/// <summary>
/// The item box's files built from Resident Evil HD Remaster (RE1HD) and RE0, which the loader (Resident Evil 0:
/// Enhanced) embeds: the box archive (<see cref="ItemBoxModel.BuildArc(string, string, float)"/>, biorand/re0#132) and
/// the box list's files (<see cref="ItemBoxList.BuildFiles(string, string?)"/>, biorand/re0#133). Each is committed in
/// <see cref="ResDirectory"/> at its game path (<c>nativePC/...</c>); <see cref="Build"/> makes them again from the
/// two games (<c>dotnet run --project tools/itembox-data</c>).
/// </summary>
public static class ItemBoxData
{
    /// <summary>Where the files are committed, relative to the repository root: the loader's resources.</summary>
    public const string ResDirectory = "src/loader/res/itembox";

    /// <summary>The game folder the files' paths start with.</summary>
    public const string NativeDirectory = "nativePC";

    /// <summary>The box archive's game path: <c>nativePC/arc/game/ia/ia7f/ia7f.arc</c>.</summary>
    public static string BoxArcPath => GetGamePath(ItemBoxModel.ArcPath);

    /// <summary>The box list's game paths: the GUI file and its textures.</summary>
    public static IReadOnlyList<string> ListPaths { get; } =
    [
        GetGamePath(ItemBoxList.GuiPath + ".gui"),
        .. ItemBoxList.TexturePaths.Select(x => GetGamePath(x + ".tex")),
    ];

    /// <summary>Every file, by its game path.</summary>
    public static IReadOnlyList<string> Paths { get; } = [BoxArcPath, .. ListPaths];

    /// <summary>The game path (<c>nativePC/...</c>, forward slashes) of a path relative to <c>nativePC</c>.</summary>
    public static string GetGamePath(string path) => $"{NativeDirectory}/{path.Replace('\\', '/')}";

    /// <summary>A file of a game install: <paramref name="path"/> is relative to its <c>nativePC</c> folder.</summary>
    public static string GetNativePath(string gamePath, string path) =>
        Path.Combine(gamePath, NativeDirectory, path.Replace('\\', Path.DirectorySeparatorChar));

    /// <summary>
    /// The files built from the games, by their game path: the box archive needs RE0's crate
    /// (<paramref name="re0GamePath"/>) and RE1HD's room archive, the list RE1HD's sub screen archives and RE0's
    /// inventory background. Both folders are only read.
    /// </summary>
    public static IReadOnlyList<(string GamePath, byte[] Data)> Build(string re0GamePath, string re1hdGamePath)
    {
        var list = ItemBoxList.BuildFiles(re1hdGamePath, re0GamePath).ToDictionary(x => GetGamePath(x.Path), x => x.Data);
        var result = new List<(string, byte[])> { (BoxArcPath, ItemBoxModel.BuildArc(re0GamePath, re1hdGamePath)) };
        foreach (var path in ListPaths)
            result.Add((path, list[path]));
        return result;
    }
}

/// <summary>
/// A game file is missing or not as expected: the message says which and what was wrong, for the person running the
/// tool. Other exceptions are bugs.
/// </summary>
public sealed class ItemBoxDataException(string message) : Exception(message);
