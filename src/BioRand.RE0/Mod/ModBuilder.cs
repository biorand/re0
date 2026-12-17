using System.IO.Compression;
using IntelOrca.Biohazard.BioRand.RE0.Doors;
using IntelOrca.Biohazard.Mt.Arc;
using IntelOrca.Biohazard.Mt.Arrange;

namespace IntelOrca.Biohazard.BioRand.RE0.Mod;

/// <summary>
/// Builds the seed zip, which holds only the <c>dinput8.dll</c> loader (Resident Evil 0: Enhanced) and the mod
/// <c>mods/biorand.zip</c>. Installing a seed replaces <c>mods/biorand.zip</c> as a whole, so no
/// file of an older seed is left behind.
/// </summary>
/// <remarks>
/// <para>
/// The mod mirrors the game folder: game files go under <c>nativePC/</c>, and the loader makes the
/// game read <c>nativePC/&lt;path&gt;</c> from the mod instead of the game folder when the mod has
/// it, so no original game file is changed. Files for the loader (<c>patches.dat</c>,
/// <c>mod.ini</c>) and the seed's own files (<c>config.json</c>, <c>log.txt</c>) go at the
/// mod's root. Paths given to <see cref="AddFile"/> and returned by <see cref="BuildFiles"/> are
/// relative to the mod's root.
/// </para>
/// </remarks>
/// <remarks>
/// <para>
/// Changes to placement tables are given as <see cref="ArrangeEdits"/> (items, and later enemies);
/// the builder reads the vanilla <c>loctbl.arc</c> from the game folder and writes the edited
/// copy. Door changes are given as <see cref="DoorChanges"/>; the builder patches the room scripts in
/// the vanilla scene archives (<c>arc/scene</c>) and writes every changed archive. Other files are
/// added with <see cref="AddFile"/>.
/// </para>
/// </remarks>
public sealed class ModBuilder
{
    public const string LoaderFileName = "dinput8.dll";

    /// <summary>
    /// Path of the mod in the seed zip. The loader loads every zip and folder in <c>mods/</c>.
    /// </summary>
    public const string ModZipPath = "mods/biorand.zip";

    /// <summary>
    /// Folder of the game files in the mod, mirroring the game's <c>nativePC</c> folder.
    /// </summary>
    public const string NativeDirectory = "nativePC";

    /// <summary>
    /// The loader's debug options (warp, give, bot) for automated tests, read only from
    /// <c>&lt;game&gt;/enhanced-debug.ini</c>. Never part of a seed.
    /// </summary>
    public const string DebugIniFileName = "enhanced-debug.ini";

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
    /// Records to append to room blocks of the placement tables, applied after <see cref="ArrangeEdits"/>.
    /// </summary>
    public List<ArrangeAddition> ArrangeAdditions { get; } = [];

    /// <summary>
    /// Doors whose target changed (door randomizer).
    /// </summary>
    public List<DoorChange> DoorChanges { get; } = [];

    /// <summary>
    /// Static memory patches to write to <c>patches.dat</c> for the loader to apply.
    /// </summary>
    public List<MemoryPatch> MemoryPatches { get; } = [];

    /// <summary>
    /// Item boxes to place (the <c>Box</c> item box mode): obstacle records in <c>arrange\locfix00</c>,
    /// and an examine zone and trigger in each room's scene archives. The box model
    /// (<see cref="ItemBoxModel.ArcPath"/>) is added with <see cref="AddFile"/>.
    /// </summary>
    public List<ItemBoxPlacement> ItemBoxes { get; } = [];

    /// <summary>
    /// Adds a file to the mod. <paramref name="path"/> is relative to the mod's root and uses
    /// forward slashes, e.g. <c>log.txt</c> or <c>nativePC/arc/arrange/loctbl.arc</c>.
    /// </summary>
    public ModBuilder AddFile(string path, byte[] data)
    {
        if (IsDebugIni(path))
            throw new ArgumentException($"{DebugIniFileName} turns on the loader's test options and must never be in a seed.", nameof(path));
        _files[path] = data;
        return this;
    }

    /// <summary>
    /// True if the file name of <paramref name="path"/> is <see cref="DebugIniFileName"/> on Windows:
    /// either slash, any case, and trailing dots or spaces (which Windows drops from names). The
    /// loader never reads it from a mod; this keeps it out of seeds altogether.
    /// </summary>
    public static bool IsDebugIni(string path)
    {
        var name = path.Split('/', '\\')
            .Select(x => x.TrimEnd('.', ' '))
            .LastOrDefault(x => x.Length != 0);
        return string.Equals(name, DebugIniFileName, StringComparison.OrdinalIgnoreCase);
    }

    public static string GetNativePath(string gamePath, string path) =>
        Path.Combine(gamePath, "nativePC", path.Replace('\\', Path.DirectorySeparatorChar));

    /// <summary>
    /// Path in the mod of a <c>nativePC</c> file, e.g. <c>nativePC/arc/arrange/loctbl.arc</c>.
    /// </summary>
    public static string GetModPath(string path) => $"{NativeDirectory}/{path.Replace('\\', '/')}";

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
    /// Applies <see cref="ArrangeEdits"/>, then <see cref="ArrangeAdditions"/>, to the vanilla
    /// <c>loctbl.arc</c>. Tables without edits or additions keep their original compressed data.
    /// </summary>
    public byte[] BuildLocTbl()
    {
        var arc = VanillaLocTbl;
        var arcBuilder = arc.ToBuilder();
        var tables = new Dictionary<string, ArrangeFile>(StringComparer.OrdinalIgnoreCase);
        var names = ArrangeEdits.Select(x => x.Table)
            .Concat(ArrangeAdditions.Select(x => x.Table))
            .Distinct(StringComparer.OrdinalIgnoreCase);
        foreach (var name in names)
        {
            var table = ReadVanillaTable(name);
            var edits = ArrangeEdits.Where(x => string.Equals(x.Table, name, StringComparison.OrdinalIgnoreCase)).ToArray();
            if (edits.Length != 0)
                table = ArrangeEdit.ApplyAll(table, edits);
            var additions = ArrangeAdditions.Where(x => string.Equals(x.Table, name, StringComparison.OrdinalIgnoreCase)).ToArray();
            if (additions.Length != 0)
                table = ArrangeAddition.ApplyAll(table, additions);
            tables[name] = table;
        }
        if (ItemBoxes.Count != 0)
        {
            // Records are only added for the boxes, after any edit or addition of locfix00 (edits address vanilla indices).
            var locfix = (tables.TryGetValue(LocTbl.Obstacles, out var edited) ? edited : ReadVanillaTable(LocTbl.Obstacles)).ToBuilder();
            ItemBoxRooms.AddObstacles(locfix, ItemBoxes);
            tables[LocTbl.Obstacles] = locfix.ToArrangeFile();
        }
        foreach (var (name, table) in tables)
            arcBuilder.Replace(LocTbl.WithExtension(name), table.Data);
        return arcBuilder.ToArcFile().Data.ToArray();
    }

    /// <summary>
    /// The changed scene archives by name: room scripts with door changes (<see cref="DoorChanges"/>),
    /// then the item boxes' zones and triggers (<see cref="ItemBoxes"/>).
    /// </summary>
    public SortedDictionary<string, byte[]> BuildSceneArcs()
    {
        var table = DoorTable.LoadEmbedded();
        var result = DoorChanges.Count != 0
            ? DoorScriptPatcher.BuildSceneArcs(_gamePath, DoorChanges, table)
            : new SortedDictionary<string, byte[]>(StringComparer.Ordinal);
        if (ItemBoxes.Count == 0)
            return result;

        var arcs = new Dictionary<string, ArcFile>(StringComparer.Ordinal);
        foreach (var placement in ItemBoxes)
        {
            foreach (var name in ItemBoxRooms.GetSceneArcs(placement, table))
                arcs[name] = result.TryGetValue(name, out var patched) ? new ArcFile(patched) : ReadVanillaSceneArc(name);
            ItemBoxRooms.PatchSceneArcs(placement, table, arcs);
        }
        foreach (var (name, arc) in arcs)
            result[name] = arc.Data.ToArray();
        return result;
    }

    /// <summary>A vanilla scene archive from the game folder, e.g. <c>tr04</c>.</summary>
    public ArcFile ReadVanillaSceneArc(string name)
    {
        var path = GetNativePath(_gamePath, DoorScriptPatcher.GetSceneArcPath(name));
        if (!File.Exists(path))
            throw new RandomizerUserException($"Game file not found: nativePC/{DoorScriptPatcher.GetSceneArcPath(name)}. Check the game directory.");
        return new ArcFile(File.ReadAllBytes(path));
    }

    /// <summary>
    /// All files of the mod (<c>mods/biorand.zip</c>) by path relative to the mod's root.
    /// </summary>
    public IReadOnlyDictionary<string, byte[]> BuildFiles()
    {
        var files = new SortedDictionary<string, byte[]>(_files, StringComparer.Ordinal);
        if (ArrangeEdits.Count != 0 || ArrangeAdditions.Count != 0 || ItemBoxes.Count != 0)
            files[GetModPath(LocTbl.ArcPath)] = BuildLocTbl();
        foreach (var (name, data) in BuildSceneArcs())
            files[GetModPath(DoorScriptPatcher.GetSceneArcPath(name))] = data;
        if (MemoryPatches.Count != 0)
            files[MemoryPatchFile.FileName] = MemoryPatchFile.Write(MemoryPatches);
        if (files.Keys.FirstOrDefault(IsDebugIni) is { } debugIni)
            throw new InvalidOperationException($"{debugIni} turns on the loader's test options and must never be in a seed.");
        return files;
    }

    /// <summary>
    /// The mod, <c>mods/biorand.zip</c>: the files of <see cref="BuildFiles"/>, each compressed as
    /// <see cref="GetCompressionLevel"/> says.
    /// </summary>
    public byte[] BuildModZip() => CreateZip(BuildFiles().Select(x => (x.Key, x.Value, GetCompressionLevel(x.Key))));

    /// <summary>
    /// How a file of the mod is compressed in <c>mods/biorand.zip</c>. Archives (<c>.arc</c>) are
    /// stored, so the loader serves them straight from the zip and holds nothing in memory; a deflated
    /// file is inflated whole when the game opens it (biorand/re0#178). That costs size: an arc's
    /// entries are zlib streams, but its header is zero-padded to 0x8000 bytes, so deflate takes a
    /// vanilla arc to about 55% (<c>loctbl.arc</c> 76,900 to 41,890 bytes), and a seed with 24 arcs
    /// is about 0.8 MB bigger stored (1.69 MB instead of 0.90 MB). Everything else is deflated.
    /// </summary>
    public static CompressionLevel GetCompressionLevel(string path) =>
        path.EndsWith(".arc", StringComparison.OrdinalIgnoreCase) ? CompressionLevel.NoCompression : CompressionLevel.Optimal;

    /// <summary>
    /// The seed zip: <c>dinput8.dll</c> and <c>mods/biorand.zip</c>. The mod is stored as is (it is
    /// already compressed).
    /// </summary>
    public byte[] BuildZip() => CreateZip([
        (LoaderFileName, LoaderDll.GetBytes(), CompressionLevel.Optimal),
        (ModZipPath, BuildModZip(), CompressionLevel.NoCompression),
    ]);

    private static byte[] CreateZip(IEnumerable<(string Path, byte[] Data, CompressionLevel Level)> files)
    {
        using var ms = new MemoryStream();
        using (var zip = new ZipArchive(ms, ZipArchiveMode.Create, leaveOpen: true))
        {
            foreach (var (path, data, level) in files)
            {
                var entry = zip.CreateEntry(path, level);
                entry.LastWriteTime = EntryTime;
                using var stream = entry.Open();
                stream.Write(data);
            }
        }
        return ms.ToArray();
    }
}
