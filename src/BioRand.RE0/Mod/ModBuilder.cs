using System.IO.Compression;
using IntelOrca.Biohazard.BioRand.RE0.Doors;
using IntelOrca.Biohazard.Mt.Arc;
using IntelOrca.Biohazard.Mt.Arrange;

namespace IntelOrca.Biohazard.BioRand.RE0.Mod;

public sealed class ModBuilder
{
    public const string LoaderFileName = "dinput8.dll";

    public const string ModZipPath = "mods/biorand.zip";

    public const string NativeDirectory = "nativePC";

    public const string DebugIniFileName = "biorand-debug.ini";

    private static readonly DateTimeOffset EntryTime = new(2025, 1, 28, 0, 0, 0, TimeSpan.Zero);

    private readonly string _gamePath;
    private readonly SortedDictionary<string, byte[]> _files = new(StringComparer.Ordinal);
    private ArcFile? _vanillaLocTbl;

    public ModBuilder(string gamePath)
    {
        _gamePath = gamePath;
    }

    public List<ArrangeEdit> ArrangeEdits { get; } = [];

    public List<ArrangeAddition> ArrangeAdditions { get; } = [];

    public List<DoorChange> DoorChanges { get; } = [];

    public List<MemoryPatch> MemoryPatches { get; } = [];

    public ModBuilder AddFile(string path, byte[] data)
    {
        if (IsDebugIni(path))
            throw new ArgumentException($"{DebugIniFileName} turns on the loader's test options and must never be in a seed.", nameof(path));
        _files[path] = data;
        return this;
    }

    public static bool IsDebugIni(string path)
    {
        var name = path.Split('/', '\\')
            .Select(x => x.TrimEnd('.', ' '))
            .LastOrDefault(x => x.Length != 0);
        return string.Equals(name, DebugIniFileName, StringComparison.OrdinalIgnoreCase);
    }

    public static string GetNativePath(string gamePath, string path) =>
        Path.Combine(gamePath, "nativePC", path.Replace('\\', Path.DirectorySeparatorChar));

    public static string GetModPath(string path) => $"{NativeDirectory}/{path.Replace('\\', '/')}";

    public ArcFile VanillaLocTbl => _vanillaLocTbl ??= ReadVanillaLocTbl();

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

    public byte[] BuildLocTbl()
    {
        var arc = VanillaLocTbl;
        var arcBuilder = arc.ToBuilder();
        var tables = ArrangeEdits.Select(x => x.Table)
            .Concat(ArrangeAdditions.Select(x => x.Table))
            .Distinct(StringComparer.OrdinalIgnoreCase);
        foreach (var name in tables)
        {
            var table = ReadVanillaTable(name);
            var edits = ArrangeEdits.Where(x => string.Equals(x.Table, name, StringComparison.OrdinalIgnoreCase)).ToArray();
            if (edits.Length != 0)
                table = ArrangeEdit.ApplyAll(table, edits);
            var additions = ArrangeAdditions.Where(x => string.Equals(x.Table, name, StringComparison.OrdinalIgnoreCase)).ToArray();
            if (additions.Length != 0)
                table = ArrangeAddition.ApplyAll(table, additions);
            arcBuilder.Replace(LocTbl.WithExtension(name), table.Data);
        }
        return arcBuilder.ToArcFile().Data.ToArray();
    }

    public IReadOnlyDictionary<string, byte[]> BuildFiles()
    {
        var files = new SortedDictionary<string, byte[]>(_files, StringComparer.Ordinal);
        if (ArrangeEdits.Count != 0 || ArrangeAdditions.Count != 0)
            files[GetModPath(LocTbl.ArcPath)] = BuildLocTbl();
        if (DoorChanges.Count != 0)
        {
            foreach (var (name, data) in DoorScriptPatcher.BuildSceneArcs(_gamePath, DoorChanges, DoorTable.LoadEmbedded()))
                files[GetModPath(DoorScriptPatcher.GetSceneArcPath(name))] = data;
        }
        if (MemoryPatches.Count != 0)
            files[MemoryPatchFile.FileName] = MemoryPatchFile.Write(MemoryPatches);
        if (files.Keys.FirstOrDefault(IsDebugIni) is { } debugIni)
            throw new InvalidOperationException($"{debugIni} turns on the loader's test options and must never be in a seed.");
        return files;
    }

    public byte[] BuildModZip() => CreateZip(BuildFiles().Select(x => (x.Key, x.Value, CompressionLevel.Optimal)));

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
