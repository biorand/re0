using System.Numerics;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace IntelOrca.Biohazard.BioRand.RE0.Bot;

public sealed class RoomMap
{
    [JsonPropertyName("id")] public string Id { get; set; } = "";
    [JsonPropertyName("roomId")] public int RoomId { get; set; }
    [JsonPropertyName("base")] public string? Base { get; set; }
    [JsonPropertyName("name")] public string Name { get; set; } = "";
    [JsonPropertyName("translation")] public float[] Translation { get; set; } = [0, 0, 0];
    [JsonPropertyName("floor")] public RoomFloor Floor { get; set; } = new();
    [JsonPropertyName("entries")] public List<RoomEntry> Entries { get; set; } = [];
    [JsonPropertyName("zones")] public List<RoomZone> Zones { get; set; } = [];
    [JsonPropertyName("cameraZones")] public List<RoomZone> CameraZones { get; set; } = [];
    [JsonPropertyName("doors")] public List<RoomDoor> Doors { get; set; } = [];
    [JsonPropertyName("pickups")] public List<RoomPickup> Pickups { get; set; } = [];
    [JsonPropertyName("scriptPickups")] public List<RoomScriptPickup> ScriptPickups { get; set; } = [];

    public string CanonicalId => Base ?? Id;

    public Vector3 StageOffset => new(Translation[0], Translation[1], Translation[2]);

    public Vector3 ToLocal(Vector3 stage) => stage - StageOffset;

    public Vector3 ToStage(Vector3 local) => local + StageOffset;

    public RoomEntry? GetEntry(int index) => Entries.FirstOrDefault(e => e.Index == index);

    public RoomZone? GetZone(string? layer, int? index)
    {
        if (index is not int i)
            return null;
        var zones = layer == "c" ? CameraZones : Zones;
        return zones.FirstOrDefault(z => z.Index == i && !z.Empty);
    }

    private static readonly JsonSerializerOptions s_options = new() { PropertyNameCaseInsensitive = false };

    public static RoomMap Parse(string json) =>
        JsonSerializer.Deserialize<RoomMap>(json, s_options) ?? throw new InvalidDataException("Empty room JSON.");

    public static RoomMap Load(string path) => Parse(File.ReadAllText(path));
}

public sealed class RoomFloor
{
    [JsonPropertyName("cellSize")] public float CellSize { get; set; } = 25;
    [JsonPropertyName("playerRadius")] public float PlayerRadius { get; set; } = 30;
    [JsonPropertyName("origin")] public float[] Origin { get; set; } = [0, 0];
    [JsonPropertyName("width")] public int Width { get; set; }
    [JsonPropertyName("depth")] public int Depth { get; set; }
    [JsonPropertyName("levels")] public List<RoomFloorLevel> Levels { get; set; } = [];
}

public sealed class RoomFloorLevel
{
    [JsonPropertyName("level")] public int Level { get; set; }
    [JsonPropertyName("y")] public float Y { get; set; }
    [JsonPropertyName("minY")] public float MinY { get; set; }
    [JsonPropertyName("maxY")] public float MaxY { get; set; }
    [JsonPropertyName("hasStairs")] public bool HasStairs { get; set; }

    /// <summary>A walk from a door entry reaches a cell of this level. Table tops and counters are not reachable.</summary>
    [JsonPropertyName("reachable")] public bool Reachable { get; set; } = true;
    [JsonPropertyName("walkable")] public string Walkable { get; set; } = "";

    /// <summary>
    /// Where stairs or a ramp lead from this level to another one. Absent in room data written before
    /// joins were exported; the walk grid then joins no levels.
    /// </summary>
    [JsonPropertyName("joins")] public List<RoomFloorJoin>? Joins { get; set; }

    /// <summary>
    /// Walkable cells <c>[ax, az, bx, bz]</c> that touch only at a corner and that a walk may cross
    /// diagonally (a corridor that turns at its narrowest). Absent when the level has none.
    /// </summary>
    [JsonPropertyName("diagonals")] public List<int[]>? Diagonals { get; set; }
}

public sealed class RoomFloorJoin
{
    [JsonPropertyName("level")] public int Level { get; set; }

    /// <summary>Cells of the owning level next to a cell of <see cref="Level"/> at the same height.</summary>
    [JsonPropertyName("cells")] public string Cells { get; set; } = "";
}

public sealed class RoomEntry
{
    [JsonPropertyName("index")] public int Index { get; set; }
    [JsonPropertyName("pos")] public float[]? Pos { get; set; }
    [JsonPropertyName("headingDeg")] public float? HeadingDeg { get; set; }
    [JsonPropertyName("hasPrimary")] public bool HasPrimary { get; set; }
    [JsonPropertyName("demoOnly")] public bool DemoOnly { get; set; }
    [JsonPropertyName("walkable")] public bool Walkable { get; set; }
    [JsonPropertyName("floorLevel")] public int? FloorLevel { get; set; }

    /// <summary>The walk-grid cell <c>[x, z]</c> the entry stands on, on <see cref="FloorLevel"/>.</summary>
    [JsonPropertyName("snappedCell")] public int[]? SnappedCell { get; set; }

    public bool IsUsable => Pos is not null && HasPrimary && !DemoOnly;

    public Vector3 Position => Pos is { } p ? new Vector3(p[0], p[1], p[2]) : Vector3.Zero;
}

public sealed class RoomZone
{
    [JsonPropertyName("index")] public int Index { get; set; }
    [JsonPropertyName("empty")] public bool Empty { get; set; }
    [JsonPropertyName("center")] public float[] Center { get; set; } = [0, 0, 0];
    [JsonPropertyName("bounds")] public RoomBounds Bounds { get; set; } = new();
    [JsonPropertyName("triggers")] public List<RoomZoneTrigger> Triggers { get; set; } = [];

    public Vector3 CenterPosition => new(Center[0], Center[1], Center[2]);
}

/// <summary>A script trigger bound to a zone (<c>.bes2</c>).</summary>
public sealed class RoomZoneTrigger
{
    [JsonPropertyName("trigger")] public int Trigger { get; set; }
    [JsonPropertyName("cond")] public int Cond { get; set; }
    [JsonPropertyName("kind")] public string Kind { get; set; } = "";
    [JsonPropertyName("disabled")] public bool Disabled { get; set; }
    [JsonPropertyName("triggerItemId")] public int? TriggerItemId { get; set; }
    [JsonPropertyName("flagsSet")] public List<int> FlagsSet { get; set; } = [];
}

public sealed class RoomBounds
{
    [JsonPropertyName("min")] public float[] Min { get; set; } = [0, 0, 0];
    [JsonPropertyName("max")] public float[] Max { get; set; } = [0, 0, 0];

    public Vector2 ClosestPointXZ(Vector2 p) =>
        new(Math.Clamp(p.X, Min[0], Max[0]), Math.Clamp(p.Y, Min[2], Max[2]));

    public float DistanceXZ(Vector2 p) => Vector2.Distance(p, ClosestPointXZ(p));
}

public sealed class RoomDoor
{
    [JsonPropertyName("doorId")] public int DoorId { get; set; }
    [JsonPropertyName("target")] public string Target { get; set; } = "";
    [JsonPropertyName("targetRoomId")] public int TargetRoomId { get; set; }
    [JsonPropertyName("targetEntry")] public int TargetEntry { get; set; }
    [JsonPropertyName("character")] public string Character { get; set; } = "any";
    [JsonPropertyName("keys")] public List<int> Keys { get; set; } = [];
    [JsonPropertyName("itemsChecked")] public List<int> ItemsChecked { get; set; } = [];
    [JsonPropertyName("flagsRead")] public List<int> FlagsRead { get; set; } = [];
    [JsonPropertyName("bindings")] public List<RoomDoorBinding> Bindings { get; set; } = [];

    public bool HasRequirements => Keys.Count > 0 || ItemsChecked.Count > 0 || FlagsRead.Count > 0;
}

/// <summary>
/// An item record of the room's table (<c>arrange\loctbl0100</c>): <see cref="Id"/> is the map location index.
/// <see cref="Item"/> is the vanilla item; a seed may place another one there.
/// </summary>
public sealed class RoomPickup
{
    [JsonPropertyName("id")] public int Id { get; set; }
    [JsonPropertyName("item")] public int Item { get; set; }
    [JsonPropertyName("pos")] public float[] Pos { get; set; } = [0, 0, 0];
    [JsonPropertyName("spawnFlag")] public int SpawnFlag { get; set; }
    [JsonPropertyName("mapLocation")] public string MapLocation { get; set; } = "";
    [JsonPropertyName("floorLevel")] public int? FloorLevel { get; set; }
    [JsonPropertyName("snapDistance")] public float? SnapDistance { get; set; }

    public Vector3 Position => new(Pos[0], Pos[1], Pos[2]);
}

/// <summary>
/// An item a room script gives (map location index 100 and up), taken at a trigger zone.
/// </summary>
public sealed class RoomScriptPickup
{
    [JsonPropertyName("trigger")] public int Trigger { get; set; }
    [JsonPropertyName("mapLocationId")] public int MapLocationId { get; set; }
    [JsonPropertyName("zoneLayer")] public string? ZoneLayer { get; set; }
    [JsonPropertyName("zone")] public int? Zone { get; set; }
    [JsonPropertyName("item")] public int Item { get; set; }
}

public sealed class RoomDoorBinding
{
    [JsonPropertyName("trigger")] public int Trigger { get; set; }
    [JsonPropertyName("cond")] public int Cond { get; set; }
    [JsonPropertyName("condName")] public string CondName { get; set; } = "";
    [JsonPropertyName("kind")] public string Kind { get; set; } = "";
    [JsonPropertyName("zoneLayer")] public string? ZoneLayer { get; set; }
    [JsonPropertyName("zone")] public int? Zone { get; set; }
}

public sealed class RoomCatalog
{
    private readonly Dictionary<string, RoomMap> _byId;

    public RoomCatalog(IEnumerable<RoomMap> rooms)
    {
        _byId = rooms.ToDictionary(r => r.Id, StringComparer.OrdinalIgnoreCase);
    }

    public IEnumerable<RoomMap> Rooms => _byId.Values.OrderBy(r => r.RoomId).ThenBy(r => r.Id, StringComparer.Ordinal);

    public IEnumerable<RoomMap> CanonicalRooms => Rooms.Where(r => r.Base is null);

    public RoomMap? Get(string id) => _byId.TryGetValue(id, out var room) ? room : null;

    public RoomMap? GetCanonical(int roomId) => CanonicalRooms.FirstOrDefault(r => r.RoomId == roomId);

    public string? CanonicalIdOf(string sceneCode) => Get(sceneCode)?.CanonicalId;

    public static RoomCatalog LoadDirectory(string directory)
    {
        var rooms = Directory.EnumerateFiles(directory, "*.json")
            .Where(p => Path.GetFileName(p) is not ("index.json" or "overrides.json"))
            .Select(RoomMap.Load)
            .ToList();
        return new RoomCatalog(rooms);
    }
}
