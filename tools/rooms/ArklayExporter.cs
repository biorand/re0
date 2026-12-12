using System.Globalization;
using System.Text;
using System.Text.Encodings.Web;
using System.Text.Json;
using System.Text.Json.Serialization;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;

namespace IntelOrca.Biohazard.BioRand.RE0.Rooms;

public sealed class ArklayExportBundle
{
    public required IReadOnlyList<(string Path, string Content)> Files { get; init; }

    public int RoomFileCount => Files.Count(f => f.Path.StartsWith(ArklayExporter.RoomRoot, StringComparison.Ordinal));

    public string GetFile(string path) =>
        Files.FirstOrDefault(f => f.Path == path).Content ?? throw new KeyNotFoundException(path);
}

public sealed class ArklayExporter
{
    public const string PackRoot = "games/re0";
    public const string MapFile = PackRoot + "/biorand/map.xml";
    public const string RoomRoot = PackRoot + "/room/";
    public const string SidecarFile = "re0-graph.json";
    public const int SidecarFormat = 1;

    private static readonly UTF8Encoding Utf8NoBom = new(encoderShouldEmitUTF8Identifier: false);

    private static readonly JsonSerializerOptions SidecarJsonOptions = new()
    {
        PropertyNamingPolicy = JsonNamingPolicy.CamelCase,
        DefaultIgnoreCondition = JsonIgnoreCondition.WhenWritingNull,
        Encoder = JavaScriptEncoder.UnsafeRelaxedJsonEscaping,
        WriteIndented = true,
        NewLine = "\n",
    };

    private readonly Map _map;
    private readonly ArklayRoomKeys _keys;
    private readonly IReadOnlyList<RoomIndexEntry> _scenes;

    private ArklayExporter(Map map, RoomDataIndex roomIndex)
    {
        _map = map;
        _keys = new ArklayRoomKeys(map);
        _scenes = roomIndex.Rooms;
    }

    public static string RoomFile(string directory) => $"{RoomRoot}{directory}/random.xml";

    public static ArklayExportBundle Generate(Map map, string roomsDirectory)
    {
        var indexPath = Path.Combine(roomsDirectory, "index.json");
        if (!File.Exists(indexPath))
            throw new FileNotFoundException($"Room index not found: {indexPath}", indexPath);
        var index = RoomDataJson.DeserializeIndex(File.ReadAllText(indexPath, Utf8NoBom));
        return Generate(map, index);
    }

    public static ArklayExportBundle Generate(Map map, RoomDataIndex roomIndex) =>
        new ArklayExporter(map, roomIndex).Build();

    public static void WriteOutput(ArklayExportBundle bundle, string outputDirectory)
    {
        ArgumentNullException.ThrowIfNull(bundle);
        foreach (var stale in FindStaleRoomFiles(bundle, outputDirectory))
        {
            File.Delete(stale);
            var dir = Path.GetDirectoryName(stale)!;
            if (!Directory.EnumerateFileSystemEntries(dir).Any())
                Directory.Delete(dir);
        }
        foreach (var (path, content) in bundle.Files)
        {
            var fullPath = Path.Combine(outputDirectory, path);
            Directory.CreateDirectory(Path.GetDirectoryName(fullPath)!);
            File.WriteAllText(fullPath, content, Utf8NoBom);
        }
    }

    public static IReadOnlyList<string> CheckOutput(ArklayExportBundle bundle, string outputDirectory)
    {
        ArgumentNullException.ThrowIfNull(bundle);
        var mismatches = new List<string>();
        foreach (var (path, expected) in bundle.Files)
        {
            var fullPath = Path.Combine(outputDirectory, path);
            if (!File.Exists(fullPath))
                mismatches.Add($"Missing {fullPath}");
            else if (!File.ReadAllBytes(fullPath).AsSpan().SequenceEqual(Utf8NoBom.GetBytes(expected)))
                mismatches.Add($"Differs: {fullPath}");
        }
        foreach (var stale in FindStaleRoomFiles(bundle, outputDirectory))
            mismatches.Add($"Unexpected {stale}");
        return mismatches;
    }

    private static IEnumerable<string> FindStaleRoomFiles(ArklayExportBundle bundle, string outputDirectory)
    {
        var roomRoot = new DirectoryInfo(Path.GetFullPath(outputDirectory));
        foreach (var segment in RoomRoot.Split('/', StringSplitOptions.RemoveEmptyEntries))
        {
            roomRoot = new DirectoryInfo(Path.Combine(roomRoot.FullName, segment));
            if (!roomRoot.Exists || roomRoot.LinkTarget != null)
                return [];
        }
        var expected = bundle.Files
            .Select(f => Path.GetFullPath(Path.Combine(outputDirectory, f.Path)))
            .ToHashSet(StringComparer.Ordinal);
        var expectedIgnoringCase = expected.ToHashSet(StringComparer.OrdinalIgnoreCase);
        return EnumerateRoomFiles(roomRoot)
            .Where(f => !expected.Contains(f)
                && !(expectedIgnoringCase.TryGetValue(f, out var canonical) && IsSameFileOnDisk(canonical)))
            .Order(StringComparer.Ordinal)
            .ToArray();
    }

    private static IEnumerable<string> EnumerateRoomFiles(DirectoryInfo directory) =>
        directory.EnumerateFiles("random.xml")
            .Select(f => f.FullName)
            .Concat(directory.EnumerateDirectories()
                .Where(d => d.LinkTarget == null)
                .SelectMany(EnumerateRoomFiles));

    // On a case-insensitive filesystem the canonical path resolves although no directory entry has its spelling.
    private static bool IsSameFileOnDisk(string canonical)
    {
        var directory = Path.GetDirectoryName(canonical)!;
        return File.Exists(canonical)
            && !Directory.GetDirectories(Path.GetDirectoryName(directory)!).Contains(directory, StringComparer.Ordinal);
    }

    private ArklayExportBundle Build()
    {
        var files = new List<(string Path, string Content)>
        {
            (MapFile, BuildMapXml().ToDocument()),
        };
        var sidecarRooms = new List<SidecarRoom>();
        foreach (var group in RoomsByDirectory())
        {
            var random = new ArklayXmlElement("random");
            foreach (var room in group.Rooms)
            {
                random.Add(BuildRoom(room, out var sidecar));
                sidecarRooms.Add(sidecar);
            }
            files.Add((RoomFile(group.Directory), random.ToDocument()));
        }
        files.Add((SidecarFile, BuildSidecar(sidecarRooms)));
        files.Sort((a, b) => string.CompareOrdinal(a.Path, b.Path));
        return new ArklayExportBundle { Files = files };
    }

    private IEnumerable<(string Directory, IReadOnlyList<MapRoom> Rooms)> RoomsByDirectory()
    {
        var canonical = _scenes.Where(s => !s.IsVariant).Select(s => s.Id).ToHashSet(StringComparer.Ordinal);
        foreach (var room in _map.Rooms.Values)
        {
            if (!canonical.Contains(room.GameId))
                throw new InvalidDataException($"Map room '{room.Key}' uses scene '{room.GameId}', which has no canonical room in data/rooms.");
        }
        return _map.Rooms.Values
            .Select((room, order) => (Room: room, Order: order, Key: _keys.ToArklay(room.Key)))
            .GroupBy(x => ArklayIds.DirectoryOf(x.Key))
            .OrderBy(g => g.Key, StringComparer.Ordinal)
            .Select(g => (g.Key, (IReadOnlyList<MapRoom>)g
                .OrderBy(x => x.Room.Key == x.Room.GameId ? 0 : 1)
                .ThenBy(x => x.Order)
                .Select(x => x.Room)
                .ToArray()));
    }

    private ArklayXmlElement BuildMapXml()
    {
        var begin = _map.BeginRoom ?? throw new InvalidDataException("The map has no room tagged 'begin'.");
        var end = _map.EndRoom ?? throw new InvalidDataException("The map has no room tagged 'end'.");
        var items = new ArklayXmlElement("items");
        foreach (var (id, item) in _map.Items.OrderBy(x => x.Key))
        {
            items.Add(new ArklayXmlElement("item")
                .Attr("id", RequireByte(id, $"item {id}"))
                .Attr("name", item.Name)
                .Attr("kind", item.Kind)
                .Attr("max", RequireUInt16(item.Max, $"item {id} max"))
                .Attr("ammo", item.Ammo is { Length: > 0 } ammo ? string.Join(' ', ammo) : null)
                .Attr("group", item.Group != 0 ? item.Group : null)
                .Attr("amount", item.Amount is int catalogueAmount ? RequireByte(catalogueAmount, $"item {id} amount") : null));
        }
        return new ArklayXmlElement("map")
            .Add(new ArklayXmlElement("begin-end")
                .Attr("start", _keys.ToArklay(begin.Key))
                .Attr("end", _keys.ToArklay(end.Key)))
            .Add(items);
    }

    private ArklayXmlElement BuildRoom(MapRoom room, out SidecarRoom sidecar)
    {
        var key = _keys.ToArklay(room.Key);
        var player = room.Character != null ? ArklayIds.PlayerOf(room.Character) : null;
        var element = new ArklayXmlElement("room")
            .Attr("key", key)
            .Attr("name", room.Name)
            .Attr("tags", room.Tags.Length > 0 ? string.Join(' ', room.Tags) : null)
            .Attr("player", player);

        var sidecarDoors = new List<SidecarDoor>();
        for (var i = 0; i < room.Doors.Length; i++)
        {
            var door = room.Doors[i];
            var (kept, dropped) = TranslateRequires(door.Requires, $"door {i} of '{room.Key}'");
            var randomize = door.Randomize == false || room.DoorRandoDisabled != null ? "false" : null;
            element.Add(new ArklayXmlElement("door")
                .Attr("id", door.Id is int id ? RequireByte(id, $"door {i} of '{room.Key}'") : null)
                .Attr("name", door.Name)
                .Attr("target", ResolveTarget(room, door))
                .Attr("kind", door.Kind)
                .Attr("randomize", randomize)
                .Attr("requires", JoinOrNull(kept)));
            if (dropped != null || door.Reason != null || door.Randomize != null)
                sidecarDoors.Add(new SidecarDoor(i, door.Id, door.Randomize, door.Reason, dropped));
        }

        var sidecarFlags = new List<SidecarFlag>();
        foreach (var flag in room.Flags)
        {
            var (kept, dropped) = TranslateRequires(flag.Requires, $"flag '{flag.Name}'");
            element.Add(new ArklayXmlElement("flag")
                .Attr("name", flag.Name)
                .Attr("requires", JoinOrNull(kept)));
            if (dropped != null)
                sidecarFlags.Add(new SidecarFlag(flag.Name ?? "", dropped));
        }

        var sidecarItems = new List<SidecarItem>();
        foreach (var item in room.Items)
        {
            var (kept, dropped) = TranslateRequires(item.Requires, $"item {item.Id} of '{room.Key}'");
            element.Add(new ArklayXmlElement("item")
                .Attr("id", RequireByte(item.Id, $"item {item.Id} of '{room.Key}'"))
                .Attr("type", item.Item is int type ? RequireByte(type, $"item {item.Id} of '{room.Key}'") : null)
                .Attr("amount", item.Count is <= 255 ? item.Count : null)
                .Attr("group", item.Group != 0 ? item.Group : null)
                .Attr("name", item.Name)
                .Attr("requires", JoinOrNull(kept))
                .Attr("optional", item.Optional ? "true" : null));
            var wideAmount = item.Count is > 255 ? item.Count : null;
            if (dropped != null || item.Fixed || item.AllowedKeys != null || wideAmount != null)
                sidecarItems.Add(new SidecarItem(item.Id, wideAmount, item.Fixed ? true : null, item.AllowedKeys, dropped));
        }

        sidecar = new SidecarRoom(
            key,
            room.Key,
            room.GameId,
            room.Character,
            player,
            room.Split,
            room.DoorRandoDisabled,
            NullIfEmpty(sidecarDoors),
            NullIfEmpty(sidecarItems),
            NullIfEmpty(sidecarFlags));
        return element;
    }

    private string ResolveTarget(MapRoom room, MapDoor door)
    {
        var target = _map.GetRoom(door.Target) ?? throw new InvalidDataException($"Door of '{room.Key}' targets unknown room '{door.Target}'.");
        var targetKey = _keys.ToArklay(target.Key);
        var forward = room.Doors.Where(d => d.Target == target.Key).ToList();
        var reverse = target.Doors.Where(d => d.Target == room.Key).ToList();
        if (forward.Count != reverse.Count)
            return targetKey;
        var index = forward.IndexOf(door);
        if (target == room)
        {
            // A door that leads back into its own room pairs with a neighbouring door of that room, never with itself.
            var partner = index ^ 1;
            if (partner >= reverse.Count)
                return targetKey;
            index = partner;
        }
        var far = reverse[index];
        return far.Id is int farId ? $"{targetKey}:{farId.ToString(CultureInfo.InvariantCulture)}" : targetKey;
    }

    private (string[] Kept, string[]? Dropped) TranslateRequires(string[] requires, string context)
    {
        var kept = new List<string>();
        var dropped = new List<string>();
        foreach (var raw in requires)
        {
            var requirement = MapRequirement.Parse(raw);
            switch (requirement.Kind)
            {
                case MapRequirementKind.Item:
                    if (_map.GetItem(requirement.ItemId) == null)
                        throw new InvalidDataException($"{context} requires unknown item {requirement.ItemId}.");
                    kept.Add($"item({RequireByte(requirement.ItemId, context)})");
                    break;
                case MapRequirementKind.Flag:
                    kept.Add(requirement.ToString());
                    break;
                case MapRequirementKind.Room:
                    kept.Add($"room({_keys.ToArklay(requirement.Value)})");
                    break;
                default:
                    dropped.Add(requirement.ToString());
                    break;
            }
        }
        return (kept.ToArray(), dropped.Count > 0 ? dropped.ToArray() : null);
    }

    private string BuildSidecar(List<SidecarRoom> rooms)
    {
        var characters = _map.Characters
            .Select(kv => new SidecarCharacter(
                kv.Key,
                ArklayIds.PlayerOf(kv.Key),
                kv.Value.Join != null ? _keys.ToArklay(kv.Value.Join) : null,
                kv.Value.Inventory.Select(e => new SidecarInventory(e.Item, e.Count)).ToArray()))
            .ToArray();
        var splits = _map.Splits
            .Select(kv => new SidecarSplit(
                kv.Key,
                _keys.ToArklay(kv.Value.From),
                kv.Value.Requires.Select(r => TranslateAtom(r)).ToArray(),
                kv.Value.Sides
                    .Select(side => new SidecarSplitSide(
                        side.Key,
                        ArklayIds.PlayerOf(side.Key),
                        _keys.ToArklay(side.Value.Begin),
                        _keys.ToArklay(side.Value.End)))
                    .ToArray()))
            .ToArray();
        var exported = rooms.Select(r => r.Scene).ToHashSet(StringComparer.Ordinal);
        var scenes = _scenes
            .Where(s => !s.IsVariant && exported.Contains(s.Id))
            .OrderBy(s => s.RoomId)
            .Select(s => new SidecarScene(
                s.Id,
                ArklayIds.DirectoryOf(ArklayIds.SceneToLongId(s.Id)),
                NullIfEmpty(_scenes
                    .Where(v => v.IsVariant && v.Base == s.Id)
                    .OrderBy(v => v.RoomId)
                    .Select(v => new SidecarVariant(v.Id, ArklayIds.SceneToLongId(v.Id), v.VariantFlag))
                    .ToList())))
            .ToArray();
        var document = new SidecarDocument(
            SidecarFormat,
            PackRoot,
            new SortedDictionary<string, string>(StringComparer.Ordinal)
            {
                [Characters.Rebecca] = ArklayIds.PlayerOf(Characters.Rebecca),
                [Characters.Billy] = ArklayIds.PlayerOf(Characters.Billy),
            },
            characters,
            splits,
            scenes,
            rooms.OrderBy(r => r.Key, StringComparer.Ordinal).ToArray());
        return JsonSerializer.Serialize(document, SidecarJsonOptions) + "\n";
    }

    private string TranslateAtom(string raw)
    {
        var requirement = MapRequirement.Parse(raw);
        return requirement.Kind == MapRequirementKind.Room
            ? $"room({_keys.ToArklay(requirement.Value)})"
            : requirement.ToString();
    }

    private static int RequireByte(int value, string context) =>
        value is >= 0 and <= 255 ? value : throw new InvalidDataException($"{context}: {value} does not fit in a byte.");

    private static int RequireUInt16(int value, string context) =>
        value is >= 0 and <= ushort.MaxValue ? value : throw new InvalidDataException($"{context}: {value} does not fit in 16 bits.");

    private static string? JoinOrNull(string[] atoms) => atoms.Length > 0 ? string.Join(' ', atoms) : null;

    private static T[]? NullIfEmpty<T>(List<T> list) => list.Count > 0 ? list.ToArray() : null;
}

internal sealed record SidecarDocument(
    int Format,
    string Pack,
    SortedDictionary<string, string> Players,
    SidecarCharacter[] Characters,
    SidecarSplit[] Splits,
    SidecarScene[] Scenes,
    SidecarRoom[] Rooms);

internal sealed record SidecarCharacter(string Name, string Player, string? Join, SidecarInventory[] Inventory);

internal sealed record SidecarInventory(int Item, int Count);

internal sealed record SidecarSplit(string Name, string From, string[] Requires, SidecarSplitSide[] Sides);

internal sealed record SidecarSplitSide(string Character, string Player, string Begin, string End);

internal sealed record SidecarScene(string Scene, string Directory, SidecarVariant[]? Variants);

internal sealed record SidecarVariant(string Scene, string LongId, int? Flag);

internal sealed record SidecarRoom(
    string Key,
    string MapKey,
    string Scene,
    string? Character,
    string? Player,
    string? Split,
    string? DoorRandoDisabled,
    SidecarDoor[]? Doors,
    SidecarItem[]? Items,
    SidecarFlag[]? Flags);

internal sealed record SidecarDoor(int Index, int? Id, bool? Randomize, string? Reason, string[]? Dropped);

internal sealed record SidecarItem(int Id, int? Amount, bool? Fixed, int[]? AllowedKeys, string[]? Dropped);

internal sealed record SidecarFlag(string Name, string[] Dropped);
