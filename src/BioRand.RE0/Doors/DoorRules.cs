using System.Collections.Immutable;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;

namespace IntelOrca.Biohazard.BioRand.RE0.Doors;

/// <summary>
/// One side of a randomizable door: the door in <see cref="Room"/> and the entry point
/// (<c>mEntry</c>) of that room next to it, which is where you arrive when you come through the
/// door from the other side.
/// </summary>
/// <param name="Requires">
/// What this side of the door needs, whatever it is connected to. Only a door whose own script
/// checks a key or a story flag (<see cref="DoorTableDoor.IsLocked"/>) keeps the map's
/// requirements. The map lists a lock on both sides of a door, but the other side's script opens
/// it freely.
/// </param>
public sealed record DoorSlot(MapRoom Room, MapDoor Door, DoorTableDoor Script, int Entry, ImmutableArray<string> Requires)
{
    public int DoorId => Door.Id!.Value;

    /// <summary>
    /// Vanilla target room (map key).
    /// </summary>
    public string VanillaTarget => Door.Target;

    /// <summary>
    /// The door opens without a key or flag from this side.
    /// </summary>
    public bool IsFree => Requires.IsEmpty;

    public ImmutableArray<MapRequirement> Requirements => [.. Requires.Select(MapRequirement.Parse)];

    public override string ToString() => $"{Room.Key}#{DoorId}@{Entry}";
}

/// <summary>
/// Which doors the door randomizer may reconnect (slots). A door that is not a slot keeps its vanilla
/// target and joins its two rooms into one node (see <see cref="DoorNodes"/>). A door is a slot only
/// when, on both sides:
/// <list type="bullet">
/// <item>it is a door of the map (<c>kind</c> none) with a door id, between two rooms that are not
/// excluded, and each room has exactly one door to the other;</item>
/// <item>its script is one plain <c>door</c> opcode with a door model, run by its own trigger that
/// the player examines (condition 31), which runs no other door and no cutscene, pause or partner
/// opcode first;</item>
/// <item>any map requirement is explained by a lock in one side's own script (the side that keeps
/// it); a requirement that no script checks is a room's geometry (water, a fence, a bridge), and a
/// lock that both sides check is one lock, so both stay with the vanilla door.</item>
/// </list>
/// See the Graph Design wiki page.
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
    /// whose parts are not connected inside the room but are one map node. Their doors are inside
    /// nodes, so their neighbours stay attached to them.
    /// </summary>
    public static readonly ImmutableDictionary<string, string> ExcludedRooms = new Dictionary<string, string>
    {
        ["sh0e"] = "Library: two floors joined only by Billy's lift, one map node.",
        ["sh1e"] = "Train crash arrival and the factory elevator.",
        ["dm02"] = "Basement split: Rebecca restores the power here.",
        ["dm05"] = "Basement split: Billy's timed rescue ends here.",
        ["dm0b"] = "Basement split: the vent Rebecca is boosted into.",
        ["ch00"] = "Church courtyard: the gate splits it in two, and the elevator.",
        ["ch01"] = "Infected bat boss and the Hookshot climb.",
        ["ch03"] = "Cable car platform: the cable car split starts here.",
        ["ch04"] = "Lab central hall: its three floors are not connected inside the room, one map node.",
        ["ch05"] = "Machine room: the cage, the save room and the ladder bay (behind the bridge) are separate parts.",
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
    /// Gets why a room keeps its vanilla doors, or null if its doors may be reconnected.
    /// </summary>
    public static string? GetRoomExclusion(Map map, MapRoom room, DoorMode mode)
    {
        var code = room.GameId;
        if (ExcludedStages.TryGetValue(code[..2], out var reason) || ExcludedRooms.TryGetValue(code, out reason))
            return reason;
        if (map.Rooms.Values.Any(x => x.GameId == code && (x.Character != null || x.Split != null)))
            return "One script serves this room on a character's own side of a split and together.";
        if (room.HasTag(MapTags.Begin) || room.HasTag(MapTags.End) || room.HasTag(MapTags.SegmentEnd))
            return "Begin, end or segment end room.";
        if (mode == DoorMode.Solo && GetSoloExclusion(map, room) is string solo)
            return solo;
        return null;
    }

    /// <summary>
    /// Solo mode only reconnects rooms where Rebecca alone is enough.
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
    /// Gets every slot (door side) that may be reconnected, both sides of each vanilla door. A slot's
    /// vanilla partner is the slot in <see cref="DoorSlot.VanillaTarget"/> that leads back to it.
    /// </summary>
    public static ImmutableArray<DoorSlot> GetSlots(Map map, DoorTable table, DoorMode mode)
    {
        var protectedDoors = GetProtectedRoomPairs();
        var result = new List<DoorSlot>();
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
                if (!IsMapDoor(door) || !IsMapDoor(back[0]))
                    continue;

                var script = table.GetDoor(room.GameId, door.Id);
                var backScript = table.GetDoor(target.GameId, back[0].Id);
                if (script == null || backScript == null || !IsPlain(table, script) || !IsPlain(table, backScript))
                    continue;
                if (script.TargetRoom != target.GameId || backScript.TargetRoom != room.GameId)
                    continue;

                // A requirement that no script checks is the room's geometry, which stays with the door.
                if (!IsExplained(door, script, back[0], backScript))
                    continue;

                result.Add(new DoorSlot(room, door, script, backScript.TargetEntry, GetRequires(door, script)));
                result.Add(new DoorSlot(target, back[0], backScript, script.TargetEntry, GetRequires(back[0], backScript)));
            }
        }
        return [.. result.OrderBy(x => x.Room.Key, StringComparer.Ordinal).ThenBy(x => x.DoorId)];
    }

    /// <summary>
    /// Whether the map requirements of a door are one side's lock: a side whose script checks
    /// something needs map requirements, and a door with requirements needs a script that checks
    /// them on exactly one side. When both sides check (dm00 and dm01, the basement power), they
    /// check one lock, which a slot can not take to two other doors.
    /// </summary>
    private static bool IsExplained(MapDoor a, DoorTableDoor aScript, MapDoor b, DoorTableDoor bScript)
    {
        if (aScript.IsLocked && bScript.IsLocked)
            return false;
        if (aScript.IsLocked && a.Requires.Length == 0)
            return false;
        if (bScript.IsLocked && b.Requires.Length == 0)
            return false;
        if ((a.Requires.Length != 0 || b.Requires.Length != 0) && !aScript.IsLocked && !bScript.IsLocked)
            return false;
        return true;
    }

    private static ImmutableArray<string> GetRequires(MapDoor door, DoorTableDoor script) =>
        script.IsLocked ? [.. door.Requires] : [];

    private static bool IsMapDoor(MapDoor door) => door.Id != null && door.Kind == null;

    private static bool IsPlain(DoorTable table, DoorTableDoor door) =>
        door.Opcode == "door" &&
        door.DoorModel != 0 &&
        door.TriggerType == DoorTableDoor.ExamineTrigger &&
        door.TargetRoom != door.Room &&
        !ExcludedDoors.ContainsKey((door.Room, $"{door.TargetRoom}:{door.TargetEntry}")) &&
        // One trigger, one door: a trigger that picks between doors by story flag (sh07) stays.
        table.GetRoom(door.Room)!.Doors.Count(x => x.TriggerType == door.TriggerType && x.TriggerZone == door.TriggerZone) == 1;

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
