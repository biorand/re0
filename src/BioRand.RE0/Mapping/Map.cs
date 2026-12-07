using System.Collections.Immutable;
using System.Diagnostics;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace IntelOrca.Biohazard.BioRand.RE0.Mapping;

/// <summary>
/// The game map: rooms, doors, item locations, key and item definitions,
/// characters and partner splits. Loaded from <c>data/map.json</c>.
/// See the Graph Design page on the wiki for the schema.
/// </summary>
public sealed class Map
{
    private static readonly JsonSerializerOptions JsonOptions = new()
    {
        PropertyNamingPolicy = JsonNamingPolicy.CamelCase,
        PropertyNameCaseInsensitive = true,
        ReadCommentHandling = JsonCommentHandling.Skip,
        AllowTrailingCommas = true,
        NumberHandling = JsonNumberHandling.AllowReadingFromString,
    };

    private Dictionary<string, MapRoom> _rooms = [];

    /// <summary>
    /// Item definitions by game item ID.
    /// </summary>
    public Dictionary<int, MapItemDefinition> Items { get; set; } = [];

    /// <summary>
    /// Playable characters by name (<c>rebecca</c>, <c>billy</c>).
    /// </summary>
    public Dictionary<string, MapCharacter> Characters { get; set; } = [];

    /// <summary>
    /// Forced partner splits by name. Order matters: it decides the key group bits.
    /// </summary>
    public Dictionary<string, MapSplit> Splits { get; set; } = [];

    /// <summary>
    /// Rooms (graph nodes) by key. A key is unique, but several keys may refer to the
    /// same game room (<see cref="MapRoom.Id"/>), e.g. a room visited alone during a
    /// split and again together afterwards.
    /// </summary>
    public Dictionary<string, MapRoom> Rooms
    {
        get => _rooms;
        set
        {
            _rooms = value ?? [];
            foreach (var kvp in _rooms)
                kvp.Value.Key = kvp.Key;
        }
    }

    public static Map FromJson(string json)
    {
        var map = JsonSerializer.Deserialize<Map>(json, JsonOptions)
            ?? throw new MapException("Map JSON is empty.");
        // Re-run the setter so room keys are filled in.
        map.Rooms = map.Rooms;
        return map;
    }

    public static Map LoadEmbedded() => FromJson(EmbeddedData.GetText("map.json"));

    public string ToJson() => JsonSerializer.Serialize(this, JsonOptions);

    /// <summary>
    /// A deep copy, e.g. to change door targets without touching this map.
    /// </summary>
    public Map Clone() => FromJson(ToJson());

    public MapItemDefinition? GetItem(int id) => Items.TryGetValue(id, out var result) ? result : null;

    public MapRoom? GetRoom(string key) => Rooms.TryGetValue(key, out var result) ? result : null;

    public MapRoom? BeginRoom => Rooms.Values.FirstOrDefault(x => x.HasTag(MapTags.Begin));

    public MapRoom? EndRoom => Rooms.Values.FirstOrDefault(x => x.HasTag(MapTags.End));

    public IEnumerable<(MapRoom Room, MapItemLocation Location)> AllItemLocations =>
        Rooms.Values.SelectMany(r => r.Items.Select(i => (r, i)));

    /// <summary>
    /// Gets the split side a room belongs to, or null if the room is not part of a split.
    /// </summary>
    public SplitSide? GetSplitSide(MapRoom room)
    {
        if (room.Split is not string split || room.Character is not string character)
            return null;
        var index = Splits.Keys.ToList().IndexOf(split);
        return index == -1 ? null : new SplitSide(split, index, character);
    }
}

/// <summary>
/// One side (character) of a forced split.
/// </summary>
public readonly record struct SplitSide(string Split, int SplitIndex, string Character)
{
    public override string ToString() => $"{Split}/{Character}";
}

public sealed class MapItemDefinition
{
    public string Name { get; set; } = "";

    /// <summary>
    /// <c>weapon/*</c>, <c>ammo/*</c>, <c>health/*</c>, <c>ink</c>,
    /// <c>key/reusable</c>, <c>key/consumable</c> or <c>key/removable</c>.
    /// </summary>
    public string Kind { get; set; } = "";

    /// <summary>
    /// Maximum stack (or magazine) size.
    /// </summary>
    public int Max { get; set; } = 1;

    /// <summary>
    /// Ammo item IDs a weapon can fire.
    /// </summary>
    public int[]? Ammo { get; set; }

    /// <summary>
    /// Key group: a key can only be placed at a location whose group has all of these bits.
    /// Bits 0-7 are free for map use; higher bits are reserved for split sides.
    /// </summary>
    public int Group { get; set; }

    /// <summary>
    /// Count placed with a key (e.g. a stack of consumable keys).
    /// </summary>
    public int? Amount { get; set; }

    [JsonIgnore]
    public bool IsKey => Kind.StartsWith("key/", StringComparison.Ordinal);

    [JsonIgnore]
    public bool IsWeapon => Kind.StartsWith("weapon/", StringComparison.Ordinal);

    [JsonIgnore]
    public bool IsAmmo => Kind.StartsWith("ammo/", StringComparison.Ordinal);

    [JsonIgnore]
    public bool IsHealth => Kind.StartsWith("health/", StringComparison.Ordinal);

    [JsonIgnore]
    public bool IsInk => Kind == "ink";

    public bool SupportsAmmo(int itemId) => Ammo != null && Ammo.Contains(itemId);
}

public sealed class MapCharacter
{
    /// <summary>
    /// Room in which the character becomes available. This sets the <c>character(name)</c> flag.
    /// </summary>
    public string? Join { get; set; }

    /// <summary>
    /// Vanilla items the character joins with (counted as already placed weapons).
    /// </summary>
    public MapInventoryEntry[] Inventory { get; set; } = [];
}

public sealed class MapInventoryEntry
{
    public int Item { get; set; }
    public int Count { get; set; } = 1;
}

/// <summary>
/// A forced split: the partners are separated by a story event and each character
/// explores their own rooms until they meet again.
/// </summary>
public sealed class MapSplit
{
    /// <summary>
    /// Room (together) in which the split event happens. Crossing it is a no-return edge.
    /// </summary>
    public string From { get; set; } = "";

    /// <summary>
    /// Requirements to trigger the split event.
    /// </summary>
    public string[] Requires { get; set; } = [];

    /// <summary>
    /// The two sides, keyed by character name.
    /// </summary>
    public Dictionary<string, MapSplitSide> Sides { get; set; } = [];
}

public sealed class MapSplitSide
{
    /// <summary>
    /// First room the character is in after the split.
    /// </summary>
    public string Begin { get; set; } = "";

    /// <summary>
    /// Room in which this character's part of the split ends. The partners are
    /// together again once both sides' end rooms are reached.
    /// </summary>
    public string End { get; set; } = "";
}

[DebuggerDisplay("{Key}")]
public sealed class MapRoom
{
    [JsonIgnore]
    public string Key { get; internal set; } = "";

    /// <summary>
    /// Game room ID. Defaults to the key.
    /// </summary>
    public string? Id { get; set; }

    public string? Name { get; set; }
    public ImmutableArray<string> Tags { get; set; } = [];

    /// <summary>
    /// Only this character can be in this room node.
    /// </summary>
    public string? Character { get; set; }

    /// <summary>
    /// Name of the forced split this room belongs to. Requires <see cref="Character"/>.
    /// </summary>
    public string? Split { get; set; }

    /// <summary>
    /// Why the door randomizer leaves this room out, or null if it may use the room. A room left
    /// out keeps its vanilla doors and is not part of a door randomized seed.
    /// </summary>
    public string? DoorRandoDisabled { get; set; }

    public MapDoor[] Doors { get; set; } = [];
    public MapItemLocation[] Items { get; set; } = [];
    public MapFlag[] Flags { get; set; } = [];

    [JsonIgnore]
    public string GameId => Id ?? Key;

    [JsonIgnore]
    public string Label => Name != null ? $"{Key} ({Name})" : Key;

    public bool HasTag(string tag) => Tags.Contains(tag);

    public IEnumerable<MapEdge> AllEdges => Doors.Cast<MapEdge>().Concat(Items).Concat(Flags);
}

public abstract class MapEdge
{
    public string? Name { get; set; }

    /// <summary>
    /// Requirements: <c>item(id)</c>, <c>flag(name)</c>, <c>room(key)</c>,
    /// <c>character(name)</c>, <c>together(split)</c>.
    /// </summary>
    public string[] Requires { get; set; } = [];

    [JsonIgnore]
    public MapRequirement[] Requirements => Requires.Select(MapRequirement.Parse).ToArray();
}

public sealed class MapDoor : MapEdge
{
    /// <summary>
    /// Target room key.
    /// </summary>
    public string Target { get; set; } = "";

    /// <summary>
    /// Game door/exit ID: the door's index in its game room in <c>data/map.draft.json</c>. The door
    /// randomizer uses it to find the door's script operands.
    /// </summary>
    public int? Id { get; set; }

    /// <summary>
    /// See <see cref="DoorKinds"/>. Null is a normal two-way door.
    /// </summary>
    public string? Kind { get; set; }

    /// <summary>
    /// False: the door randomizer keeps the door's vanilla target (classic's <c>randomize</c> door
    /// flag), which joins its two rooms into one piece. Null is the default: the door may be
    /// randomized if both of its sides are plain doors.
    /// </summary>
    public bool? Randomize { get; set; }

    /// <summary>
    /// Why <see cref="Randomize"/> is false.
    /// </summary>
    public string? Reason { get; set; }
}

public sealed class MapItemLocation : MapEdge
{
    /// <summary>
    /// Item ID within the game room. Unique per map room.
    /// </summary>
    public int Id { get; set; }

    /// <summary>
    /// Vanilla item ID at this location.
    /// </summary>
    public int? Item { get; set; }

    /// <summary>
    /// Vanilla count.
    /// </summary>
    public int? Count { get; set; }

    /// <summary>
    /// Location group bits (bits 0-7). A key fits if the location has all the key's group bits.
    /// </summary>
    public int Group { get; set; }

    /// <summary>
    /// Excluded from key placement and filled last by the item randomizer. Together with
    /// <see cref="Fixed"/>, the vanilla item stays but the location is not routed (e.g. a
    /// second copy of a key that only spawns after the route needs it).
    /// </summary>
    public bool Optional { get; set; }

    /// <summary>
    /// The vanilla item always stays here. A vanilla key at a fixed location is still routed,
    /// but the route finder can only place it here, and no other key can be placed here.
    /// Other fixed locations are left out of the key graph. The item randomizer keeps the
    /// vanilla item.
    /// </summary>
    public bool Fixed { get; set; }

    /// <summary>
    /// If set, only these key items can be placed here (e.g. a dumbwaiter allowlist: the only
    /// way a key found here leaves the room). Other items are not affected.
    /// </summary>
    public int[]? AllowedKeys { get; set; }

    public string GetLocationId(MapRoom room) => $"{room.Key}/{Id}";
}

public sealed class MapFlag : MapEdge
{
}

public sealed class MapException(string message) : Exception(message)
{
}
