using System.Collections.Immutable;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;

namespace IntelOrca.Biohazard.BioRand.RE0.Doors;

/// <summary>
/// A door whose script changes: the script door in <see cref="Room"/> now leads to
/// <see cref="NewTargetRoomId"/>:<see cref="NewTargetEntry"/>, or is sealed (<see cref="NewTarget"/>
/// is null): examining it only says that it is locked.
/// </summary>
/// <param name="Room">Map room of the door.</param>
/// <param name="DoorId">Door index (<see cref="MapDoor.Id"/>).</param>
/// <param name="OldTarget">Vanilla target map room.</param>
/// <param name="NewTarget">New target map room, or null when the door is sealed.</param>
/// <param name="Offsets">File offsets of the door's opcodes in the vanilla script.</param>
public sealed record DoorChange(
    string Room,
    int DoorId,
    string OldTarget,
    string? NewTarget,
    int OldTargetRoomId,
    int OldTargetEntry,
    int NewTargetRoomId,
    int NewTargetEntry,
    ImmutableArray<int> Offsets)
{
    public bool IsSealed => NewTarget == null;

    /// <summary>
    /// The game room whose script holds the door. Door randomization only uses rooms that are one
    /// map room, so this is <see cref="Room"/>.
    /// </summary>
    public string ScriptRoom => Room;

    public bool Equals(DoorChange? other) =>
        other is not null &&
        Room == other.Room &&
        DoorId == other.DoorId &&
        OldTarget == other.OldTarget &&
        NewTarget == other.NewTarget &&
        OldTargetRoomId == other.OldTargetRoomId &&
        OldTargetEntry == other.OldTargetEntry &&
        NewTargetRoomId == other.NewTargetRoomId &&
        NewTargetEntry == other.NewTargetEntry &&
        Offsets.SequenceEqual(other.Offsets);

    public override int GetHashCode() => HashCode.Combine(Room, DoorId, NewTargetRoomId, NewTargetEntry);

    public override string ToString() => IsSealed
        ? $"{Room} door {DoorId}: {RoomIds.GetCode(OldTargetRoomId)}:{OldTargetEntry} -> sealed"
        : $"{Room} door {DoorId}: {RoomIds.GetCode(OldTargetRoomId)}:{OldTargetEntry} -> {RoomIds.GetCode(NewTargetRoomId)}:{NewTargetEntry}";
}

/// <summary>
/// Where a seed starts: the loader warps a new game to this room and entry.
/// </summary>
/// <param name="PartnerJoin">
/// Solo (biorand/re0#164): Rebecca alone; the loader does not bring Billy into the party at the start, only when she
/// reaches this room and entry, the entrance of the end piece. Null in Coop.
/// </param>
public sealed record DoorStart(string Room, int Entry, (string Room, int Entry)? PartnerJoin = null)
{
    /// <summary>
    /// Solo: Rebecca alone until <see cref="PartnerJoin"/>.
    /// </summary>
    public bool Solo => PartnerJoin is not null;

    public override string ToString() => $"{Room}:{Entry}";
}

public sealed class DoorRandomizerResult(
    Map map,
    DoorStart start,
    ImmutableArray<DoorChange> changes,
    ImmutableArray<string> rooms,
    ImmutableArray<(string A, string B)> connections)
{
    /// <summary>
    /// The map of the seed: only the rooms in the seed, with the new door targets and without the
    /// sealed doors. Keys, items and enemies are placed on this map.
    /// </summary>
    public Map Map => map;

    public DoorStart Start => start;

    /// <summary>
    /// Doors whose script changes (new target or sealed), by room and door id.
    /// </summary>
    public ImmutableArray<DoorChange> Changes => changes;

    /// <summary>
    /// Map rooms in the seed, sorted.
    /// </summary>
    public ImmutableArray<string> Rooms => rooms;

    /// <summary>
    /// The connected door pairs, as door keys (<c>room#id</c>), in the order they were made.
    /// </summary>
    public ImmutableArray<(string A, string B)> Connections => connections;
}

/// <summary>
/// Builds a new room graph from pieces, as classic BioRand's RE1 door randomizer does, with one
/// segment from a start room to the final arena.
/// </summary>
/// <remarks>
/// <para>
/// A piece (classic's room node) is a group of rooms joined by doors that are not randomized
/// (<see cref="DoorRules"/>); its doors are the randomizable doors of its rooms. The seed is one
/// segment, from a start piece (a room tagged <c>door-start</c>) to the end piece (the room tagged
/// <c>end</c>, the final arena). The pieces in the seed are the start, the end, <see cref="HubCount"/>
/// hubs (the pieces with the most free doors) and more pieces until <c>doors/rooms-percent</c> of the pool's
/// rooms are in, each with the pieces it depends on (a <c>room(...)</c> requirement or a flag set in
/// another piece).
/// </para>
/// <para>
/// From the start piece, a free door of the graph so far is connected to a free door of a piece
/// not used yet, as long as a free door is left open (<c>ConnectAnotherDoor</c>). Then a door farthest
/// from the start is connected to the end piece (<c>PickUnconnectedDoorForSegmentEnd</c>), and the
/// pieces left over are connected to any open door. Doors still open are connected to each other
/// (<c>ConnectBackDoors</c>), and the rest are sealed ("It is locked."). Every connection is a
/// two-way plain door, so the checks are local: a free door is left to go on from, rooms are not
/// connected twice, and a door that is not free (a lock or a requirement on its side) is never
/// connected. Classic also adds locks to some of the back doors; RE0 can not add a lock to a door,
/// so it does not. Pieces not used are left out of the seed.
/// </para>
/// </remarks>
public sealed class DoorRandomizer
{
    /// <summary>
    /// Layouts tried before giving up. A layout only fails when a piece runs out of doors, which
    /// is rare.
    /// </summary>
    public const int MaxAttempts = 100;

    /// <summary>
    /// Pieces with the most free doors that every seed includes (classic: four per segment).
    /// </summary>
    public const int HubCount = 4;

    private static readonly Lazy<DoorTable> s_embeddedTable = new(DoorTable.LoadEmbedded);

    private readonly DoorTable _table;

    public DoorRandomizer(DoorTable? table = null)
    {
        _table = table ?? s_embeddedTable.Value;
    }

    public DoorPool GetPool(Map map, DoorMode mode = DoorMode.Coop) => DoorRules.GetPool(map, _table, mode);

    public DoorRandomizerResult Randomize(Map map, DoorRandomizerOptions options, Rng rng)
    {
        var pool = GetPool(map, options.Mode);
        string? lastError = null;
        for (var attempt = 0; attempt < MaxAttempts; attempt++)
        {
            try
            {
                return new Builder(map, pool, options, rng).Build();
            }
            catch (DoorLayoutException ex)
            {
                lastError = ex.Message;
            }
        }
        throw new RandomizerUserException($"Door randomizer: no layout found. {lastError}");
    }

    /// <summary>
    /// A randomizable door side of a seed: connected to <see cref="NewTarget"/> (a map room key), or
    /// sealed when that is null.
    /// </summary>
    public readonly record struct SeedDoor(string Room, int DoorId, string VanillaTarget, string? NewTarget);

    /// <summary>
    /// The map of a seed, from the vanilla map, the rooms in the seed, the start room and what became
    /// of every randomizable door side in those rooms. Used by the randomizer and to rebuild a seed's
    /// map from its spoiler. In Solo mode <paramref name="partnerJoinRoom"/> is the room where the
    /// partner joins (see <see cref="DoorStart.PartnerJoin"/>).
    /// </summary>
    public static Map BuildSeedMap(Map map, IReadOnlySet<string> rooms, string startRoom, IEnumerable<SeedDoor> doors,
        string? partnerJoinRoom = null)
    {
        var result = map.Clone();
        foreach (var key in result.Rooms.Keys.Where(x => !rooms.Contains(x)).ToArray())
            result.Rooms.Remove(key);

        foreach (var door in doors)
        {
            var room = result.GetRoom(door.Room)!;
            var mapDoor = room.Doors.Single(x => x.Id == door.DoorId && x.Target == door.VanillaTarget);
            if (door.NewTarget is string target)
            {
                // A connected door is free: a requirement it had was the lock of its vanilla
                // other side (see DoorSlot.IsFree), which it no longer leads to.
                mapDoor.Target = target;
                mapDoor.Requires = [];
            }
            else
            {
                room.Doors = [.. room.Doors.Where(x => x != mapDoor)];
            }
        }

        // Walls into rooms that are not in the seed go too.
        foreach (var room in result.Rooms.Values)
            room.Doors = [.. room.Doors.Where(x => result.Rooms.ContainsKey(x.Target))];

        // The seed starts in the start room with both characters (the loader's start warp
        // brings Billy into the party), and there are no story splits.
        foreach (var room in result.Rooms.Values)
        {
            room.Tags = room.Tags.Remove(MapTags.Begin);
            foreach (var edge in room.AllEdges)
                edge.Requires = [.. edge.Requires.Where(x => !x.StartsWith("together(", StringComparison.Ordinal))];
        }
        result.GetRoom(startRoom)!.Tags = result.GetRoom(startRoom)!.Tags.Add(MapTags.Begin);
        foreach (var character in result.Characters.Values)
            character.Join = startRoom;
        result.Splits.Clear();

        // Solo: Rebecca alone (biorand/re0#164) until she enters the end piece, whose rooms need both; the
        // loader brings Billy into the party there. Keys are routed with Billy joining in that room, and no
        // other room of the pool needs him.
        if (partnerJoinRoom is not null)
        {
            foreach (var (name, character) in result.Characters)
            {
                if (name != DoorRandomizerOptions.SoloCharacter)
                    character.Join = partnerJoinRoom;
            }
        }
        return result;
    }

    private sealed class DoorLayoutException(string message) : Exception(message);

    /// <summary>
    /// One layout attempt.
    /// </summary>
    private sealed class Builder(Map map, DoorPool pool, DoorRandomizerOptions options, Rng rng)
    {
        private readonly List<RoomPiece> _allRooms = [];
        private readonly GroupDictionary<RoomPiece> _roomDependencies = new();
        private readonly List<(RoomPieceDoor, RoomPieceDoor)> _connections = [];
        private int _includedRoomCount;

        public DoorRandomizerResult Build()
        {
            _allRooms.AddRange(GetPieces());
            var numRooms = (int)Math.Round(pool.Rooms.Length * options.RoomFraction);

            // Pieces that depend on each other are always taken together.
            foreach (var room in _allRooms)
                _roomDependencies.Add([.. _allRooms.Where(x => room.IsCoupled(x))]);

            var segment = CreateSegment();

            // Need some hub rooms.
            Distribute(segment, Shuffle(_allRooms)
                .OrderByDescending(x => x.FreeDoorCount)
                .Take(HubCount)
                .ToArray());

            // Add the rest of the rooms.
            foreach (var room in Shuffle(_allRooms))
            {
                if (_includedRoomCount >= numRooms)
                    break;
                Distribute(segment, [room]);
            }

            RandomizeSegment(segment);
            return CreateResult(segment);
        }

        private List<RoomPiece> GetPieces()
        {
            var result = new List<RoomPiece>();
            var rooms = pool.Rooms.ToDictionary(x => x.Key, x => x);
            var visited = new HashSet<string>();
            foreach (var room in pool.Rooms)
            {
                if (visited.Contains(room.Key))
                    continue;

                // Rooms connected by doors that are not randomized, both ways.
                var group = new List<MapRoom>();
                var queue = new Queue<MapRoom>([room]);
                while (queue.TryDequeue(out var current))
                {
                    if (!visited.Add(current.Key))
                        continue;
                    group.Add(current);
                    foreach (var other in GetJoinedRooms(current))
                    {
                        if (rooms.TryGetValue(other, out var next))
                            queue.Enqueue(next);
                    }
                }

                // A piece with no free door can not be connected (unless it is the end).
                var piece = new RoomPiece(group, pool);
                if (piece.FreeDoorCount != 0)
                    result.Add(piece);
            }
            return result;

            IEnumerable<string> GetJoinedRooms(MapRoom current)
            {
                foreach (var door in current.Doors)
                {
                    if (door.Kind != DoorKinds.Blocked && !IsSlot(current, door))
                        yield return door.Target;
                }
                foreach (var other in pool.Rooms)
                {
                    foreach (var door in other.Doors)
                    {
                        if (door.Target == current.Key && door.Kind != DoorKinds.Blocked && !IsSlot(other, door))
                            yield return other.Key;
                    }
                }
            }
        }

        private bool IsSlot(MapRoom room, MapDoor door) =>
            door.Id is int id && pool.Slots.ContainsKey(DoorRules.GetDoorKey(room.Key, id));

        private Segment CreateSegment()
        {
            var end = _allRooms.FirstOrDefault(x => x.Rooms.Any(r => r.Key == pool.EndRoom))
                ?? throw new DoorLayoutException($"The end room {pool.EndRoom} is not in the pool or has no free door.");
            var starts = _allRooms
                .Where(x => x != end && !_roomDependencies[x].Contains(end) && x.Rooms.Any(r => pool.StartRooms.Contains(r.Key)))
                .ToArray();
            if (starts.Length == 0)
                throw new DoorLayoutException("No start room is in the pool.");
            var start = starts[rng.Next(0, starts.Length)];
            var startRooms = start.Rooms.Where(r => pool.StartRooms.Contains(r.Key)).ToArray();

            var segment = new Segment
            {
                Start = start,
                StartRoom = startRooms[rng.Next(0, startRooms.Length)].Key,
                End = end,
            };
            segment.Unused.AddRange(TakeRoom(start).Except([start]));
            segment.Unused.AddRange(TakeRoom(end).Except([end]));
            return segment;
        }

        private void Distribute(Segment segment, IEnumerable<RoomPiece> rooms)
        {
            foreach (var room in rooms)
            {
                var group = TakeRoom(room);
                segment.Unused.AddRange(group);
            }
        }

        /// <summary>
        /// Takes a piece and the pieces it depends on out of the pool, if they are all still in it.
        /// </summary>
        private ImmutableArray<RoomPiece> TakeRoom(RoomPiece room)
        {
            var group = _roomDependencies[room];
            if (group.Any(x => !_allRooms.Contains(x)))
                return [];
            foreach (var r in group)
            {
                _allRooms.Remove(r);
                _includedRoomCount += r.Rooms.Length;
            }
            return group;
        }

        private void RandomizeSegment(Segment segment)
        {
            segment.UseRoom(segment.Start!);
            while (ConnectAnotherDoor(segment, true))
            {
            }

            var doorToEnd = PickUnconnectedDoorForSegmentEnd(segment)
                ?? throw new DoorLayoutException("The segment could not be connected to the end room.");
            var target = Shuffle(segment.End!.Doors.Where(x => x.IsOpen)).FirstOrDefault()
                ?? throw new DoorLayoutException("The end piece has no free door.");
            Connect(doorToEnd, target);
            segment.UseRoom(segment.End);

            // So that any doors on the end piece can also be connected up.
            while (ConnectAnotherDoor(segment, false))
            {
            }

            ConnectBackDoors(segment);

            // Seal all remaining doors.
            foreach (var door in segment.Doors)
            {
                if (!door.IsSealed)
                    door.Seal();
            }
        }

        private bool ConnectAnotherDoor(Segment segment, bool ensureFreeDoor)
        {
            var unconnected = Shuffle(segment.OpenDoors);
            var availableDoors = Shuffle(segment.AvailableDoors);
            if (!ensureFreeDoor)
                availableDoors = [.. availableDoors.OrderByDescending(x => x.Owner.OpenDoorCount)];

            foreach (var sourceDoor in unconnected)
            {
                foreach (var targetDoor in availableDoors)
                {
                    // Rooms already connected: a second door between them is not made.
                    if (IsConnected(sourceDoor.Room, targetDoor.Room))
                        continue;

                    if (ensureFreeDoor)
                    {
                        // Simplifies things if we don't consider complex pieces.
                        if (targetDoor.Owner.Rooms.Length != 1)
                            continue;

                        // A free door must be left to go on from.
                        var remainingDoorsAfterConnection =
                            unconnected.Length - 1 + targetDoor.Owner.OpenDoorCount - 1;
                        if (remainingDoorsAfterConnection <= 0)
                            continue;
                    }

                    Connect(sourceDoor, targetDoor);
                    segment.UseRoom(targetDoor.Owner);
                    return true;
                }
            }
            return false;
        }

        /// <summary>
        /// Connects doors left open to each other. Both sides are already reachable, so no lock is
        /// needed (classic adds one to some of them, which RE0 can not do).
        /// </summary>
        private void ConnectBackDoors(Segment segment)
        {
            var doors = Shuffle(segment.OpenDoors).ToList();
            while (doors.Count != 0)
            {
                var a = doors[0];
                doors.RemoveAt(0);
                var b = doors.FirstOrDefault(x => x.Room != a.Room && !IsConnected(a.Room, x.Room));
                if (b == null)
                    continue;
                doors.Remove(b);
                Connect(a, b);
            }
        }

        private bool IsConnected(MapRoom a, MapRoom b)
        {
            if (a == b)
                return true;
            if (a.Doors.Any(x => x.Target == b.Key && !IsSlot(a, x)) || b.Doors.Any(x => x.Target == a.Key && !IsSlot(b, x)))
                return true;
            return _connections.Any(x =>
                (x.Item1.Room == a && x.Item2.Room == b) ||
                (x.Item1.Room == b && x.Item2.Room == a));
        }

        private RoomPieceDoor? PickUnconnectedDoorForSegmentEnd(Segment segment)
        {
            var unconnectedDoors = segment.OpenDoors.ToArray();
            if (unconnectedDoors.Length == 0)
                return null;

            // The open doors farthest from the start (by connections).
            var depths = new int[unconnectedDoors.Length];
            var visited = new HashSet<RoomPiece>();
            var queue = new Queue<(RoomPiece, int)>([(segment.Start!, 0)]);
            while (queue.TryDequeue(out var item))
            {
                var (room, depth) = item;
                if (!visited.Add(room))
                    continue;
                foreach (var door in room.Doors)
                {
                    if (door.Target == null)
                    {
                        var index = Array.IndexOf(unconnectedDoors, door);
                        if (index != -1)
                            depths[index] = depth;
                    }
                    else
                    {
                        queue.Enqueue((door.Target.Owner, depth + 1));
                    }
                }
            }

            var bestDepth = depths.Max();
            var potential = unconnectedDoors.Where((_, i) => depths[i] == bestDepth).ToArray();
            return potential[rng.Next(0, potential.Length)];
        }

        private void Connect(RoomPieceDoor a, RoomPieceDoor b)
        {
            a.Connect(b);
            _connections.Add((a, b));
        }

        private DoorRandomizerResult CreateResult(Segment segment)
        {
            var usedRooms = segment.Used.SelectMany(x => x.Rooms).Select(x => x.Key).ToHashSet();
            var changes = ImmutableArray.CreateBuilder<DoorChange>();
            var seedDoors = new List<SeedDoor>();
            foreach (var door in segment.Doors)
            {
                var script = door.Slot.Script;
                if (door.Target is RoomPieceDoor target)
                {
                    seedDoors.Add(new SeedDoor(door.Room.Key, door.Slot.DoorId, door.Slot.Door.Target, target.Room.Key));
                    var newRoomId = RoomIds.GetIndex(target.Room.GameId);
                    if (newRoomId == script.TargetRoomId && target.Slot.Entry == script.TargetEntry)
                        continue;
                    changes.Add(new DoorChange(door.Room.Key, door.Slot.DoorId, door.Slot.Door.Target, target.Room.Key,
                        script.TargetRoomId, script.TargetEntry, newRoomId, target.Slot.Entry, script.Offsets));
                }
                else
                {
                    seedDoors.Add(new SeedDoor(door.Room.Key, door.Slot.DoorId, door.Slot.Door.Target, null));
                    changes.Add(new DoorChange(door.Room.Key, door.Slot.DoorId, door.Slot.Door.Target, null,
                        script.TargetRoomId, script.TargetEntry, -1, -1, script.Offsets));
                }
            }

            (string Room, int Entry)? partnerJoin = null;
            if (options.Mode == DoorMode.Solo)
            {
                var entrances = segment.End!.Doors.Where(x => x.Target != null).ToArray();
                if (entrances.Length != 1)
                    throw new DoorLayoutException($"Solo: the end piece has {entrances.Length} entrances, not 1.");
                partnerJoin = (entrances[0].Room.Key, entrances[0].Slot.Entry);
            }

            return new DoorRandomizerResult(
                BuildSeedMap(map, usedRooms, segment.StartRoom!, seedDoors, partnerJoin?.Room),
                new DoorStart(segment.StartRoom!, 0, partnerJoin),
                [.. changes.OrderBy(x => x.Room, StringComparer.Ordinal).ThenBy(x => x.DoorId)],
                [.. usedRooms.Order(StringComparer.Ordinal)],
                [.. _connections.Select(x => (x.Item1.Slot.Key, x.Item2.Slot.Key))]);
        }

        private T[] Shuffle<T>(IEnumerable<T> items)
        {
            var list = items.ToArray();
            for (var i = list.Length - 1; i > 0; i--)
            {
                var j = rng.Next(0, i + 1);
                (list[i], list[j]) = (list[j], list[i]);
            }
            return list;
        }
    }

    private sealed class Segment
    {
        public RoomPiece? Start { get; init; }
        public string? StartRoom { get; init; }
        public RoomPiece? End { get; init; }
        public List<RoomPiece> Used { get; } = [];
        public List<RoomPiece> Unused { get; } = [];

        public void UseRoom(RoomPiece room)
        {
            Unused.Remove(room);
            if (!Used.Contains(room))
                Used.Add(room);
        }

        public IEnumerable<RoomPieceDoor> Doors => Used.SelectMany(x => x.Doors);

        /// <summary>
        /// Free doors of the graph so far that are not connected yet.
        /// </summary>
        public IEnumerable<RoomPieceDoor> OpenDoors => Doors.Where(x => x.IsOpen);

        /// <summary>
        /// Free doors of the pieces not used yet: a new piece is entered through one of these.
        /// </summary>
        public IEnumerable<RoomPieceDoor> AvailableDoors => Unused.SelectMany(x => x.Doors).Where(x => x.IsOpen);

        public override string ToString() => $"{Start} -> {End}";
    }

    /// <summary>
    /// Usually one room, but sometimes rooms that are always joined together.
    /// </summary>
    private sealed class RoomPiece
    {
        public ImmutableArray<MapRoom> Rooms { get; }
        public ImmutableArray<RoomPieceDoor> Doors { get; }

        public RoomPiece(IEnumerable<MapRoom> rooms, DoorPool pool)
        {
            Rooms = [.. rooms.OrderBy(x => x.Key, StringComparer.Ordinal)];
            Doors = [.. Rooms.SelectMany(r => r.Doors
                .Where(d => d.Id is int id && pool.Slots.ContainsKey(DoorRules.GetDoorKey(r.Key, id)))
                .Select(d => new RoomPieceDoor(this, pool.Slots[DoorRules.GetDoorKey(r.Key, d.Id!.Value)])))];
        }

        public int FreeDoorCount => Doors.Count(x => x.IsFree);

        public int OpenDoorCount => Doors.Count(x => x.IsOpen);

        /// <summary>
        /// This piece needs <paramref name="other"/>: a <c>room(...)</c> requirement on one of its
        /// rooms, or a flag that a room of <paramref name="other"/> sets.
        /// </summary>
        public bool IsCoupled(RoomPiece other)
        {
            if (this == other)
                return true;
            var requirements = Rooms.SelectMany(x => x.AllEdges).SelectMany(x => x.Requirements).Distinct();
            foreach (var r in requirements)
            {
                if (r.Kind == MapRequirementKind.Room && other.Rooms.Any(x => x.Key == r.Value))
                    return true;
                if (r.Kind == MapRequirementKind.Flag && other.Rooms.SelectMany(x => x.Flags).Any(x => x.Name == r.Value))
                    return true;
            }
            return false;
        }

        public override string ToString() => string.Join("+", Rooms.Select(x => x.Key));
    }

    private sealed class RoomPieceDoor(RoomPiece owner, DoorSlot slot)
    {
        public RoomPiece Owner => owner;
        public DoorSlot Slot => slot;
        public MapRoom Room => slot.Room;

        public RoomPieceDoor? Target { get; private set; }
        public bool IsSealed { get; private set; }

        /// <summary>
        /// No lock or requirement on this side (<see cref="DoorSlot.IsFree"/>). Only free doors
        /// are connected.
        /// </summary>
        public bool IsFree => slot.IsFree;

        /// <summary>
        /// A free door that is not connected or sealed yet.
        /// </summary>
        public bool IsOpen => IsFree && !IsSealed;

        public void Connect(RoomPieceDoor target)
        {
            if (!IsOpen || !target.IsOpen)
                throw new InvalidOperationException("Door or target door already connected.");
            Target = target;
            target.Target = this;
            Seal();
            target.Seal();
        }

        public void Seal()
        {
            if (IsSealed)
                throw new InvalidOperationException("Door is already sealed.");
            IsSealed = true;
        }

        public override string ToString() => $"{slot.Key} -> {Target?.Slot.Key ?? "(none)"}";
    }

    /// <summary>
    /// Groups of items that always go together, merged when two groups share an item.
    /// </summary>
    private sealed class GroupDictionary<T> where T : notnull
    {
        private readonly Dictionary<T, ImmutableArray<T>> _map = [];

        public void Add(IReadOnlyList<T> items)
        {
            for (var i = 1; i < items.Count; i++)
                Add(items[0], items[i]);
        }

        private void Add(T a, T b)
        {
            var groupA = _map.TryGetValue(a, out var ga) ? ga : [a];
            var groupB = _map.TryGetValue(b, out var gb) ? gb : [b];
            if (groupA.Contains(b))
                return;
            var merged = groupA.Concat(groupB).Distinct().ToImmutableArray();
            foreach (var item in merged)
                _map[item] = merged;
        }

        public ImmutableArray<T> this[T item] => _map.TryGetValue(item, out var group) ? group : [item];
    }
}
