using System.Buffers.Binary;
using System.Text;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Mod;
using IntelOrca.Biohazard.Mt.Arc;

namespace IntelOrca.Biohazard.BioRand.RE0.Rooms;

public readonly record struct BgChangeRule(
    ushort FlagId,
    ushort VariantRoomId,
    string VariantCode,
    bool IsSelfRule);

public sealed record BgChangeRoom(
    ushort BaseRoomId,
    string BaseCode,
    IReadOnlyList<BgChangeRule> Rules);

/// <summary>
/// Parses RE0 HD's <c>scene/bgchange.bct2</c> table mapping story flags to variant scene IDs.
/// </summary>
public sealed class BgChangeTable
{
    public const string LooseRelativePath = "scene/bgchange.bct2";
    public const string ResidentArcRelativePath = "arc/game_systems/resident.arc";
    public const string ResidentArcEntryPath = "scene\\bgchange";
    public static uint ResourceTypeHash { get; } = ArcResourceTypes.GetHash("bct2");

    private readonly Dictionary<string, BgChangeRoom> _byBase;
    private readonly Dictionary<string, (string BaseCode, ushort FlagId)> _byVariant;

    private BgChangeTable(
        IReadOnlyList<BgChangeRoom> rooms,
        Dictionary<string, BgChangeRoom> byBase,
        Dictionary<string, (string BaseCode, ushort FlagId)> byVariant)
    {
        Rooms = rooms;
        _byBase = byBase;
        _byVariant = byVariant;
    }

    public IReadOnlyList<BgChangeRoom> Rooms { get; }

    public IReadOnlyDictionary<string, BgChangeRoom> RoomsByBase => _byBase;

    public bool TryGetVariant(string variantCode, out string baseCode, out ushort flagId)
    {
        if (_byVariant.TryGetValue(variantCode, out var info))
        {
            baseCode = info.BaseCode;
            flagId = info.FlagId;
            return true;
        }

        baseCode = "";
        flagId = 0;
        return false;
    }

    public IReadOnlyList<BgChangeRule> GetRulesForBase(string baseCode) =>
        _byBase.TryGetValue(baseCode, out var room) ? room.Rules : [];

    public static BgChangeTable LoadFromGame(string gamePath)
    {
        var loosePath = ModBuilder.GetNativePath(gamePath, LooseRelativePath);
        if (File.Exists(loosePath))
            return Parse(File.ReadAllBytes(loosePath));

        var residentPath = ModBuilder.GetNativePath(gamePath, ResidentArcRelativePath);
        if (!File.Exists(residentPath))
            throw new FileNotFoundException($"Missing bgchange.bct2 and {ResidentArcRelativePath}.", loosePath);

        var arc = new ArcFile(File.ReadAllBytes(residentPath));
        var idx = arc.IndexOf(ResidentArcEntryPath, ResourceTypeHash);
        if (idx == -1)
            throw new InvalidDataException($"Entry '{ResidentArcEntryPath}' not found in {residentPath}.");

        return Parse(arc.GetFileData(idx).Span);
    }

    public static BgChangeTable Parse(ReadOnlySpan<byte> data)
    {
        if (data.Length < 12)
            throw new InvalidDataException("bgchange.bct2 is truncated.");
        if (Encoding.ASCII.GetString(data[..4]) != "bct2")
            throw new InvalidDataException("Invalid bgchange.bct2 magic.");

        var version = BinaryPrimitives.ReadUInt32LittleEndian(data.Slice(4, 4));
        if (version != 1)
            throw new InvalidDataException($"Unsupported bgchange.bct2 version: {version}.");

        var roomCount = BinaryPrimitives.ReadUInt32LittleEndian(data.Slice(8, 4));
        var offset = 12;
        var rooms = new List<BgChangeRoom>((int)Math.Min(roomCount, 256));
        var byBase = new Dictionary<string, BgChangeRoom>(StringComparer.Ordinal);
        var byVariant = new Dictionary<string, (string BaseCode, ushort FlagId)>(StringComparer.Ordinal);

        for (uint i = 0; i < roomCount; i++)
        {
            if (offset + 4 > data.Length)
                throw new InvalidDataException($"bgchange.bct2 room header {i} is truncated.");

            var baseId = BinaryPrimitives.ReadUInt16LittleEndian(data.Slice(offset, 2));
            var ruleCount = BinaryPrimitives.ReadUInt16LittleEndian(data.Slice(offset + 2, 2));
            offset += 4;

            if (baseId >= RoomIds.GameplayRoomCount)
                throw new InvalidDataException($"bgchange.bct2 base room id {baseId} is out of range.");
            if (offset + ruleCount * 4 > data.Length)
                throw new InvalidDataException($"bgchange.bct2 rules for room {baseId} are truncated.");

            var baseCode = RoomIds.GetCode(baseId);
            var rules = new List<BgChangeRule>(ruleCount);
            for (var r = 0; r < ruleCount; r++)
            {
                var flagId = BinaryPrimitives.ReadUInt16LittleEndian(data.Slice(offset, 2));
                var variantId = BinaryPrimitives.ReadUInt16LittleEndian(data.Slice(offset + 2, 2));
                offset += 4;

                if (variantId >= RoomIds.GameplayRoomCount)
                    throw new InvalidDataException($"bgchange.bct2 variant room id {variantId} is out of range.");

                var variantCode = RoomIds.GetCode(variantId);
                var isSelf = variantId == baseId;
                rules.Add(new BgChangeRule(flagId, variantId, variantCode, isSelf));

                if (!isSelf && !byVariant.ContainsKey(variantCode))
                    byVariant[variantCode] = (baseCode, flagId);
            }

            var room = new BgChangeRoom(baseId, baseCode, rules);
            rooms.Add(room);
            byBase[baseCode] = room;
        }

        if (offset != data.Length)
            throw new InvalidDataException($"bgchange.bct2 has {data.Length - offset} trailing bytes.");

        return new BgChangeTable(rooms, byBase, byVariant);
    }
}
