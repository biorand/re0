using System.Collections.Immutable;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;

namespace IntelOrca.Biohazard.BioRand.RE0.Doors;

/// <summary>
/// A plain two-way door between two rooms, as both of its sides: <see cref="A"/> in one room and
/// <see cref="B"/> in the other.
/// </summary>
public sealed record DoorPair(DoorSlot A, DoorSlot B)
{
    public override string ToString() => $"{A.Room.Key}#{A.Door.Id} <-> {B.Room.Key}#{B.Door.Id}";
}

/// <summary>
/// One side of a door: the door in <see cref="Room"/> and the entry point (<c>mEntry</c>) of that room
/// next to it, which is where you arrive when you come through the door from the other side.
/// </summary>
public sealed record DoorSlot(MapRoom Room, MapDoor Door, DoorTableDoor Script, int Entry)
{
    public int DoorId => Door.Id!.Value;

    public override string ToString() => $"{Room.Key}#{DoorId}@{Entry}";
}

/// <summary>
/// Which doors the door randomizer may reconnect. It is conservative: a door is only shuffled when
/// both of its sides are plain doors (no lock, no requirement, no one-way) between two rooms that
/// are not excluded, and its script is a plain <c>door</c> opcode run by examining the door.
/// Everything else keeps its vanilla target. See the Graph Design wiki page.
/// </summary>
public static class DoorRules
{
    /// <summary>
    /// Whole stages that keep their vanilla doors.
    /// </summary>
    public static readonly ImmutableDictionary<string, string> ExcludedStages = new Dictionary<string, string>
    {
        ["tr"] = "Train: the New Game doors run cutscenes, Billy joins in tr0f, and the timed brake run (3:30) goes back through the train from tr00 to tr0a.",
        ["bt"] = "Factory: Rebecca's side of the cable car split. bt01 and bt02 are elevator and turntable rooms, and bt02's variants have fewer entry points.",
    }.ToImmutableDictionary();

    /// <summary>
    /// Rooms that keep their vanilla doors: story events, bosses, lifts and elevators, and rooms
    /// whose parts are not connected inside the room.
    /// </summary>
    public static readonly ImmutableDictionary<string, string> ExcludedRooms = new Dictionary<string, string>
    {
        ["sh07"] = "Observatory: one door trigger leads to sh1d or sh1c depending on a story flag.",
        ["sh09"] = "Courtyard: two floors joined by the cargo lift.",
        ["sh0e"] = "Library: two floors joined only by Billy's lift.",
        ["sh1d"] = "Centurion boss and the cage split.",
        ["sh1e"] = "Train crash arrival and the factory elevator.",
        ["dm02"] = "Basement split: Rebecca restores the power here.",
        ["dm05"] = "Basement split: Billy's timed rescue ends here.",
        ["dm0b"] = "Basement split: the vent Rebecca is boosted into.",
        ["ch00"] = "Church courtyard: the gate splits it in two, and the elevator.",
        ["ch01"] = "Infected bat boss and the Hookshot climb.",
        ["ch03"] = "Cable car platform: the cable car split starts here.",
        ["ch04"] = "Lab central hall: its three floors are not connected inside the room.",
        ["ch05"] = "Machine room: the cage and the ladder bay are separate parts.",
        ["ch0c"] = "Cable car.",
        ["ch20"] = "Church to lab elevator.",
        ["pl0b"] = "Gondola and platform lift.",
        ["pl0f"] = "Rejoin after the cable car split (cutscene on entry).",
        ["pl11"] = "Gondola terminal and floodgate.",
        ["pl13"] = "Proto Tyrant boss and platform lift.",
        ["pl16"] = "Floodway: its scene changes with the floodgate.",
        ["pl17"] = "Queen Leech boss.",
        ["pl18"] = "Final arena (end).",
        ["pl19"] = "Four-level elevator shaft.",
        ["pl20"] = "Escape lift to the final arena.",
        ["pl21"] = "Approach to the final boss: its door runs a cutscene.",
    }.ToImmutableDictionary();

    /// <summary>
    /// Doors (room, vanilla target <c>room:entry</c>) whose trigger runs cutscene, pause or partner
    /// opcodes before the door. Both sides of such a door keep their vanilla targets.
    /// </summary>
    public static readonly ImmutableDictionary<(string Room, string Target), string> ExcludedDoors = new Dictionary<(string, string), string>
    {
        [("sh12", "sh11:2")] = "InRoomCheck (partner) before the door.",
        [("sh1f", "sh00:3")] = "First-visit cutscene (pause, partner move) before the door.",
        [("dm04", "dm05:0")] = "Display off before the door.",
        [("dm09", "dm0a:0")] = "InRoomCheck (partner) before the door.",
        [("dm0a", "dm09:1")] = "SubAreaCheck (partner) before the door.",
    }.ToImmutableDictionary();

    /// <summary>
    /// Timed runs. The doors between consecutive rooms keep their vanilla targets, so the run is as
    /// long as in vanilla.
    /// </summary>
    public static readonly ImmutableArray<(string Name, ImmutableArray<string> Rooms)> ProtectedRoutes =
    [
        ("Billy's timed run to the basement rescue (5:00)", ["dm0b", "dm03", "dm00", "sh00", "sh01", "sh06", "dm04", "dm05"]),
    ];

    /// <summary>
    /// Gets why a room keeps its vanilla doors, or null if its doors may be shuffled.
    /// </summary>
    public static string? GetRoomExclusion(Map map, MapRoom room, DoorMode mode)
    {
        var code = room.GameId;
        if (ExcludedStages.TryGetValue(code[..2], out var reason) || ExcludedRooms.TryGetValue(code, out reason))
            return reason;
        if (room.Key != code || map.Rooms.Values.Count(x => x.GameId == code) != 1)
            return "The room is split into several map nodes.";
        if (room.HasTag(MapTags.Begin) || room.HasTag(MapTags.End) || room.HasTag(MapTags.SegmentEnd))
            return "Begin, end or segment end room.";
        if (room.Character != null || room.Split != null)
            return "Only one character can be in this room.";
        if (mode == DoorMode.Solo && GetSoloExclusion(map, room) is string solo)
            return solo;
        return null;
    }

    /// <summary>
    /// Solo mode only uses rooms where Rebecca alone is enough.
    /// </summary>
    private static string? GetSoloExclusion(Map map, MapRoom room)
    {
        if (map.Splits.Values.Any(x => x.From == room.Key || x.Sides.Values.Any(s => s.Begin == room.Key || s.End == room.Key)))
            return "Solo: split room.";
        if (map.Characters.Values.Any(x => x.Join == room.Key))
            return "Solo: a character joins here.";
        foreach (var edge in room.AllEdges)
        {
            var requirements = edge.Requirements;
            if (requirements.Any(r => r.Kind == MapRequirementKind.Together))
                return "Solo: needs the partners together.";
            if (requirements.Any(r => r.Kind == MapRequirementKind.Character && r.Value != Characters.Rebecca))
                return "Solo: needs Billy.";
        }
        return null;
    }

    /// <summary>
    /// Gets every door pair whose two sides may be reconnected to other doors.
    /// </summary>
    public static ImmutableArray<DoorPair> GetPairs(Map map, DoorTable table, DoorMode mode)
    {
        var protectedDoors = GetProtectedRoomPairs();
        var result = ImmutableArray.CreateBuilder<DoorPair>();
        foreach (var room in map.Rooms.Values.OrderBy(x => x.Key, StringComparer.Ordinal))
        {
            if (GetRoomExclusion(map, room, mode) != null)
                continue;
            foreach (var door in room.Doors)
            {
                if (map.GetRoom(door.Target) is not MapRoom target || string.CompareOrdinal(room.Key, target.Key) >= 0)
                    continue;
                if (GetRoomExclusion(map, target, mode) != null)
                    continue;
                if (protectedDoors.Contains((room.GameId, target.GameId)))
                    continue;

                var back = target.Doors.Where(x => x.Target == room.Key).ToArray();
                if (back.Length != 1 || room.Doors.Count(x => x.Target == target.Key) != 1)
                    continue;
                if (!IsPlain(door) || !IsPlain(back[0]))
                    continue;

                var script = table.GetDoor(room.GameId, door.Id);
                var backScript = table.GetDoor(target.GameId, back[0].Id);
                if (script == null || backScript == null || !IsPlain(script) || !IsPlain(backScript))
                    continue;
                if (script.TargetRoom != target.GameId || backScript.TargetRoom != room.GameId)
                    continue;

                result.Add(new DoorPair(
                    new DoorSlot(room, door, script, backScript.TargetEntry),
                    new DoorSlot(target, back[0], backScript, script.TargetEntry)));
            }
        }
        return result.ToImmutable();
    }

    private static bool IsPlain(MapDoor door) => door.Id != null && door.Kind == null && door.Requires.Length == 0;

    private static bool IsPlain(DoorTableDoor door) =>
        door.Opcode == "door" &&
        door.DoorModel != 0 &&
        door.TriggerType == DoorTableDoor.ExamineTrigger &&
        door.TargetRoom != door.Room &&
        !ExcludedDoors.ContainsKey((door.Room, $"{door.TargetRoom}:{door.TargetEntry}"));

    private static HashSet<(string, string)> GetProtectedRoomPairs()
    {
        var result = new HashSet<(string, string)>();
        foreach (var (_, rooms) in ProtectedRoutes)
        {
            for (var i = 0; i + 1 < rooms.Length; i++)
            {
                result.Add((rooms[i], rooms[i + 1]));
                result.Add((rooms[i + 1], rooms[i]));
            }
        }
        return result;
    }
}
