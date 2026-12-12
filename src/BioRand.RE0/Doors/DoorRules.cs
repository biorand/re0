using System.Collections.Immutable;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;

namespace IntelOrca.Biohazard.BioRand.RE0.Doors;

/// <summary>
/// One side of a randomizable door: the door in <see cref="Room"/> and the entry point
/// (<c>mEntry</c>) of that room next to it, which is where you arrive when you come in through the
/// door from the other side.
/// </summary>
/// <param name="IsFree">
/// The door has no requirement on this side, so it can be connected; a door that is not free is
/// sealed. A side is not free when its script checks a key or a story flag before the door
/// (<see cref="DoorTableDoor.IsLocked"/>). A map requirement on a side whose script has no lock is
/// the other side's lock when the other side's script has one (a keyed door lists its key on both
/// sides); otherwise it is something in this room in front of the door (e.g. bars, or a partner
/// action), which would still be there after the door is retargeted, so the side is not free.
/// </param>
public sealed record DoorSlot(MapRoom Room, MapDoor Door, DoorTableDoor Script, int Entry, bool IsFree)
{
    public int DoorId => Door.Id!.Value;

    public string Key => DoorRules.GetDoorKey(Room.Key, DoorId);

    public override string ToString() => $"{Room.Key}#{DoorId}@{Entry}";
}

/// <summary>
/// The rooms and doors the door randomizer works with, worked out from the map (and its door
/// randomizer tags) and the door table.
/// </summary>
/// <param name="Rooms">Map rooms that can be in a seed.</param>
/// <param name="Slots">Randomizable door sides in those rooms, by door key (<c>room#id</c>).</param>
/// <param name="DisabledRooms">Map rooms left out of door randomization, with the reason.</param>
/// <param name="EndRoom">The final arena (the room tagged <c>end</c>); its piece ends the segment.</param>
/// <param name="StartRooms">Rooms in the pool a seed may start in (tagged <c>door-start</c>).</param>
/// <param name="EndPiece">The end room and the rooms joined to it by doors that are not randomized, sorted.</param>
public sealed record DoorPool(
    string EndRoom,
    ImmutableArray<string> StartRooms,
    ImmutableArray<MapRoom> Rooms,
    ImmutableDictionary<string, DoorSlot> Slots,
    ImmutableSortedDictionary<string, string> DisabledRooms,
    ImmutableArray<string> EndPiece);

/// <summary>
/// Which doors the door randomizer may reconnect (classic's <c>randomize</c> door flag), and which
/// rooms are left out.
/// </summary>
/// <remarks>
/// A door is randomizable when both of its sides are plain doors: a map door without a kind
/// (no one-way, lock-from-one-side, blocked or no-return door) and without <c>randomize: false</c>,
/// between two different rooms, each with exactly one door to the other, whose script door is one
/// <c>door</c> opcode with a door model, run by a trigger the player examines (condition 31) that no
/// other door of the room shares. Every other door keeps its vanilla target and joins its two rooms
/// into one piece.
/// </remarks>
public static class DoorRules
{
    public static string GetDoorKey(string room, int doorId) => $"{room}#{doorId}";

    public static DoorPool GetPool(Map map, DoorTable table, DoorMode mode = DoorMode.Coop)
    {
        var endRoom = map.EndRoom?.Key ?? throw new MapException($"No room is tagged '{MapTags.End}'.");
        var slots = new Dictionary<string, DoorSlot>(StringComparer.Ordinal);
        foreach (var room in map.Rooms.Values)
        {
            foreach (var door in room.Doors)
            {
                if (GetSlot(map, table, room, door) is DoorSlot slot)
                    slots[slot.Key] = slot;
            }
        }

        // Left out: rooms tagged doorRandoDisabled, rooms split into several map rooms (one script
        // serves them all) and rooms only one character can be in.
        var disabled = new SortedDictionary<string, string>(StringComparer.Ordinal);
        var endPiece = GetPieceRooms(map, endRoom, slots);
        foreach (var room in map.Rooms.Values)
        {
            var code = room.GameId;
            if (room.DoorRandoDisabled is string reason)
                disabled[room.Key] = reason;
            else if (map.Rooms.Values.Count(x => x.GameId == code) != 1)
                disabled[room.Key] = "The game room is split into several map rooms.";
            else if (room.Character != null || room.Split != null)
                disabled[room.Key] = "Only one character can be in this room.";
            else if (mode == DoorMode.Solo && !endPiece.Contains(room.Key) && NeedsAnotherCharacter(room) is string requirement)
                disabled[room.Key] = $"Solo: the room needs {requirement}.";
        }

        // A room with a door that is not randomized into a left-out room is left out too: it would
        // be one piece with it.
        bool changed;
        do
        {
            changed = false;
            foreach (var room in map.Rooms.Values)
            {
                if (disabled.ContainsKey(room.Key))
                    continue;
                foreach (var door in room.Doors)
                {
                    if (door.Kind == DoorKinds.Blocked || slots.ContainsKey(GetKey(room, door)))
                        continue;
                    if (disabled.ContainsKey(door.Target))
                    {
                        disabled[room.Key] = $"Joined to {door.Target} by a door that is not randomized.";
                        changed = true;
                        break;
                    }
                }
            }
        } while (changed);

        var rooms = map.Rooms.Values
            .Where(x => !disabled.ContainsKey(x.Key))
            .OrderBy(x => x.Key, StringComparer.Ordinal)
            .ToImmutableArray();
        var inPool = rooms.Select(x => x.Key).ToHashSet();
        return new DoorPool(
            endRoom,
            [.. rooms.Where(x => x.HasTag(MapTags.DoorStart)).Select(x => x.Key)],
            rooms,
            slots.Where(x => inPool.Contains(x.Value.Room.Key)).ToImmutableDictionary(StringComparer.Ordinal),
            disabled.ToImmutableSortedDictionary(StringComparer.Ordinal),
            [.. endPiece.Order(StringComparer.Ordinal)]);
    }

    /// <summary>
    /// The rooms joined to <paramref name="room"/> by doors that are not randomized (its piece). In Solo the end
    /// piece is kept although its rooms need Billy: he joins when Rebecca enters it (biorand/re0#164).
    /// </summary>
    private static HashSet<string> GetPieceRooms(Map map, string room, IReadOnlyDictionary<string, DoorSlot> slots)
    {
        var result = new HashSet<string>(StringComparer.Ordinal) { room };
        var queue = new Queue<string>([room]);
        while (queue.TryDequeue(out var key))
        {
            if (map.GetRoom(key) is not MapRoom current)
                continue;
            foreach (var door in current.Doors)
            {
                if (door.Kind == DoorKinds.Blocked || slots.ContainsKey(GetKey(current, door)))
                    continue;
                if (map.GetRoom(door.Target) is not null && result.Add(door.Target))
                    queue.Enqueue(door.Target);
            }
        }
        // Doors are listed on both sides, but a one-way door may only be listed on one: look the other way too.
        bool changed;
        do
        {
            changed = false;
            foreach (var other in map.Rooms.Values)
            {
                if (result.Contains(other.Key))
                    continue;
                if (other.Doors.Any(d => d.Kind != DoorKinds.Blocked && !slots.ContainsKey(GetKey(other, d)) && result.Contains(d.Target)))
                {
                    result.Add(other.Key);
                    changed = true;
                }
            }
        } while (changed);
        return result;
    }

    /// <summary>
    /// The first <c>character(x)</c> requirement of a room (doors, items, flags) for a character other than
    /// <see cref="DoorRandomizerOptions.SoloCharacter"/>, or null (biorand/re0#164).
    /// </summary>
    internal static string? NeedsAnotherCharacter(MapRoom room) => room.AllEdges
        .SelectMany(x => x.Requires)
        .FirstOrDefault(x => MapRequirement.TryParse(x, out var r)
            && r.Kind == MapRequirementKind.Character
            && r.Value != DoorRandomizerOptions.SoloCharacter);

    /// <summary>
    /// Whether a door of the map is randomizable, by its key; doors without an id never are.
    /// </summary>
    private static string GetKey(MapRoom room, MapDoor door) => door.Id is int id ? GetDoorKey(room.Key, id) : "";

    private static DoorSlot? GetSlot(Map map, DoorTable table, MapRoom room, MapDoor door)
    {
        if (!IsPlainSide(map, table, room, door, out var script) || map.GetRoom(door.Target) is not MapRoom target)
            return null;
        var back = target.Doors.Where(x => x.Target == room.Key).ToArray();
        if (back.Length != 1 || !IsPlainSide(map, table, target, back[0], out var backScript))
            return null;
        var isFree = !script.IsLocked && (door.Requires.Length == 0 || backScript.IsLocked);
        return new DoorSlot(room, door, script, backScript.TargetEntry, isFree);
    }

    private static bool IsPlainSide(Map map, DoorTable table, MapRoom room, MapDoor door, out DoorTableDoor script)
    {
        script = null!;
        if (door.Id is not int id || door.Kind != null || door.Randomize == false)
            return false;
        if (map.GetRoom(door.Target) is not MapRoom target || target.Key == room.Key)
            return false;
        if (room.Doors.Count(x => x.Target == target.Key) != 1)
            return false;
        if (table.GetDoor(room.GameId, id) is not DoorTableDoor s || table.GetRoom(room.GameId) is not DoorTableRoom tableRoom)
            return false;
        if (s.Opcode != "door" || s.DoorModel == 0 || s.TriggerType != DoorTableDoor.ExamineTrigger || s.TargetRoom != target.GameId)
            return false;
        // One trigger zone, one door (sh07's trigger picks one of two doors by story flag).
        if (s.TriggerZone is int zone && tableRoom.Doors.Count(x => x.TriggerZone == zone && x.TriggerType == s.TriggerType) != 1)
            return false;
        script = s;
        return true;
    }
}
