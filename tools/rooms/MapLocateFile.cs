using System.Buffers.Binary;
using System.Globalization;
using System.Text;
using IntelOrca.Biohazard.BioRand.RE0.Mod;
using IntelOrca.Biohazard.Mt.Arc;

namespace IntelOrca.Biohazard.BioRand.RE0.Rooms;

/// <summary>
/// Parses RE0 HD's <c>.mloc</c> (<c>rMapLocate</c>) entries from <c>nativePC/arc/map/maploc.arc</c>,
/// giving each camera cut's map floor ID (<c>-1</c> for off-map <c>0xFF</c>).
/// </summary>
public sealed class MapLocateFile
{
    public const string ArcRelativePath = "arc/map/maploc.arc";
    public static uint ResourceTypeHash { get; } = ArcResourceTypes.GetHash("mloc");

    private MapLocateFile(int[] floorIds)
    {
        FloorIds = floorIds;
    }

    public IReadOnlyList<int> FloorIds { get; }

    public static ArcFile OpenArc(string gamePath)
    {
        var arcPath = ModBuilder.GetNativePath(gamePath, ArcRelativePath);
        if (!File.Exists(arcPath))
            throw new FileNotFoundException($"Missing {ArcRelativePath}.", arcPath);
        return new ArcFile(File.ReadAllBytes(arcPath));
    }

    public static MapLocateFile FromArc(ArcFile mapLocArc, string sceneCode)
    {
        var entryPath = $"map\\{sceneCode}";
        var idx = mapLocArc.IndexOf(entryPath, ResourceTypeHash);
        if (idx == -1)
            throw new InvalidDataException($"Map locate entry '{entryPath}' not found in maploc.arc.");
        return Parse(mapLocArc.GetFileData(idx).Span);
    }

    public static MapLocateFile Parse(ReadOnlySpan<byte> data)
    {
        if (data.Length < 9)
            throw new InvalidDataException(".mloc file is truncated.");
        if (Encoding.ASCII.GetString(data[..4]) != "mloc")
            throw new InvalidDataException("Invalid .mloc magic.");

        var version = BinaryPrimitives.ReadUInt32LittleEndian(data.Slice(4, 4));
        if (version != 1)
            throw new InvalidDataException($"Unsupported .mloc version: {version}.");

        var cutCount = data[8];
        if (data.Length != 9 + cutCount)
            throw new InvalidDataException($".mloc length {data.Length} does not match expected {9 + cutCount} for {cutCount} cuts.");

        var floorIds = new int[cutCount];
        for (var i = 0; i < cutCount; i++)
        {
            var raw = data[9 + i];
            floorIds[i] = raw == 0xFF ? -1 : raw;
        }

        return new MapLocateFile(floorIds);
    }

    public static string GetFloorLabel(int floorId) => floorId switch
    {
        11 => "3F",
        10 => "2F",
        9 => "1F",
        8 => "B1",
        7 => "B2",
        6 => "B3",
        5 => "B4",
        4 => "B5",
        3 => "B6",
        2 => "B7",
        1 => "B8",
        0 => "B9",
        -1 => "off-map",
        _ => floorId.ToString(CultureInfo.InvariantCulture),
    };
}
