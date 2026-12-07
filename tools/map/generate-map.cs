#:project ../../lib/biohazard-utils/src/IntelOrca.Biohazard/IntelOrca.Biohazard.csproj
#:property PublishAot=false
#:property Nullable=enable

// Generates src/BioRand.RE0/data/map.json from:
//   data/map.draft.json         rooms, names and door targets extracted from the room scripts
//   tools/map/overrides.jsonc   hand-curated locks, items, splits, character requirements and
//                               door randomizer tags
//   arrange\loctbl0100          Normal pickups, read from the game's nativePC/arc/arrange/loctbl.arc
//
// Usage (from the repository root):
//   dotnet run tools/map/generate-map.cs -- --game <RE0 install folder>
//
// The game folder is only read. See tools/map/README.md.

using System.Text;
using System.Text.Encodings.Web;
using System.Text.Json;
using System.Text.Json.Nodes;
using IntelOrca.Biohazard.Mt.Arc;
using IntelOrca.Biohazard.Mt.Arrange;

var options = ParseArgs(args);
var root = FindRepositoryRoot();
var draftPath = options.GetValueOrDefault("draft") ?? Path.Combine(root, "data", "map.draft.json");
var overridesPath = options.GetValueOrDefault("overrides") ?? Path.Combine(root, "tools", "map", "overrides.jsonc");
var outputPath = options.GetValueOrDefault("out") ?? Path.Combine(root, "src", "BioRand.RE0", "data", "map.json");
var gamePath = options.GetValueOrDefault("game")
    ?? throw new ToolException("Usage: dotnet run tools/map/generate-map.cs -- --game <RE0 install folder>");

var draft = ReadJson(draftPath);
var overrides = ReadJson(overridesPath);
var loctbl = new ArrangeFile(ReadLoctbl(gamePath, LocTbl.Normal));

var generator = new MapGenerator(draft, overrides, loctbl);
var map = generator.Generate();
foreach (var warning in generator.Warnings)
    Console.Error.WriteLine($"warning: {warning}");
if (generator.Errors.Count != 0)
{
    foreach (var error in generator.Errors)
        Console.Error.WriteLine($"error: {error}");
    return 1;
}

File.WriteAllText(outputPath, JsonFormatter.Format(map) + "\n");
Console.WriteLine($"Wrote {Path.GetRelativePath(root, outputPath)}: {generator.Summary}");
return 0;

static Dictionary<string, string> ParseArgs(string[] args)
{
    var result = new Dictionary<string, string>();
    for (var i = 0; i < args.Length; i++)
    {
        if (!args[i].StartsWith("--") || i + 1 >= args.Length)
            throw new ToolException($"Unexpected argument: {args[i]}");
        result[args[i][2..]] = args[++i];
    }
    return result;
}

static string FindRepositoryRoot()
{
    var dir = new DirectoryInfo(Environment.CurrentDirectory);
    while (dir != null && !File.Exists(Path.Combine(dir.FullName, "biorand-re0.slnx")))
        dir = dir.Parent;
    return dir?.FullName ?? throw new ToolException("Run this from inside the repository.");
}

static JsonObject ReadJson(string path)
{
    var documentOptions = new JsonDocumentOptions { CommentHandling = JsonCommentHandling.Skip, AllowTrailingCommas = true };
    return JsonNode.Parse(File.ReadAllText(path), documentOptions: documentOptions)!.AsObject();
}

static byte[] ReadLoctbl(string gamePath, string entryPath)
{
    var arcPath = Path.Combine(gamePath, "nativePC", "arc", "arrange", "loctbl.arc");
    if (!File.Exists(arcPath))
        throw new ToolException($"Not found: {arcPath}");
    var arc = new ArcFile(File.ReadAllBytes(arcPath));
    var index = arc.Entries.ToList().FindIndex(x => x.Path.Equals(entryPath, StringComparison.OrdinalIgnoreCase));
    if (index == -1)
        throw new ToolException($"{entryPath} not found in {arcPath}");
    return arc.GetFileData(index).ToArray();
}

/// <summary>
/// Builds the map JSON. All checks report every problem at once instead of stopping at the first.
/// </summary>
sealed class MapGenerator(JsonObject draft, JsonObject overrides, ArrangeFile loctbl)
{
    private const int ScriptLocationBase = 100;
    private const float PlaceholderHeight = 10000;

    // Spawn flags of the bonus unlockables (Magnum Revolver, Machinegun Ammo, infinite Molotov).
    private static readonly int[] BonusSpawnFlags = [160, 161, 162];
    private static readonly string[] FixedKinds = ["map", "document"];

    private static readonly (string Code, int Base)[] Stages =
        [("tr", 0), ("sh", 36), ("dm", 86), ("ch", 99), ("bt", 132), ("pl", 141)];

    public List<string> Errors { get; } = [];
    public List<string> Warnings { get; } = [];
    public string Summary { get; private set; } = "";

    private JsonObject Items => overrides["items"]!.AsObject();
    private JsonObject RoomOverrides => overrides["rooms"]?.AsObject() ?? [];
    private JsonObject NodeDefinitions => overrides["nodes"]?.AsObject() ?? [];
    private JsonObject DoorRando => overrides["doorRando"]?.AsObject() ?? [];

    public JsonObject Generate()
    {
        var draftRooms = draft["rooms"]!.AsObject();
        var sides = GetSides();
        var nodes = new List<(string Key, JsonObject Node)>();

        foreach (var (code, value) in draftRooms)
        {
            var draftRoom = value!.AsObject();
            var roomOverride = RoomOverrides[code]?.AsObject() ?? [];
            var roomNodes = new Dictionary<string, JsonObject> { [code] = CreateNode(code, code, draftRoom, roomOverride, sides) };
            foreach (var (key, definition) in NodeDefinitions)
            {
                if (definition!["id"]?.GetValue<string>() == code)
                    roomNodes[key] = CreateExtraNode(key, definition.AsObject(), sides);
            }

            AddDoors(code, draftRoom, roomOverride, roomNodes);
            AddItems(code, draftRoom, roomOverride, roomNodes);
            AddFlags(code, roomOverride, roomNodes);
            nodes.AddRange(roomNodes.Select(x => (x.Key, x.Value)));
        }

        foreach (var key in NodeDefinitions.Select(x => x.Key))
        {
            if (!nodes.Any(x => x.Key == key))
                Errors.Add($"Node {key}: its id is not a room in the draft.");
        }
        foreach (var (code, _) in RoomOverrides)
        {
            if (!draftRooms.ContainsKey(code))
                Errors.Add($"Override for unknown room {code}.");
        }
        CheckDoorRando(draftRooms);

        var rooms = new JsonObject();
        foreach (var (key, node) in nodes)
            rooms[key] = Prune(node);

        CheckDoorPairs(rooms);
        CheckSpawnFlags();
        CheckItemsDefined(rooms);

        var locations = rooms.Sum(x => x.Value!["items"]?.AsArray().Count ?? 0);
        var fixedCount = rooms.Sum(x => x.Value!["items"]?.AsArray().Count(i => i!["fixed"]?.GetValue<bool>() == true) ?? 0);
        var optionalCount = rooms.Sum(x => x.Value!["items"]?.AsArray().Count(i => i!["optional"]?.GetValue<bool>() == true) ?? 0);
        Summary = $"{rooms.Count} nodes, {locations} item locations ({fixedCount} fixed, {optionalCount} optional)";

        return new JsonObject
        {
            ["items"] = Items.DeepClone(),
            ["characters"] = overrides["characters"]!.DeepClone(),
            ["splits"] = overrides["splits"]!.DeepClone(),
            ["rooms"] = rooms,
        };
    }

    private Dictionary<string, (string Split, string Character)> GetSides()
    {
        var result = new Dictionary<string, (string, string)>();
        foreach (var (side, list) in overrides["sides"]?.AsObject() ?? [])
        {
            var parts = side.Split('/');
            foreach (var room in list!.AsArray())
                result[room!.GetValue<string>()] = (parts[0], parts[1]);
        }
        return result;
    }

    private JsonObject CreateNode(string key, string code, JsonObject draftRoom, JsonObject roomOverride, Dictionary<string, (string Split, string Character)> sides)
    {
        var tags = new JsonArray();
        if (draftRoom["tags"]?.AsArray().Any(x => x!.GetValue<string>() == "save") == true)
            tags.Add("save");
        foreach (var tag in roomOverride["tags"]?.AsArray() ?? [])
            tags.Add(tag!.GetValue<string>());

        var node = new JsonObject
        {
            ["name"] = overrides["names"]?[code]?.GetValue<string>() ?? draftRoom["name"]!.GetValue<string>(),
            ["tags"] = tags,
        };
        if (sides.TryGetValue(key, out var side))
        {
            node["character"] = side.Character;
            node["split"] = side.Split;
        }
        AddDoorRando(code, node);
        node["doors"] = new JsonArray();
        node["items"] = new JsonArray();
        node["flags"] = new JsonArray();
        return node;
    }

    /// <summary>
    /// The <c>doorRando</c> section as tags on a room node: <c>door-start</c> on start rooms (the
    /// room's own node only) and <c>doorRandoDisabled</c> with the reason on every node of a room
    /// that is left out.
    /// </summary>
    private void AddDoorRando(string code, JsonObject node, bool isExtraNode = false)
    {
        var startRooms = DoorRando["startRooms"]?.AsArray().Select(x => x!.GetValue<string>()) ?? [];
        if (!isExtraNode && startRooms.Contains(code))
            node["tags"]!.AsArray().Add("door-start");
        var reason = DoorRando["disabledRooms"]?[code]?.GetValue<string>()
            ?? DoorRando["disabledStages"]?[code[..2]]?.GetValue<string>();
        if (reason != null)
            node["doorRandoDisabled"] = reason;
    }

    private void CheckDoorRando(JsonObject draftRooms)
    {
        var startRooms = DoorRando["startRooms"]?.AsArray().Select(x => x!.GetValue<string>()).ToArray() ?? [];
        foreach (var code in startRooms)
        {
            if (!draftRooms.ContainsKey(code))
                Errors.Add($"doorRando: unknown start room {code}.");
            else if (DoorRando["disabledRooms"]?[code] != null || DoorRando["disabledStages"]?[code[..2]] != null)
                Errors.Add($"doorRando: start room {code} is disabled.");
        }
        foreach (var (code, _) in DoorRando["disabledRooms"]?.AsObject() ?? [])
        {
            if (!draftRooms.ContainsKey(code))
                Errors.Add($"doorRando: unknown disabled room {code}.");
        }
        foreach (var (stage, _) in DoorRando["disabledStages"]?.AsObject() ?? [])
        {
            if (!Stages.Any(x => x.Code == stage))
                Errors.Add($"doorRando: unknown stage {stage}.");
        }
    }

    private JsonObject CreateExtraNode(string key, JsonObject definition, Dictionary<string, (string Split, string Character)> sides)
    {
        var node = new JsonObject { ["id"] = definition["id"]!.GetValue<string>(), ["name"] = definition["name"]?.GetValue<string>() };
        node["tags"] = definition["tags"]?.DeepClone() ?? new JsonArray();
        if (definition["character"] is JsonNode character)
            node["character"] = character.DeepClone();
        if (definition["split"] is JsonNode split)
            node["split"] = split.DeepClone();
        if (sides.TryGetValue(key, out var side))
        {
            node["character"] = side.Character;
            node["split"] = side.Split;
        }
        AddDoorRando(definition["id"]!.GetValue<string>(), node, isExtraNode: true);
        node["doors"] = new JsonArray([.. (definition["doors"]?.AsArray() ?? []).Select(x => CleanEdge(x!.AsObject()))]);
        node["items"] = new JsonArray();
        node["flags"] = new JsonArray([.. (definition["flags"]?.AsArray() ?? []).Select(x => CleanEdge(x!.AsObject()))]);
        return node;
    }

    private void AddDoors(string code, JsonObject draftRoom, JsonObject roomOverride, Dictionary<string, JsonObject> roomNodes)
    {
        var doorOverrides = roomOverride["doors"]?.AsObject() ?? [];
        var used = new HashSet<string>();
        foreach (var value in draftRoom["doors"]!.AsArray())
        {
            var draftDoor = value!.AsObject();
            var target = draftDoor["target"]!.GetValue<string>();
            var doorOverride = doorOverrides[target]?.AsObject() ?? [];
            used.Add(target);

            var from = doorOverride["from"]?.GetValue<string>() ?? code;
            var door = new JsonObject
            {
                ["target"] = doorOverride["target"]?.GetValue<string>() ?? target.Split(':')[0],
                ["id"] = draftDoor["id"]!.GetValue<int>(),
            };
            CopyEdge(doorOverride, door);
            if (doorOverride["randomize"] is JsonNode randomize)
            {
                door["randomize"] = randomize.DeepClone();
                if (doorOverride["reason"] is not JsonNode reason)
                    Errors.Add($"{code} door {target}: randomize needs a reason.");
                else
                    door["reason"] = reason.DeepClone();
            }
            AddTo(roomNodes, from, "doors", door, $"{code} door {target}");
        }
        foreach (var (target, _) in doorOverrides)
        {
            if (!used.Contains(target))
                Errors.Add($"{code}: override for unknown door {target}.");
        }
        foreach (var value in roomOverride["extraDoors"]?.AsArray() ?? [])
        {
            var extra = value!.AsObject();
            var door = new JsonObject { ["target"] = extra["target"]!.GetValue<string>() };
            CopyEdge(extra, door);
            AddTo(roomNodes, extra["from"]?.GetValue<string>() ?? code, "doors", door, $"{code} extra door");
        }
    }

    private void AddItems(string code, JsonObject draftRoom, JsonObject roomOverride, Dictionary<string, JsonObject> roomNodes)
    {
        var itemOverrides = roomOverride["items"]?.AsObject() ?? [];
        var defaults = roomOverride["itemDefaults"]?.AsObject() ?? [];
        var roomIndex = draftRoom["id"]!.GetValue<int>();
        if (roomIndex != GetRoomIndex(code))
            Errors.Add($"{code}: draft id {roomIndex} does not match the room code.");

        var used = new HashSet<string>();
        var entries = loctbl.GetEntries(roomIndex);
        for (var i = 0; i < entries.Count; i++)
        {
            var entry = entries[i];
            if (!entry.IsItem)
                continue;

            var key = i.ToString();
            var itemOverride = itemOverrides[key]?.AsObject() ?? [];
            used.Add(key);

            var location = new JsonObject
            {
                ["id"] = i,
                ["item"] = (int)entry.ItemId,
                ["count"] = (int)entry.Amount,
            };
            if (itemOverride["name"] is JsonNode name)
                location["name"] = name.DeepClone();
            var requires = Concat(defaults["requires"], itemOverride["requires"]);
            if (requires.Count != 0)
                location["requires"] = requires;

            // Fixed and optional together: the vanilla item stays, but the location is not routed.
            var optional = itemOverride["optional"]?.GetValue<bool>() ?? defaults["optional"]?.GetValue<bool>() ?? false;
            var isFixed = itemOverride["fixed"]?.GetValue<bool>() ?? IsAutoFixed(entry);
            if (optional)
                location["optional"] = true;
            if (isFixed)
                location["fixed"] = true;
            if ((itemOverride["allowedKeys"] ?? defaults["allowedKeys"]) is JsonArray allowedKeys && !isFixed && !optional)
                location["allowedKeys"] = allowedKeys.DeepClone();

            var node = itemOverride["node"]?.GetValue<string>() ?? defaults["node"]?.GetValue<string>() ?? code;
            AddTo(roomNodes, node, "items", location, $"{code}/{i}");
        }
        foreach (var (key, _) in itemOverrides)
        {
            if (!used.Contains(key))
                Errors.Add($"{code}: override for item {key}, which is not a pickup in loctbl0100.");
        }

        foreach (var value in roomOverride["script"]?.AsArray() ?? [])
        {
            var script = value!.AsObject();
            var id = script["id"]!.GetValue<int>();
            if (id < ScriptLocationBase)
                Errors.Add($"{code}: script location ids start at {ScriptLocationBase}.");
            var location = new JsonObject
            {
                ["id"] = id,
                ["item"] = script["item"]!.GetValue<int>(),
                ["count"] = script["count"]?.GetValue<int>() ?? 1,
            };
            if (script["name"] is JsonNode name)
                location["name"] = name.DeepClone();
            var requires = Concat(script["requires"], null);
            if (requires.Count != 0)
                location["requires"] = requires;
            location["fixed"] = true;
            AddTo(roomNodes, script["node"]?.GetValue<string>() ?? code, "items", location, $"{code} script {id}");
        }
    }

    private void AddFlags(string code, JsonObject roomOverride, Dictionary<string, JsonObject> roomNodes)
    {
        foreach (var value in roomOverride["flags"]?.AsArray() ?? [])
        {
            var flag = value!.AsObject();
            var result = new JsonObject();
            CopyEdge(flag, result);
            AddTo(roomNodes, flag["node"]?.GetValue<string>() ?? code, "flags", result, $"{code} flag");
        }
    }

    private bool IsAutoFixed(ArrangeEntry entry)
    {
        if (entry.Param3 != 0 || BonusSpawnFlags.Contains(entry.Flag))
            return true;
        var kind = Items[entry.ItemId.ToString()]?["kind"]?.GetValue<string>();
        return kind != null && FixedKinds.Contains(kind);
    }

    /// <summary>
    /// Every pickup that only spawns after an event must be looked at by hand. Placeholder pickups
    /// far outside the room (bt02/5 is at y = -50000) can never be picked up, so they must not hold keys.
    /// </summary>
    private void CheckSpawnFlags()
    {
        foreach (var room in loctbl.Rooms)
        {
            var code = GetRoomCode(room.RoomId);
            var entries = room.Entries;
            for (var i = 0; i < entries.Count; i++)
            {
                var entry = entries[i];
                if (!entry.IsItem)
                    continue;
                var itemOverride = RoomOverrides[code]?["items"]?[i.ToString()];
                if (Math.Abs(entry.Position.Y) > PlaceholderHeight && itemOverride?["optional"]?.GetValue<bool>() != true)
                    Errors.Add($"{code}/{i}: item {entry.ItemId} is a placeholder at y = {entry.Position.Y}; make it optional.");
                if (entry.Flag != 0 && !IsAutoFixed(entry) && itemOverride == null)
                    Errors.Add($"{code}/{i}: item {entry.ItemId} only spawns with enemy flag {entry.Flag}; add an item override.");
            }
        }
    }

    private void CheckItemsDefined(JsonObject rooms)
    {
        foreach (var (key, room) in rooms)
        {
            foreach (var item in room!["items"]?.AsArray() ?? [])
            {
                var id = item!["item"]!.GetValue<int>();
                if (Items[id.ToString()] == null)
                    Errors.Add($"{key}/{item["id"]}: item {id} has no definition in overrides.jsonc.");
            }
        }
    }

    /// <summary>
    /// Checks that both sides of a door agree, following the conventions in overrides.jsonc.
    /// </summary>
    private void CheckDoorPairs(JsonObject rooms)
    {
        foreach (var (key, room) in rooms)
        {
            foreach (var door in room!["doors"]?.AsArray() ?? [])
            {
                var target = door!["target"]!.GetValue<string>();
                if (rooms[target] is not JsonObject targetRoom)
                {
                    Errors.Add($"{key}: door to unknown node {target}.");
                    continue;
                }

                var kind = door["kind"]?.GetValue<string>();
                var back = targetRoom["doors"]?.AsArray().FirstOrDefault(x => x!["target"]!.GetValue<string>() == key);
                var backKind = back?["kind"]?.GetValue<string>();
                switch (kind)
                {
                    case null when back != null && backKind == null:
                        if (!RequirementsEqual(door["requires"], back["requires"]))
                            Errors.Add($"{key} <-> {target}: a two-way door needs the same requirements on both sides.");
                        break;
                    case "unlock" when backKind != "locked":
                        Errors.Add($"{key} -> {target}: an unlock door needs a locked door on the other side.");
                        break;
                    case "locked" when backKind != "unlock":
                        Errors.Add($"{key} -> {target}: a locked door needs an unlock door on the other side.");
                        break;
                    case "oneway" or "noreturn" when back != null && backKind is not ("blocked" or "locked"):
                        Errors.Add($"{key} -> {target}: the way back through a {kind} door must be blocked.");
                        break;
                }
                if (kind == null && back == null)
                    Warnings.Add($"{key} -> {target}: door is only listed on one side.");
            }
        }
    }

    private static bool RequirementsEqual(JsonNode? a, JsonNode? b)
    {
        var x = (a?.AsArray() ?? []).Select(r => r!.GetValue<string>()).Order();
        var y = (b?.AsArray() ?? []).Select(r => r!.GetValue<string>()).Order();
        return x.SequenceEqual(y);
    }

    private void AddTo(Dictionary<string, JsonObject> roomNodes, string nodeKey, string property, JsonObject value, string where)
    {
        if (!roomNodes.TryGetValue(nodeKey, out var node))
        {
            Errors.Add($"{where}: node {nodeKey} is not part of this room.");
            return;
        }
        node[property]!.AsArray().Add(value);
    }

    private static void CopyEdge(JsonObject source, JsonObject destination)
    {
        if (source["name"] is JsonNode name)
            destination["name"] = name.DeepClone();
        if (source["kind"] is JsonNode kind)
            destination["kind"] = kind.DeepClone();
        if (source["requires"] is JsonArray requires && requires.Count != 0)
            destination["requires"] = requires.DeepClone();
    }

    private static JsonObject CleanEdge(JsonObject source)
    {
        var result = new JsonObject();
        foreach (var (key, value) in source)
        {
            if (key != "comment")
                result[key] = value?.DeepClone();
        }
        return result;
    }

    private static JsonArray Concat(JsonNode? a, JsonNode? b)
    {
        var result = new JsonArray();
        foreach (var r in (a?.AsArray() ?? []).Concat(b?.AsArray() ?? []))
        {
            var value = r!.GetValue<string>();
            if (!result.Any(x => x!.GetValue<string>() == value))
                result.Add(value);
        }
        return result;
    }

    private static JsonObject Prune(JsonObject node)
    {
        foreach (var property in new[] { "tags", "doors", "items", "flags" })
        {
            if (node[property] is JsonArray { Count: 0 })
                node.Remove(property);
        }
        return node;
    }

    private static int GetRoomIndex(string code) =>
        Stages.First(x => x.Code == code[..2]).Base + Convert.ToInt32(code[2..], 16);

    private static string GetRoomCode(int index)
    {
        var stage = Stages.Last(x => x.Base <= index);
        return $"{stage.Code}{index - stage.Base:x2}";
    }
}

/// <summary>
/// Indented JSON that keeps short objects and arrays on one line.
/// </summary>
static class JsonFormatter
{
    private const int LineWidth = 110;

    private static readonly JsonSerializerOptions Compact = new()
    {
        Encoder = JavaScriptEncoder.UnsafeRelaxedJsonEscaping,
    };

    public static string Format(JsonNode node)
    {
        var sb = new StringBuilder();
        Write(sb, node, 0);
        return sb.ToString();
    }

    private static void Write(StringBuilder sb, JsonNode? node, int indent)
    {
        var compact = ToCompact(node);
        if (node is not (JsonObject or JsonArray) || indent * 2 + compact.Length <= LineWidth && indent > 1)
        {
            sb.Append(compact);
            return;
        }

        var pad = new string(' ', (indent + 1) * 2);
        if (node is JsonObject obj)
        {
            sb.Append('{');
            var first = true;
            foreach (var (key, value) in obj)
            {
                sb.Append(first ? "\n" : ",\n").Append(pad).Append(JsonSerializer.Serialize(key, Compact)).Append(": ");
                Write(sb, value, indent + 1);
                first = false;
            }
            sb.Append('\n').Append(' ', indent * 2).Append('}');
        }
        else if (node is JsonArray array)
        {
            sb.Append('[');
            var first = true;
            foreach (var value in array)
            {
                sb.Append(first ? "\n" : ",\n").Append(pad);
                Write(sb, value, indent + 1);
                first = false;
            }
            sb.Append('\n').Append(' ', indent * 2).Append(']');
        }
    }

    private static string ToCompact(JsonNode? node)
    {
        if (node == null)
            return "null";
        var json = node.ToJsonString(Compact);
        // Add spaces after separators, outside strings, for readability.
        var sb = new StringBuilder(json.Length + 16);
        var inString = false;
        for (var i = 0; i < json.Length; i++)
        {
            var c = json[i];
            sb.Append(c);
            if (c == '"' && (i == 0 || json[i - 1] != '\\'))
                inString = !inString;
            else if (!inString && (c == ',' || c == ':'))
                sb.Append(' ');
        }
        return sb.ToString();
    }
}

sealed class ToolException(string message) : Exception(message);
