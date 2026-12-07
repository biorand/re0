using System.Collections.Immutable;
using System.Globalization;
using System.Text.Json.Nodes;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;

namespace IntelOrca.Biohazard.BioRand.RE0.Doors;

/// <summary>
/// The door opcodes of the main-game room scripts, from <c>data/map.draft.json</c> (extracted from the
/// <c>.bes2</c> scripts in <c>nativePC/arc/scene</c>). A map door is found by its game room and
/// <see cref="MapDoor.Id"/>, which is the door's index here.
/// </summary>
public sealed class DoorTable
{
    private readonly ImmutableDictionary<string, DoorTableRoom> _rooms;

    private DoorTable(ImmutableDictionary<string, DoorTableRoom> rooms)
    {
        _rooms = rooms;
    }

    public IEnumerable<DoorTableRoom> Rooms => _rooms.Values.OrderBy(x => x.Index);

    public static DoorTable LoadEmbedded() => FromJson(EmbeddedData.GetText("map.draft.json"));

    public static DoorTable FromJson(string json)
    {
        var root = JsonNode.Parse(json)!.AsObject();
        var rooms = ImmutableDictionary.CreateBuilder<string, DoorTableRoom>(StringComparer.Ordinal);
        foreach (var (code, value) in root["rooms"]!.AsObject())
        {
            var room = value!.AsObject();
            var doors = room["doors"]!.AsArray()
                .Select(x => x!.AsObject())
                .Select(d => new DoorTableDoor(
                    code,
                    d["id"]!.GetValue<int>(),
                    d["targetRoomId"]!.GetValue<int>(),
                    d["targetEntry"]!.GetValue<int>(),
                    [.. d["offsets"]!.AsArray().Select(x => ParseHex(x!.GetValue<string>()))],
                    d["opcode"]!.GetValue<string>(),
                    d["doorModel"]!.GetValue<int>(),
                    d["doorDir"]!.GetValue<int>(),
                    d["triggerType"]?.GetValue<int>(),
                    d["camera"]?.GetValue<int>(),
                    d["triggerZone"]?.GetValue<int>(),
                    d["kind"]?.GetValue<string>() == "locked" || d["lockFlag"] != null))
                .ToImmutableArray();
            rooms[code] = new DoorTableRoom(
                code,
                room["id"]!.GetValue<int>(),
                [.. room["variants"]?.AsArray().Select(x => x!.GetValue<string>()) ?? []],
                room["entryCount"]!.GetValue<int>(),
                doors);
        }
        return new DoorTable(rooms.ToImmutable());
    }

    public DoorTableRoom? GetRoom(string code) => _rooms.TryGetValue(code, out var room) ? room : null;

    /// <summary>
    /// Gets the script door of a map door, by the game room of the door's map node and its id.
    /// </summary>
    public DoorTableDoor? GetDoor(string roomCode, int? doorId)
    {
        if (doorId is not int id || GetRoom(roomCode) is not DoorTableRoom room)
            return null;
        return room.Doors.FirstOrDefault(x => x.Id == id);
    }

    private static int ParseHex(string s) =>
        int.Parse(s.StartsWith("0x", StringComparison.OrdinalIgnoreCase) ? s[2..] : s, NumberStyles.HexNumber, CultureInfo.InvariantCulture);
}

/// <param name="Code">Room code, e.g. <c>sh00</c>.</param>
/// <param name="Index">Room index (0–174), the id door opcodes use.</param>
/// <param name="Variants">Variant rooms (<c>bgchange.bct2</c>) whose scene archive packs a copy of this room's script.</param>
/// <param name="EntryCount">Number of <c>mEntry</c> spawn points in the room's <c>.bscn</c>.</param>
public sealed record DoorTableRoom(string Code, int Index, ImmutableArray<string> Variants, int EntryCount, ImmutableArray<DoorTableDoor> Doors)
{
    /// <summary>
    /// Variants in <c>bgchange.bct2</c> without a scene archive of their own: <c>tr14</c> only
    /// changes <c>tr03</c>'s shadows.
    /// </summary>
    public static readonly ImmutableArray<string> VariantsWithoutSceneArc = ["tr14"];

    /// <summary>
    /// Every scene archive (<c>arc/scene/&lt;name&gt;.arc</c>) that holds this room's script: its own and its variants'.
    /// </summary>
    public IEnumerable<string> SceneArcs => [Code, .. Variants.Except(VariantsWithoutSceneArc)];
}

/// <summary>
/// A door of a room script. One logical door can have several opcodes (<see cref="Offsets"/>), e.g. a
/// branch for a cutscene that has already played; all of them have the same operands.
/// </summary>
/// <param name="Room">Code of the room the script belongs to.</param>
/// <param name="Id">Door index within the room (<see cref="MapDoor.Id"/>).</param>
/// <param name="TargetRoomId">Vanilla target room index.</param>
/// <param name="TargetEntry">Vanilla target entry (<c>mEntry</c> index in the target room).</param>
/// <param name="Offsets">File offsets of the door opcodes in the vanilla script.</param>
/// <param name="Opcode"><c>door</c>, <c>door_camera</c> or <c>door_no_fade_out</c>.</param>
/// <param name="TriggerType">Condition type of the trigger that runs the door (31 is a door the player examines).</param>
/// <param name="Camera">Camera cut of a <c>door_camera</c>.</param>
/// <param name="TriggerZone">Zone (trigger <c>param1</c>) of the trigger that runs the door.</param>
/// <param name="IsLocked">
/// The door's own trigger checks a story flag or a key before the door (the draft's <c>locked</c>
/// kind or <c>lockFlag</c>, extracted from the scripts), so the lock stays with this side of the
/// door when it is retargeted. The door randomizer seals such a door rather than connect it.
/// </param>
public sealed record DoorTableDoor(
    string Room,
    int Id,
    int TargetRoomId,
    int TargetEntry,
    ImmutableArray<int> Offsets,
    string Opcode,
    int DoorModel,
    int DoorDirection,
    int? TriggerType,
    int? Camera,
    int? TriggerZone = null,
    bool IsLocked = false)
{
    public const int ExamineTrigger = 31;

    public string TargetRoom => RoomIds.GetCode(TargetRoomId);

    public override string ToString() => $"{Room} door {Id} -> {TargetRoom}:{TargetEntry}";
}
