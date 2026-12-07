using System.Collections.Immutable;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;
using IntelOrca.Biohazard.BioRand.Routing;

namespace IntelOrca.Biohazard.BioRand.RE0.Doors;

/// <summary>
/// A door whose script changed: the script door in <see cref="Room"/> now leads to
/// <see cref="NewTargetRoomId"/>:<see cref="NewTargetEntry"/>, or is sealed (<see cref="NewTarget"/>
/// is null): examining it only says that it is locked.
/// </summary>
/// <param name="Room">Map room of the door.</param>
/// <param name="DoorId">Door index (<see cref="MapDoor.Id"/>).</param>
/// <param name="OldTarget">Vanilla target map room.</param>
/// <param name="NewTarget">New target map room, or null when the door is sealed.</param>
/// <param name="Offsets">File offsets of the door's opcodes in the vanilla script.</param>
/// <param name="GameRoom">Game room whose script holds the door, when it is not <paramref name="Room"/>
/// (sh09-1f is part of sh09).</param>
public sealed record DoorChange(
    string Room,
    int DoorId,
    string OldTarget,
    string? NewTarget,
    int OldTargetRoomId,
    int OldTargetEntry,
    int NewTargetRoomId,
    int NewTargetEntry,
    ImmutableArray<int> Offsets,
    string? GameRoom = null)
{
    public bool IsSealed => NewTarget == null;

    /// <summary>
    /// The game room whose script holds the door.
    /// </summary>
    public string ScriptRoom => GameRoom ?? Room;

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
        Offsets.SequenceEqual(other.Offsets) &&
        ScriptRoom == other.ScriptRoom;

    public override int GetHashCode() => HashCode.Combine(Room, DoorId, NewTargetRoomId, NewTargetEntry);

    public override string ToString() => IsSealed
        ? $"{Room} door {DoorId}: {RoomIds.GetCode(OldTargetRoomId)}:{OldTargetEntry} -> sealed"
        : $"{Room} door {DoorId}: {RoomIds.GetCode(OldTargetRoomId)}:{OldTargetEntry} -> {RoomIds.GetCode(NewTargetRoomId)}:{NewTargetEntry}";
}

/// <summary>
/// The rooms of a segment in a seed.
/// </summary>
/// <param name="Rooms">Map rooms of the segment's nodes in the seed, sorted.</param>
public sealed record DoorSegmentLayout(int Number, string StartRoom, bool IsRandomized, ImmutableArray<string> Rooms);

public sealed class DoorRandomizerResult(
    Map map,
    ImmutableArray<DoorChange> changes,
    ImmutableArray<DoorSegmentLayout> segments,
    ImmutableArray<(DoorSlot A, DoorSlot B)> connections,
    ImmutableArray<DoorSlot> sealedSlots,
    ImmutableArray<string> excludedRooms)
{
    /// <summary>
    /// The map of the seed: only the rooms in the seed, with the new door targets and without the
    /// sealed doors. Keys, items and enemies are placed on this map.
    /// </summary>
    public Map Map => map;

    /// <summary>
    /// Doors whose script changes (new target or sealed), by room and door id.
    /// </summary>
    public ImmutableArray<DoorChange> Changes => changes;

    /// <summary>
    /// Segments in story order with their rooms.
    /// </summary>
    public ImmutableArray<DoorSegmentLayout> Segments => segments;

    /// <summary>
    /// Every slot pair connected in the seed, including pairs that are vanilla.
    /// </summary>
    public ImmutableArray<(DoorSlot A, DoorSlot B)> Connections => connections;

    public ImmutableArray<DoorSlot> SealedSlots => sealedSlots;

    /// <summary>
    /// Map rooms left out of the seed: no door leads to them.
    /// </summary>
    public ImmutableArray<string> ExcludedRooms => excludedRooms;
}

/// <summary>
/// Builds a new room graph from room nodes, on the classic BioRand model.
/// </summary>
/// <remarks>
/// <para>
/// A node is a group of rooms joined by doors that are not randomized (<see cref="DoorRules"/>).
/// The game splits into story segments (<see cref="DoorSegment"/>), each with a start and an end
/// node. A seed includes every start and end node, the nodes they depend on, and the fraction
/// <see cref="DoorRandomizerOptions.RoomFraction"/> of the other nodes (hubs first), spread over the
/// segments whose doors can be reconnected. A node goes into the segment of the nodes it depends
/// on: past a no-return door the route finder only keeps what every way there needs, so each
/// segment gives its own flags and used-up keys.
/// </para>
/// <para>
/// Each segment is built from its start node: an open door that can be reached is connected to a
/// free door of a part not reached yet or of a node not yet placed, keeping a door open while nodes
/// are left. Then a door as far from the start as possible is connected to the end node, the nodes
/// still left are attached, the far side of each one-way door is given a way back, and leftover
/// doors are connected to each other where that does not join a room to itself or to a room it
/// already has a door to. Every door still open is sealed. Nodes a segment could not use pass on to
/// the next segment, and are left out after the last one. A layout is kept when every room, item,
/// flag and door of each segment can be reached and opened from its start.
/// </para>
/// <para>
/// A slot with a lock (its own script checks a key or flag) keeps it, so it can lead to new nodes but
/// a node is always entered through a free door. A locked slot is only used once the nodes holding
/// the flag, room or fixed key it needs are in the segment, and a node is only placed once the
/// nodes it depends on are. RE0 can not add locks to doors (classic's <c>locks/random</c>): locks
/// only move with their doors.
/// </para>
/// </remarks>
public sealed class DoorRandomizer
{
    public const int MaxAttempts = 200;

    private static readonly Lazy<DoorTable> s_embeddedTable = new(DoorTable.LoadEmbedded);

    private readonly DoorTable _table;

    public DoorRandomizer(DoorTable? table = null)
    {
        _table = table ?? s_embeddedTable.Value;
    }

    public DoorTable Table => _table;

    public DoorNodes GetNodes(Map map, DoorMode mode) => DoorNodes.Create(map, _table, mode);

    public DoorRandomizerResult Randomize(Map map, DoorRandomizerOptions options, Rng rng) =>
        Randomize(GetNodes(map, options.Mode), options, rng);

    public DoorRandomizerResult Randomize(DoorNodes nodes, DoorRandomizerOptions options, Rng rng)
    {
        var saveStarts = nodes.Segments
            .Where(x => x.IsRandomized && HasAccessibleSave(nodes.Map, x.StartRoom))
            .Select(x => x.StartRoom)
            .ToArray();

        string? lastError = null;
        for (var attempt = 0; attempt < MaxAttempts; attempt++)
        {
            var builder = new LayoutBuilder(nodes, options, rng);
            if (!builder.TryBuild(out lastError))
                continue;
            var result = builder.CreateResult();
            var missing = saveStarts.FirstOrDefault(x => !HasAccessibleSave(result.Map, x));
            if (missing != null)
            {
                lastError = $"no typewriter can be reached from {missing}";
                continue;
            }
            return result;
        }
        throw new RandomizerUserException($"Door randomizer: no layout found ({lastError}).");
    }

    /// <summary>
    /// Whether a typewriter can be reached from <paramref name="start"/> through doors without any
    /// requirement (no key, flag or partner), without crossing a no-return door. Doors are walked
    /// from the side they are listed on.
    /// </summary>
    public static bool HasAccessibleSave(Map map, string start)
    {
        var visited = new HashSet<string>();
        var queue = new Queue<string>([start]);
        while (queue.TryDequeue(out var key))
        {
            if (!visited.Add(key) || map.GetRoom(key) is not MapRoom room)
                continue;
            if (room.HasTag(MapTags.Save))
                return true;
            foreach (var door in room.Doors)
            {
                if (door.Requires.Length == 0 && door.Kind is null or DoorKinds.OneWay or DoorKinds.Unblock or DoorKinds.Unlock)
                    queue.Enqueue(door.Target);
            }
        }
        return false;
    }

    /// <summary>
    /// One attempt at a layout.
    /// </summary>
    private sealed class LayoutBuilder
    {
        private readonly DoorNodes _nodes;
        private readonly Map _map;
        private readonly DoorRandomizerOptions _options;
        private readonly Rng _rng;
        private readonly Dictionary<DoorSlot, DoorNode> _nodeOf = [];
        private readonly Dictionary<MapDoor, DoorSlot> _slotOf = [];
        private readonly Dictionary<DoorSlot, ImmutableArray<DoorNode>> _slotDependencies = [];
        private readonly HashSet<int> _fixedKeys;
        private readonly HashSet<int> _reusableKeys;
        private readonly HashSet<int> _allReusableKeys;
        private readonly Dictionary<DoorSlot, DoorSlot> _connected = [];
        private readonly HashSet<DoorSlot> _sealed = [];
        private readonly HashSet<(string, string)> _linked = [];
        private readonly HashSet<DoorNode> _included = [];
        private readonly HashSet<string> _includedRooms = [];
        private readonly List<(DoorSlot, DoorSlot)> _connections = [];
        private readonly List<SegmentState> _segments = [];

        /// <summary>
        /// What the last segment built gives; the next one keeps its fixed keys that are not used up.
        /// </summary>
        private Progress _progress = new();

        public LayoutBuilder(DoorNodes nodes, DoorRandomizerOptions options, Rng rng)
        {
            _nodes = nodes;
            _map = nodes.Map;
            _options = options;
            _rng = rng;
            _fixedKeys = [.. MapValidator.GetFixedKeys(_map)];
            _allReusableKeys = [.. _map.Items.Where(x => x.Value.IsKey && KeyGraph.GetKeyKind(x.Value.Kind) == KeyKind.Reusuable).Select(x => x.Key)];
            _reusableKeys = [.. _fixedKeys.Where(_allReusableKeys.Contains)];

            var byRoom = nodes.Nodes.SelectMany(n => n.Rooms.Select(r => (r, n))).ToDictionary(x => x.r, x => x.n);
            foreach (var node in nodes.Nodes)
            {
                foreach (var slot in node.Slots)
                {
                    _nodeOf[slot] = node;
                    _slotOf[slot.Door] = slot;
                    _slotDependencies[slot] = [.. slot.Requirements.SelectMany(r => DoorNodes.GetRequirementNodes(_map, r, byRoom)).Distinct().Where(x => x != node)];
                }
            }

            // Rooms already joined by a door that stays.
            foreach (var room in _map.Rooms.Values)
            {
                foreach (var door in room.Doors.Where(x => !_slotOf.ContainsKey(x)))
                {
                    _linked.Add((room.Key, door.Target));
                    _linked.Add((door.Target, room.Key));
                }
            }
        }

        public bool TryBuild(out string? error)
        {
            Distribute();

            SegmentState? previous = null;
            foreach (var segment in _segments)
            {
                if (previous != null)
                {
                    segment.Pool.AddRange(previous.Pool);
                    previous.Pool.Clear();
                }
                previous = segment;
                if (!segment.Info.IsRandomized)
                {
                    // Nodes can not be placed in a segment without doors; they pass on.
                    Use(segment, segment.Info.Start);
                    Use(segment, segment.Info.End);
                    _progress = Reach(segment);
                    continue;
                }
                if (!TryBuildSegment(segment, out error))
                    return false;
            }

            // Every node in the seed has the nodes it depends on.
            foreach (var node in _included)
            {
                var missing = node.Dependencies.FirstOrDefault(x => !_included.Contains(x));
                if (missing != null)
                {
                    error = $"{node} needs {missing}, which could not be placed";
                    return false;
                }
            }
            error = null;
            return true;
        }

        /// <summary>
        /// Picks the nodes of the seed and gives each one a segment.
        /// </summary>
        private void Distribute()
        {
            var assigned = new Dictionary<DoorNode, int>();
            var segments = _nodes.Segments;
            for (var i = 0; i < segments.Length; i++)
            {
                _segments.Add(new SegmentState(segments[i]));
                foreach (var node in DoorNodes.GetAttachedClosure(segments[i].Start).Concat(DoorNodes.GetAttachedClosure(segments[i].End)))
                    assigned.TryAdd(node, i);
            }

            // Whatever the start and end nodes depend on goes into their segment.
            for (var i = 0; i < segments.Length; i++)
            {
                foreach (var anchor in new[] { segments[i].Start, segments[i].End })
                {
                    foreach (var node in GetClosure(anchor))
                    {
                        if (assigned.TryAdd(node, i))
                            _segments[i].Pool.Add(node);
                    }
                }
            }

            // The fraction is of the nodes the start and end nodes do not need.
            var movable = _nodes.MovableNodes.Where(x => !assigned.ContainsKey(x)).ToList();
            var budget = (int)Math.Round(movable.Count * Math.Clamp(_options.RoomFraction, 0, 1));
            var randomized = Enumerable.Range(0, segments.Length).Where(i => segments[i].IsRandomized).ToArray();
            if (randomized.Length == 0)
                return;

            // Hubs (three or more doors) first, so a small graph can still branch, then the rest.
            var shuffled = Shuffle(movable);
            var candidates = shuffled.Where(x => x.Slots.Length >= 3).Concat(shuffled.Where(x => x.Slots.Length < 3)).ToList();
            var bag = new List<int>();
            foreach (var candidate in candidates)
            {
                if (movable.Count(assigned.ContainsKey) >= budget)
                    break;
                if (assigned.ContainsKey(candidate))
                    continue;

                if (bag.Count == 0)
                    bag.AddRange(Shuffle(randomized));
                var segment = bag[^1];
                bag.RemoveAt(bag.Count - 1);

                // In the segment of what the node needs: the route finder forgets the flags and
                // keys of a segment once it is left.
                var group = GetClosure(candidate).Prepend(candidate).Distinct().ToList();
                var fixedSegments = group.Where(assigned.ContainsKey).Select(x => assigned[x]).Distinct().ToList();
                if (fixedSegments.Count > 1 || (fixedSegments.Count == 1 && !segments[fixedSegments[0]].IsRandomized))
                    continue;
                if (fixedSegments.Count == 1)
                    segment = fixedSegments[0];
                foreach (var node in group)
                {
                    if (assigned.TryAdd(node, segment))
                        _segments[segment].Pool.Add(node);
                }
            }
        }

        /// <summary>
        /// The nodes a node depends on or has attached, directly or not.
        /// </summary>
        private static List<DoorNode> GetClosure(DoorNode node)
        {
            var result = new List<DoorNode>();
            var visited = new HashSet<DoorNode> { node };
            var stack = new Stack<DoorNode>(node.Dependencies.Concat(node.Attached));
            while (stack.TryPop(out var next))
            {
                if (!visited.Add(next))
                    continue;
                result.Add(next);
                foreach (var other in next.Dependencies.Concat(next.Attached))
                    stack.Push(other);
            }
            return result;
        }

        private bool TryBuildSegment(SegmentState segment, out string? error)
        {
            var start = segment.Info.Start;
            var end = segment.Info.End;
            Use(segment, start);
            segment.Pool.Remove(end);

            while (ConnectAnotherDoor(segment, ensureFreeDoor: true))
            {
            }

            if (!segment.Used.Contains(end))
            {
                var door = PickUnconnectedDoorForSegmentEnd(segment);
                var target = door == null ? null : Shuffle(end.Slots.Where(x => x.IsFree && IsOpen(x) && !_linked.Contains((door.Room.Key, x.Room.Key)))).FirstOrDefault();
                if (door == null || target == null)
                {
                    error = $"segment {segment.Info.Number} can not reach its end node {end}";
                    return false;
                }
                Connect(door, target);
                Use(segment, end);
            }

            // Attach what is left, and the doors of the end node.
            while (ConnectAnotherDoor(segment, ensureFreeDoor: false))
            {
            }

            ConnectOneWayReturns(segment);
            ConnectBackDoors(segment);

            foreach (var slot in segment.Used.SelectMany(x => x.Slots).Where(IsOpen).ToArray())
                _sealed.Add(slot);

            // Everything in the segment can be reached before it is left.
            var progress = Reach(segment);
            var missed = segment.Used.SelectMany(x => x.Rooms).FirstOrDefault(x => !progress.Rooms.Contains(x));
            if (missed != null)
            {
                error = $"segment {segment.Info.Number}: {missed} can not be reached";
                return false;
            }
            var room = segment.Used.SelectMany(x => x.Rooms).Select(_map.GetRoom).FirstOrDefault(r =>
                r!.Items.Any(x => !x.Optional && !progress.Items.Contains(x.GetLocationId(r))) ||
                r.Flags.Any(x => !progress.Flags.Contains(x.Name!)));
            if (room != null)
            {
                error = $"segment {segment.Info.Number}: an item or flag in {room.Key} can not be reached";
                return false;
            }
            var locked = GetUnopenedDoor(segment, progress);
            if (locked != null)
            {
                error = $"segment {segment.Info.Number}: {locked} can not be opened";
                return false;
            }
            foreach (var (from, to) in GetOneWayTraps(segment))
            {
                error = $"segment {segment.Info.Number}: no way back through {from} -> {to}";
                return false;
            }
            _progress = progress;
            error = null;
            return true;
        }

        /// <summary>
        /// Finds a door of the segment whose requirements the segment does not give. The route finder
        /// needs every door it finds to be opened.
        /// </summary>
        private string? GetUnopenedDoor(SegmentState segment, Progress progress)
        {
            foreach (var key in segment.Used.SelectMany(x => x.Rooms))
            {
                foreach (var door in _map.GetRoom(key)!.Doors)
                {
                    IEnumerable<MapRequirement> requirements;
                    if (_slotOf.TryGetValue(door, out var slot))
                    {
                        if (!_connected.TryGetValue(slot, out var other))
                            continue;
                        requirements = slot.Requirements.Concat(other.Requirements);
                    }
                    else
                    {
                        if (door.Kind is DoorKinds.Blocked or DoorKinds.Locked or DoorKinds.NoReturn || !_includedRooms.Contains(door.Target))
                            continue;
                        requirements = door.Requirements;
                    }
                    if (!IsMet(requirements, progress))
                        return $"{key} -> {door.Target}";
                }
            }
            return null;
        }

        /// <summary>
        /// The one-way doors of the segment whose far side can not lead back. The player could take
        /// one before finding what the rest of the segment needs, and the route finder gives up on
        /// what is behind it. A way back is to the door's room or to a room every way there passes
        /// through, which the route finder has been to before it takes the door.
        /// </summary>
        private IEnumerable<(string From, string To)> GetOneWayTraps(SegmentState segment)
        {
            foreach (var key in segment.Used.SelectMany(x => x.Rooms))
            {
                foreach (var door in _map.GetRoom(key)!.Doors)
                {
                    if (door.Kind != DoorKinds.OneWay || !_includedRooms.Contains(door.Target))
                        continue;
                    var past = WalkPastOneWay(door.Target).Rooms;
                    if (!past.Any(x => IsWayBack(segment, x, key)))
                        yield return (key, door.Target);
                }
            }
        }

        /// <summary>
        /// Whether <paramref name="other"/> is <paramref name="room"/>, the segment start or a room that
        /// every way to <paramref name="room"/> from the segment start passes through.
        /// </summary>
        private bool IsWayBack(SegmentState segment, string other, string room)
        {
            if (other == room || other == segment.Info.StartRoom)
                return true;
            var start = new Progress();
            start.Keys.UnionWith(_progress.Keys.Intersect(_reusableKeys));
            return !Walk(segment.Info.StartRoom, start, IsMet, other).Rooms.Contains(room);
        }

        private Progress WalkPastOneWay(string start) => Walk(start, new Progress(), IsMetPastOneWay);

        /// <summary>
        /// Connects an open door past a one-way door that has no way back to an open door from which
        /// it can be walked back to.
        /// </summary>
        private void ConnectOneWayReturns(SegmentState segment)
        {
            while (GetOneWayTraps(segment).FirstOrDefault() is { From: not null } trap)
            {
                var past = WalkPastOneWay(trap.To);
                var sources = Shuffle(GetUnconnectedDoors(segment).Where(x => past.Rooms.Contains(x.Room.Key) && IsMetPastOneWay(x.Requirements, past)));
                var targets = Shuffle(GetUnconnectedDoors(segment).Where(x =>
                    x.IsFree && !past.Rooms.Contains(x.Room.Key) &&
                    WalkPastOneWay(x.Room.Key).Rooms.Any(r => IsWayBack(segment, r, trap.From))));
                var pair = sources
                    .SelectMany(a => targets.Select(b => (a, b)))
                    .FirstOrDefault(x => x.a.Room != x.b.Room && !_linked.Contains((x.a.Room.Key, x.b.Room.Key)));
                if (pair.a == null)
                    return;
                Connect(pair.a, pair.b);
            }
        }

        private bool IsOpen(DoorSlot slot) => !_connected.ContainsKey(slot) && !_sealed.Contains(slot);

        private IEnumerable<DoorSlot> GetUnconnectedDoors(SegmentState segment) =>
            segment.Used.SelectMany(x => x.Slots).Where(IsOpen);

        /// <summary>
        /// A locked slot can only be connected once whatever it needs is in the segment's graph.
        /// </summary>
        private static bool CanUse(SegmentState segment, DoorSlot slot, Dictionary<DoorSlot, ImmutableArray<DoorNode>> dependencies) =>
            dependencies[slot].All(segment.Used.Contains);

        /// <summary>
        /// Open doors that can be reached now (see <see cref="Reach"/>) and opened from this side.
        /// </summary>
        private List<DoorSlot> GetReachableDoors(SegmentState segment)
        {
            var progress = Reach(segment);
            return [.. GetUnconnectedDoors(segment).Where(x => progress.Rooms.Contains(x.Room.Key) && IsMet(x.Requirements, progress))];
        }

        /// <summary>
        /// A node is placed once the nodes it and its attached nodes depend on are in the segment's graph.
        /// </summary>
        private static bool CanPlace(SegmentState segment, DoorNode node)
        {
            var group = DoorNodes.GetAttachedClosure(node);
            return group.SelectMany(x => x.Dependencies).All(x => segment.Used.Contains(x) || group.Contains(x));
        }

        /// <summary>
        /// Puts a node and the nodes attached to it into the segment's graph.
        /// </summary>
        private void Use(SegmentState segment, DoorNode node)
        {
            foreach (var other in DoorNodes.GetAttachedClosure(node))
            {
                segment.Use(other);
                segment.Pool.Remove(other);
                _included.Add(other);
                _includedRooms.UnionWith(other.Rooms);
            }
        }

        /// <summary>
        /// Connects an open door that can be reached to a free door of a part of the graph that can
        /// not be reached yet, or of a node not yet placed. Unreached parts and nodes that the graph so
        /// far (or the end node) needs come first, so that they are not left out when the doors run
        /// out. With <paramref name="ensureFreeDoor"/>, a door is kept open for the nodes still to come
        /// and the end node.
        /// </summary>
        private bool ConnectAnotherDoor(SegmentState segment, bool ensureFreeDoor)
        {
            var progress = Reach(segment);
            var sources = Shuffle(GetUnconnectedDoors(segment).Where(x => progress.Rooms.Contains(x.Room.Key) && IsMet(x.Requirements, progress)));
            var available = Shuffle(segment.Pool
                .Where(x => x != segment.Info.End && !_included.Contains(x) && CanPlace(segment, x))
                .SelectMany(x => x.Slots.Where(s => s.IsFree)));
            if (!ensureFreeDoor)
                available = [.. available.OrderByDescending(x => CountSlots(_nodeOf[x]))];

            // Parts of placed nodes that can not be reached yet come first, then nodes that are needed.
            var unreached = Shuffle(GetUnconnectedDoors(segment).Where(x => x.IsFree && !progress.Rooms.Contains(x.Room.Key)));
            var required = GetRequiredNodes(segment);
            var opened = new Dictionary<DoorNode, int>();
            int CountOpened(DoorNode node)
            {
                if (!opened.TryGetValue(node, out var count))
                {
                    count = segment.Used.Contains(node)
                        ? GetUnconnectedDoors(segment).Count(x => x.IsFree && !progress.Rooms.Contains(x.Room.Key) && _nodeOf[x] == node)
                        : CountFreeSlots(node);
                    opened[node] = count;
                }
                return count;
            }
            var groups = new[]
            {
                unreached,
                [.. available.Where(x => required.Contains(_nodeOf[x]))],
                [.. available.Where(x => !required.Contains(_nodeOf[x]))],
            };
            foreach (var group in groups)
            {
                foreach (var source in sources)
                {
                    foreach (var target in group)
                    {
                        if (source.Room == target.Room || _linked.Contains((source.Room.Key, target.Room.Key)))
                            continue;
                        if (ensureFreeDoor && sources.Count - 1 + CountOpened(_nodeOf[target]) - 1 <= 0)
                            continue;

                        Connect(source, target);
                        Use(segment, _nodeOf[target]);
                        return true;
                    }
                }
            }
            return false;
        }

        /// <summary>
        /// Nodes not yet placed that the segment's graph or its end node depend on, directly or not.
        /// </summary>
        private HashSet<DoorNode> GetRequiredNodes(SegmentState segment)
        {
            var result = new HashSet<DoorNode>();
            var stack = new Stack<DoorNode>(segment.Used.Concat(DoorNodes.GetAttachedClosure(segment.Info.End)));
            var visited = new HashSet<DoorNode>();
            while (stack.TryPop(out var node))
            {
                if (!visited.Add(node))
                    continue;
                if (!_included.Contains(node))
                    result.Add(node);
                foreach (var other in node.Dependencies.Concat(node.Attached))
                    stack.Push(other);
            }
            return result;
        }

        private static int CountSlots(DoorNode node) => DoorNodes.GetAttachedClosure(node).Sum(x => x.Slots.Length);

        private static int CountFreeSlots(DoorNode node) => DoorNodes.GetAttachedClosure(node).Sum(x => x.Slots.Count(s => s.IsFree));

        /// <summary>
        /// Picks one of the reachable open doors furthest from the segment start.
        /// </summary>
        private DoorSlot? PickUnconnectedDoorForSegmentEnd(SegmentState segment)
        {
            var depth = new Dictionary<DoorNode, int> { [segment.Info.Start] = 0 };
            var queue = new Queue<DoorNode>([segment.Info.Start]);
            while (queue.TryDequeue(out var node))
            {
                var next = node.Slots.Where(_connected.ContainsKey).Select(x => _nodeOf[_connected[x]]).Concat(node.Attached);
                foreach (var other in next)
                {
                    if (depth.TryAdd(other, depth[node] + 1))
                        queue.Enqueue(other);
                }
            }

            var open = GetReachableDoors(segment).Where(x => depth.ContainsKey(_nodeOf[x])).ToList();
            if (open.Count == 0)
                return null;
            var best = open.Max(x => depth[_nodeOf[x]]);
            var candidates = open.Where(x => depth[_nodeOf[x]] == best).ToList();
            return candidates[_rng.Next(0, candidates.Count)];
        }

        /// <summary>
        /// Connects leftover doors to each other: a free door of another node, not in a room the
        /// door's room already has a door to.
        /// </summary>
        private void ConnectBackDoors(SegmentState segment)
        {
            foreach (var door in Shuffle(GetUnconnectedDoors(segment)))
            {
                if (!IsOpen(door) || !CanUse(segment, door, _slotDependencies))
                    continue;
                var potential = Shuffle(GetUnconnectedDoors(segment))
                    .FirstOrDefault(x => x != door && x.IsFree && x.Room != door.Room && !_linked.Contains((door.Room.Key, x.Room.Key)));
                if (potential != null)
                    Connect(door, potential);
            }
        }

        private void Connect(DoorSlot a, DoorSlot b)
        {
            if (!IsOpen(a) || !IsOpen(b))
                throw new InvalidOperationException($"{a} or {b} is already connected.");
            _connected[a] = b;
            _connected[b] = a;
            _linked.Add((a.Room.Key, b.Room.Key));
            _linked.Add((b.Room.Key, a.Room.Key));
            _connections.Add((a, b));
        }

        /// <summary>
        /// An optimistic walk of the segment from its start, on top of what earlier segments gave:
        /// keys that are not fixed are taken to be found in time (the key randomizer places them
        /// later), a fixed key only once its location is reached, a flag once it is set and a room
        /// once it is reached. Partners are taken to be there. It is used to grow the graph from
        /// doors that can be reached, and to check that a segment can be finished.
        /// </summary>
        private Progress Reach(SegmentState segment)
        {
            // Past a no-return door the route finder only keeps what every way there needs, so a
            // segment does not count on the flags, rooms or used-up keys of earlier segments.
            var progress = new Progress();
            progress.Keys.UnionWith(_progress.Keys.Intersect(_reusableKeys));
            return Walk(segment.Info.StartRoom, progress, IsMet);
        }

        /// <summary>
        /// Walks the graph so far from <paramref name="start"/>, opening the doors, items and flags
        /// whose requirements <paramref name="isMet"/> accepts.
        /// </summary>
        private Progress Walk(string start, Progress progress, Func<IEnumerable<MapRequirement>, Progress, bool> isMet, string? avoid = null)
        {
            progress.Reach(start);
            bool changed;
            do
            {
                changed = false;
                foreach (var key in progress.Rooms.ToArray())
                {
                    var room = _map.GetRoom(key)!;
                    foreach (var door in room.Doors)
                    {
                        string target;
                        IEnumerable<MapRequirement> requirements;
                        if (_slotOf.TryGetValue(door, out var slot))
                        {
                            if (!_connected.TryGetValue(slot, out var other))
                                continue;
                            // The key randomizer's graph has one two-way edge per door, with the
                            // requirements of both sides.
                            target = other.Room.Key;
                            requirements = slot.Requirements.Concat(other.Requirements);
                        }
                        else
                        {
                            if (door.Kind is DoorKinds.Blocked or DoorKinds.Locked or DoorKinds.NoReturn || !_includedRooms.Contains(door.Target))
                                continue;
                            target = door.Target;
                            requirements = door.Requirements;
                        }
                        if (target != avoid && !progress.Rooms.Contains(target) && isMet(requirements, progress))
                        {
                            progress.Reach(target);
                            changed = true;
                        }
                    }
                    foreach (var location in room.Items)
                    {
                        if (!progress.Items.Contains(location.GetLocationId(room)) && isMet(location.Requirements, progress))
                        {
                            progress.Items.Add(location.GetLocationId(room));
                            if (location.Fixed && location.Item is int item && _fixedKeys.Contains(item))
                                progress.Keys.Add(item);
                            changed = true;
                        }
                    }
                    foreach (var flag in room.Flags)
                    {
                        if (!progress.Flags.Contains(flag.Name!) && isMet(flag.Requirements, progress))
                        {
                            progress.Flags.Add(flag.Name!);
                            changed = true;
                        }
                    }
                }
            } while (changed);
            return progress;
        }

        private bool IsMet(IEnumerable<MapRequirement> requirements, Progress progress) => requirements.All(r => r.Kind switch
        {
            MapRequirementKind.Item => !_fixedKeys.Contains(r.ItemId) || progress.Keys.Contains(r.ItemId),
            MapRequirementKind.Flag => progress.Flags.Contains(r.Value),
            MapRequirementKind.Room => progress.Ever.Contains(r.Value),
            _ => true,
        });

        /// <summary>
        /// What can be opened past a one-way door, before the way back: the route finder only has
        /// the keys that are not used up, and the flags and rooms found past the door.
        /// </summary>
        private bool IsMetPastOneWay(IEnumerable<MapRequirement> requirements, Progress progress) => requirements.All(r => r.Kind switch
        {
            MapRequirementKind.Item => _allReusableKeys.Contains(r.ItemId),
            MapRequirementKind.Flag => progress.Flags.Contains(r.Value),
            MapRequirementKind.Room => progress.Ever.Contains(r.Value),
            _ => true,
        });

        public DoorRandomizerResult CreateResult()
        {
            var result = _map.Clone();
            foreach (var key in result.Rooms.Keys.Where(x => !_includedRooms.Contains(x)).ToArray())
                result.Rooms.Remove(key);

            // Doors that stay and lead out of the seed are locked from this side (doors that open
            // are inside a node or attach the node behind them), and stay locked.
            var slotDoors = _nodes.Slots.Select(x => (x.Room.Key, x.DoorId)).ToHashSet();
            foreach (var room in result.Rooms.Values)
                room.Doors = [.. room.Doors.Where(x => (x.Id is int id && slotDoors.Contains((room.Key, id))) || _includedRooms.Contains(x.Target))];

            var changes = new List<DoorChange>();
            foreach (var slot in _included.SelectMany(x => x.Slots))
            {
                var room = result.GetRoom(slot.Room.Key)!;
                var door = room.Doors.Single(x => x.Id == slot.DoorId && x.Target == slot.VanillaTarget);
                if (_connected.TryGetValue(slot, out var other))
                {
                    door.Target = other.Room.Key;
                    door.Requires = [.. slot.Requires];
                    var roomId = RoomIds.GetIndex(other.Room.GameId);
                    if (roomId != slot.Script.TargetRoomId || other.Entry != slot.Script.TargetEntry)
                    {
                        changes.Add(new DoorChange(slot.Room.Key, slot.DoorId, slot.VanillaTarget, other.Room.Key,
                            slot.Script.TargetRoomId, slot.Script.TargetEntry, roomId, other.Entry, slot.Script.Offsets, GetGameRoom(slot)));
                    }
                }
                else
                {
                    room.Doors = [.. room.Doors.Where(x => x != door)];
                    changes.Add(new DoorChange(slot.Room.Key, slot.DoorId, slot.VanillaTarget, null,
                        slot.Script.TargetRoomId, slot.Script.TargetEntry, -1, -1, slot.Script.Offsets, GetGameRoom(slot)));
                }
            }

            var layouts = _segments
                .Select(x => new DoorSegmentLayout(
                    x.Info.Number,
                    x.Info.StartRoom,
                    x.Info.IsRandomized,
                    [.. x.Used.SelectMany(n => n.Rooms).Distinct().Order(StringComparer.Ordinal)]))
                .ToImmutableArray();

            return new DoorRandomizerResult(
                result,
                [.. changes.OrderBy(x => x.Room, StringComparer.Ordinal).ThenBy(x => x.DoorId)],
                layouts,
                [.. _connections],
                [.. _sealed.OrderBy(x => x.Room.Key, StringComparer.Ordinal).ThenBy(x => x.DoorId)],
                [.. _map.Rooms.Keys.Where(x => !_includedRooms.Contains(x)).Order(StringComparer.Ordinal)]);
        }

        private static string? GetGameRoom(DoorSlot slot) => slot.Room.GameId == slot.Room.Key ? null : slot.Room.GameId;

        private List<T> Shuffle<T>(IEnumerable<T> items)
        {
            var list = items.ToList();
            for (var i = list.Count - 1; i > 0; i--)
            {
                var j = _rng.Next(0, i + 1);
                (list[i], list[j]) = (list[j], list[i]);
            }
            return list;
        }

        private sealed class SegmentState(DoorSegment info)
        {
            public DoorSegment Info => info;
            public List<DoorNode> Used { get; } = [];
            public List<DoorNode> Pool { get; } = [];

            public void Use(DoorNode node)
            {
                if (!Used.Contains(node))
                    Used.Add(node);
            }
        }

        private sealed class Progress
        {
            public HashSet<string> Rooms { get; private init; } = [];
            public HashSet<string> Ever { get; private init; } = [];
            public HashSet<string> Items { get; private init; } = [];
            public HashSet<string> Flags { get; private init; } = [];
            public HashSet<int> Keys { get; private init; } = [];

            public void Reach(string room)
            {
                Rooms.Add(room);
                Ever.Add(room);
            }

            public Progress Clone() => new()
            {
                Rooms = [.. Rooms],
                Ever = [.. Ever],
                Items = [.. Items],
                Flags = [.. Flags],
                Keys = [.. Keys],
            };
        }
    }
}
