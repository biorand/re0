using System.Globalization;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;

namespace IntelOrca.Biohazard.BioRand.RE0.Rooms;

public static class ArklayIds
{
    private static readonly string[] StageCodes = ["tr", "sh", "dm", "ch", "bt", "pl"];

    public static string SceneToLongId(string scene)
    {
        if (scene.Length != 4)
            throw new ArgumentException($"Not a scene code: '{scene}'.", nameof(scene));
        var stage = Array.IndexOf(StageCodes, scene[..2]);
        if (stage < 0 || !byte.TryParse(scene[2..], NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out var room))
            throw new ArgumentException($"Not a scene code: '{scene}'.", nameof(scene));
        return $"{stage + 1:X2}-{room:X2}";
    }

    public static string LongIdToScene(string longId)
    {
        if (longId.Length != 5 || longId[2] != '-'
            || !byte.TryParse(longId[..2], NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out var stage)
            || !byte.TryParse(longId[3..], NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out var room)
            || stage < 1 || stage > StageCodes.Length)
        {
            throw new ArgumentException($"Not an RE0 long room id: '{longId}'.", nameof(longId));
        }
        return $"{StageCodes[stage - 1]}{room:x2}";
    }

    public static string DirectoryOf(string arklayKey)
    {
        var slash = arklayKey.IndexOf('/');
        return (slash < 0 ? arklayKey : arklayKey[..slash]).ToLowerInvariant();
    }

    public static string PlayerOf(string character) => character switch
    {
        Characters.Rebecca => "jill",
        Characters.Billy => "chris",
        _ => throw new ArgumentException($"Unknown character: '{character}'.", nameof(character)),
    };

    public static string CharacterOf(string player) => player switch
    {
        "jill" => Characters.Rebecca,
        "chris" => Characters.Billy,
        _ => throw new ArgumentException($"Unknown Arklay player: '{player}'.", nameof(player)),
    };
}

public sealed class ArklayRoomKeys
{
    private readonly Dictionary<string, string> _toArklay = new(StringComparer.Ordinal);
    private readonly Dictionary<string, string> _toMap = new(StringComparer.Ordinal);

    public ArklayRoomKeys(Map map)
    {
        foreach (var room in map.Rooms.Values)
        {
            var arklayKey = BuildKey(room);
            if (!_toMap.TryAdd(arklayKey, room.Key))
                throw new InvalidDataException($"Map rooms '{_toMap[arklayKey]}' and '{room.Key}' both export as Arklay room '{arklayKey}'.");
            _toArklay.Add(room.Key, arklayKey);
        }
    }

    public IEnumerable<string> MapKeys => _toArklay.Keys;

    public string ToArklay(string mapKey) =>
        _toArklay.TryGetValue(mapKey, out var key) ? key : throw new InvalidDataException($"Unknown map room '{mapKey}'.");

    public string ToMap(string arklayKey) =>
        _toMap.TryGetValue(arklayKey, out var key) ? key : throw new InvalidDataException($"Unknown Arklay room '{arklayKey}'.");

    private static string BuildKey(MapRoom room)
    {
        var baseKey = ArklayIds.SceneToLongId(room.GameId);
        if (room.Key == room.GameId)
            return baseKey;
        var prefix = room.GameId + "-";
        var part = room.Key.StartsWith(prefix, StringComparison.Ordinal) ? room.Key[prefix.Length..] : room.Key;
        return $"{baseKey}/{part.ToUpperInvariant()}";
    }
}
