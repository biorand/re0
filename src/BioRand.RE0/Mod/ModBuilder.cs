using System.IO.Compression;
using IntelOrca.Biohazard.BioRand.RE0.Doors;
using IntelOrca.Biohazard.Mt.Arc;
using IntelOrca.Biohazard.Mt.Arrange;

namespace IntelOrca.Biohazard.BioRand.RE0.Mod;

/// <summary>
/// Builds the mod zip: the <c>dinput8.dll</c> loader plus a <c>biorand/</c> overlay that mirrors
/// <c>nativePC/</c>. The loader makes the game read <c>biorand/&lt;path&gt;</c> instead of
/// <c>nativePC/&lt;path&gt;</c> when it exists, so no original game file is changed.
/// </summary>
/// <remarks>
/// Changes to placement tables are given as <see cref="ArrangeEdits"/> (items, and later enemies);
/// the builder reads the vanilla <c>loctbl.arc</c> from the game folder and writes the edited
/// copy. Door changes are given as <see cref="DoorChanges"/>; the builder patches the room scripts in
/// the vanilla scene archives (<c>arc/scene</c>) and writes every changed archive. Other files are
/// added with <see cref="AddFile"/>.
/// </remarks>
public sealed class ModBuilder
{
    public const string OverlayDirectory = "biorand";
    public const string LoaderFileName = "dinput8.dll";

    /// <summary>
    /// The loader's debug options (warp, give) for automated tests. Never part of a mod.
    /// </summary>
    public const string DebugIniPath = $"{OverlayDirectory}/debug.ini";

    /// <summary>
    /// Timestamp of every zip entry, so the same input gives the same zip.
    /// </summary>
    private static readonly DateTimeOffset EntryTime = new(2025, 1, 28, 0, 0, 0, TimeSpan.Zero);

    private readonly string _gamePath;
    private readonly SortedDictionary<string, byte[]> _files = new(StringComparer.Ordinal);
    private ArcFile? _vanillaLocTbl;

    public ModBuilder(string gamePath)
    {
        _gamePath = gamePath;
    }

    /// <summary>
    /// Record edits to apply to the placement tables in <c>loctbl.arc</c>.
    /// </summary>
    public List<ArrangeEdit> ArrangeEdits { get; } = [];

    /// <summary>
    /// Doors whose target changed (door randomizer).
    /// </summary>
    public List<DoorChange> DoorChanges { get; } = [];

    /// <summary>
    /// Static memory patches to write to <c>biorand/patches.dat</c> for the loader to apply.
    /// </summary>
    public List<MemoryPatch> MemoryPatches { get; } = [];

    /// <summary>
    /// Adds a file to the zip. <paramref name="path"/> uses forward slashes, e.g. <c>biorand/log.txt</c>.
    /// </summary>
    public ModBuilder AddFile(string path, byte[] data)
    {
        if (IsDebugIni(path))
            throw new ArgumentException($"{DebugIniPath} turns on the loader's test options and must never be in a mod.", nameof(path));
        _files[path] = data;
        return this;
    }

    /// <summary>
    /// True if <paramref name="path"/> would extract to <see cref="DebugIniPath"/> on Windows: either slash,
    /// any case, empty or <c>.</c> segments, and trailing dots or spaces (which Windows drops from names).
    /// </summary>
    public static bool IsDebugIni(string path)
    {
        var segments = path.Split('/', '\\')
            .Select(x => x.TrimEnd('.', ' '))
            .Where(x => x.Length != 0);
        return string.Equals(string.Join('/', segments), DebugIniPath, StringComparison.OrdinalIgnoreCase);
    }

    public static string GetNativePath(string gamePath, string path) =>
        Path.Combine(gamePath, "nativePC", path.Replace('\\', Path.DirectorySeparatorChar));

    /// <summary>
    /// Zip path of the overlay copy of a <c>nativePC</c> file, e.g. <c>biorand/arc/arrange/loctbl.arc</c>.
    /// </summary>
    public static string GetOverlayPath(string path) => $"{OverlayDirectory}/{path.Replace('\\', '/')}";

    /// <summary>
    /// The vanilla <c>loctbl.arc</c> from the game folder.
    /// </summary>
    public ArcFile VanillaLocTbl => _vanillaLocTbl ??= ReadVanillaLocTbl();

    /// <summary>
    /// Reads a vanilla placement table (see <see cref="LocTbl"/>), e.g. to find the records to edit.
    /// </summary>
    public ArrangeFile ReadVanillaTable(string table)
    {
        var path = LocTbl.WithExtension(table);
        if (VanillaLocTbl.IndexOf(path) == -1)
            throw new InvalidOperationException($"{path} is not in {LocTbl.ArcPath}.");
        return new ArrangeFile(VanillaLocTbl.GetFileData(path));
    }

    private ArcFile ReadVanillaLocTbl()
    {
        var vanillaPath = GetNativePath(_gamePath, LocTbl.ArcPath);
        if (!File.Exists(vanillaPath))
            throw new RandomizerUserException($"Game file not found: nativePC/{LocTbl.ArcPath.Replace('\\', '/')}. Check the game directory.");
        return new ArcFile(File.ReadAllBytes(vanillaPath));
    }

    /// <summary>
    /// Applies <see cref="ArrangeEdits"/> to the vanilla <c>loctbl.arc</c>. Tables without edits
    /// keep their original compressed data.
    /// </summary>
    public byte[] BuildLocTbl()
    {
        var arc = VanillaLocTbl;
        var arcBuilder = arc.ToBuilder();
        foreach (var group in ArrangeEdits.GroupBy(x => x.Table, StringComparer.OrdinalIgnoreCase))
        {
            var table = ArrangeEdit.ApplyAll(ReadVanillaTable(group.Key), group);
            arcBuilder.Replace(LocTbl.WithExtension(group.Key), table.Data);
        }
        return arcBuilder.ToArcFile().Data.ToArray();
    }

    /// <summary>
    /// All files of the mod by zip path.
    /// </summary>
    public IReadOnlyDictionary<string, byte[]> BuildFiles()
    {
        var files = new SortedDictionary<string, byte[]>(_files, StringComparer.Ordinal);
        if (ArrangeEdits.Count != 0)
            files[GetOverlayPath(LocTbl.ArcPath)] = BuildLocTbl();
        if (DoorChanges.Count != 0)
        {
            foreach (var (name, data) in DoorScriptPatcher.BuildSceneArcs(_gamePath, DoorChanges, DoorTable.LoadEmbedded()))
                files[GetOverlayPath(DoorScriptPatcher.GetSceneArcPath(name))] = data;
        }
        if (MemoryPatches.Count != 0)
            files[MemoryPatchFile.ModPath] = MemoryPatchFile.Write(MemoryPatches);
        files[LoaderFileName] = LoaderDll.GetBytes();
        if (files.Keys.FirstOrDefault(IsDebugIni) is { } debugIni)
            throw new InvalidOperationException($"{debugIni} turns on the loader's test options and must never be in a mod.");
        return files;
    }

    public byte[] BuildZip()
    {
        using var ms = new MemoryStream();
        using (var zip = new ZipArchive(ms, ZipArchiveMode.Create, leaveOpen: true))
        {
            foreach (var (path, data) in BuildFiles())
            {
                var entry = zip.CreateEntry(path, CompressionLevel.Optimal);
                entry.LastWriteTime = EntryTime;
                using var stream = entry.Open();
                stream.Write(data);
            }
        }
        return ms.ToArray();
    }
}
