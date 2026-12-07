using System.Collections.Immutable;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;

namespace IntelOrca.Biohazard.BioRand.RE0.Doors;

/// <summary>
/// A room node (piece): one or more rooms joined by doors that are not slots. The door randomizer
/// connects nodes to each other through their <see cref="Slots"/>. Most nodes are one room; the
/// story, boss and lift rooms that keep their doors pull their neighbours into bigger nodes.
/// </summary>
public sealed class DoorNode(int index, ImmutableArray<string> rooms, ImmutableArray<DoorSlot> slots)
{
    public int Index => index;

    /// <summary>
    /// Map rooms (keys) of the node, sorted.
    /// </summary>
    public ImmutableArray<string> Rooms => rooms;

    /// <summary>
    /// The node's randomizable doors.
    /// </summary>
    public ImmutableArray<DoorSlot> Slots => slots;

    /// <summary>
    /// Nodes this node leads to through doors that stay and only open one way (one-way doors, and
    /// doors unlocked from this side). They are in the graph whenever this node is.
    /// </summary>
    public ImmutableArray<DoorNode> Attached { get; internal set; } = [];

    /// <summary>
    /// Nodes that must be in the seed, in the same or an earlier segment, when this one is: they
    /// set a flag, are named by a <c>room(...)</c> requirement or hold a fixed key that an edge
    /// inside this node needs (the slots' own requirements are not counted here).
    /// </summary>
    public ImmutableArray<DoorNode> Dependencies { get; internal set; } = [];

    public override string ToString() => Rooms.Length == 1 ? Rooms[0] : $"{Rooms[0]}+{Rooms.Length - 1}";
}

/// <summary>
/// A story segment: the part of the game between two no-return points or splits. The segment
/// starts in <see cref="Start"/> and is left from <see cref="End"/> (the node with its no-return
/// exit or split, or the end room). Nodes are only connected within a segment, so every no-return
/// edge stays where it is.
/// </summary>
/// <param name="StartRoom">Room the segment starts in: the begin room, a no-return target or a split side's first room.</param>
public sealed record DoorSegment(int Number, string StartRoom, DoorNode Start, DoorNode End)
{
    /// <summary>
    /// The doors can be reconnected: the start or end node, or a node attached to them, has slots.
    /// </summary>
    public bool IsRandomized => DoorNodes.GetAttachedClosure(Start).Concat(DoorNodes.GetAttachedClosure(End)).Any(x => !x.Slots.IsEmpty);

    public override string ToString() => $"{Number}: {Start} -> {End}";
}

/// <summary>
/// The nodes and segments of a map, for a set of slots.
/// </summary>
public sealed class DoorNodes
{
    private readonly Dictionary<string, DoorNode> _nodeOf;

    public Map Map { get; }
    public ImmutableArray<DoorSlot> Slots { get; }
    public ImmutableArray<DoorNode> Nodes { get; }

    /// <summary>
    /// Segments in story order.
    /// </summary>
    public ImmutableArray<DoorSegment> Segments { get; }

    private DoorNodes(Map map, ImmutableArray<DoorSlot> slots, ImmutableArray<DoorNode> nodes, Dictionary<string, DoorNode> nodeOf, ImmutableArray<DoorSegment> segments)
    {
        Map = map;
        Slots = slots;
        Nodes = nodes;
        _nodeOf = nodeOf;
        Segments = segments;
    }

    public DoorNode GetNode(string room) => _nodeOf[room];

    /// <summary>
    /// The start and end nodes of the segments, and the nodes attached to them: always in a seed.
    /// </summary>
    public IEnumerable<DoorNode> AnchorNodes =>
        Segments.SelectMany(x => GetAttachedClosure(x.Start).Concat(GetAttachedClosure(x.End))).Distinct();

    /// <summary>
    /// Nodes with slots that are not anchors: the nodes a seed may include or leave out.
    /// </summary>
    public IEnumerable<DoorNode> MovableNodes
    {
        get
        {
            var anchors = AnchorNodes.ToHashSet();
            return Nodes.Where(x => !anchors.Contains(x) && !x.Slots.IsEmpty);
        }
    }

    /// <summary>
    /// A node and every node attached to it, directly or not.
    /// </summary>
    public static List<DoorNode> GetAttachedClosure(DoorNode node)
    {
        var result = new List<DoorNode>();
        var visited = new HashSet<DoorNode>();
        var stack = new Stack<DoorNode>([node]);
        while (stack.TryPop(out var next))
        {
            if (!visited.Add(next))
                continue;
            result.Add(next);
            foreach (var attached in next.Attached)
                stack.Push(attached);
        }
        return result;
    }

    public static DoorNodes Create(Map map, DoorTable table, DoorMode mode) =>
        Create(map, DoorRules.GetSlots(map, table, mode));

    public static DoorNodes Create(Map map, IEnumerable<DoorSlot> slots)
    {
        var slotList = slots.ToList();

        // A game room's script serves all of its map nodes, so its slots are only usable when all
        // of them end up in one node.
        while (true)
        {
            var (nodeOf, _) = Group(map, slotList);
            var split = slotList
                .Select(x => x.Room.GameId)
                .Distinct()
                .Where(id => map.Rooms.Values.Where(r => r.GameId == id).Select(r => nodeOf[r.Key]).Distinct().Count() > 1)
                .ToHashSet();
            if (split.Count == 0)
                break;
            var removed = slotList.Where(x => split.Contains(x.Room.GameId)).Select(x => (x.Room.Key, x.VanillaTarget)).ToHashSet();
            slotList.RemoveAll(x => removed.Contains((x.Room.Key, x.VanillaTarget)) || removed.Contains((x.VanillaTarget, x.Room.Key)));
        }

        var (groupOf, groups) = Group(map, slotList);
        var nodes = new List<DoorNode>();
        var byRoom = new Dictionary<string, DoorNode>();
        foreach (var group in groups)
        {
            var rooms = group.Order(StringComparer.Ordinal).ToImmutableArray();
            var roomSet = rooms.ToHashSet();
            var node = new DoorNode(nodes.Count, rooms, [.. slotList.Where(x => roomSet.Contains(x.Room.Key))]);
            nodes.Add(node);
            foreach (var room in rooms)
                byRoom[room] = node;
        }

        foreach (var node in nodes)
        {
            node.Dependencies = GetDependencies(map, node, byRoom, slotList);
            node.Attached = [.. node.Rooms
                .SelectMany(r => map.GetRoom(r)!.Doors)
                .Where(x => x.Kind is DoorKinds.OneWay or DoorKinds.Unlock && byRoom.ContainsKey(x.Target))
                .Select(x => byRoom[x.Target])
                .Where(x => x != node)
                .Distinct()
                .OrderBy(x => x.Index)];
        }

        var segments = CreateSegments(map, byRoom);
        return new DoorNodes(map, [.. slotList], [.. nodes], byRoom, segments);
    }

    /// <summary>
    /// Groups rooms joined by two-way doors that are not slots. Doors that only open one way (one-way
    /// doors, and doors locked from one side) do not join rooms: the room behind one can not be
    /// reached from the other. No-return and blocked doors are segment boundaries and walls.
    /// </summary>
    private static (Dictionary<string, string> GroupOf, List<List<string>> Groups) Group(Map map, List<DoorSlot> slots)
    {
        var slotDoors = slots.Select(x => x.Door).ToHashSet();
        var parent = map.Rooms.Keys.ToDictionary(x => x, x => x);
        string Find(string x)
        {
            while (parent[x] != x)
                x = parent[x] = parent[parent[x]];
            return x;
        }
        foreach (var room in map.Rooms.Values)
        {
            foreach (var door in room.Doors)
            {
                if (slotDoors.Contains(door) || door.Kind != null || !parent.ContainsKey(door.Target))
                    continue;
                parent[Find(room.Key)] = Find(door.Target);
            }
        }

        var groups = map.Rooms.Keys
            .Order(StringComparer.Ordinal)
            .GroupBy(Find)
            .Select(x => x.ToList())
            .OrderBy(x => x[0], StringComparer.Ordinal)
            .ToList();
        var groupOf = new Dictionary<string, string>();
        foreach (var group in groups)
        {
            foreach (var room in group)
                groupOf[room] = group[0];
        }
        return (groupOf, groups);
    }

    /// <summary>
    /// Gets the nodes that the requirements of a node's fixed doors, items and flags point at.
    /// </summary>
    private static ImmutableArray<DoorNode> GetDependencies(Map map, DoorNode node, Dictionary<string, DoorNode> byRoom, List<DoorSlot> slots)
    {
        var slotDoors = slots.Select(x => x.Door).ToHashSet();
        var result = new HashSet<DoorNode>();
        foreach (var key in node.Rooms)
        {
            var room = map.GetRoom(key)!;
            var edges = room.Doors.Where(x => !slotDoors.Contains(x) && x.Kind != DoorKinds.NoReturn).Cast<MapEdge>().Concat(room.Items).Concat(room.Flags);
            foreach (var requirement in edges.SelectMany(x => x.Requirements))
                result.UnionWith(GetRequirementNodes(map, requirement, byRoom));
        }
        result.Remove(node);
        return [.. result.OrderBy(x => x.Index)];
    }

    /// <summary>
    /// Gets the nodes a requirement needs: the room of a <c>room(...)</c>, the rooms that set a flag,
    /// and the room of a fixed key.
    /// </summary>
    internal static IEnumerable<DoorNode> GetRequirementNodes(Map map, MapRequirement requirement, IReadOnlyDictionary<string, DoorNode> byRoom)
    {
        switch (requirement.Kind)
        {
            case MapRequirementKind.Room:
                if (byRoom.TryGetValue(requirement.Value, out var node))
                    yield return node;
                break;
            case MapRequirementKind.Flag:
                foreach (var room in map.Rooms.Values.Where(x => x.Flags.Any(f => f.Name == requirement.Value)))
                    yield return byRoom[room.Key];
                break;
            case MapRequirementKind.Item:
                foreach (var (room, _) in map.AllItemLocations.Where(x => x.Location.Fixed && !x.Location.Optional && x.Location.Item == requirement.ItemId))
                    yield return byRoom[room.Key];
                break;
        }
    }

    /// <summary>
    /// Splits the map into story segments, in story order: from the begin room, each segment is left
    /// through its no-return doors and splits. Rooms of a segment are joined by doors other than
    /// no-return and blocked doors.
    /// </summary>
    private static ImmutableArray<DoorSegment> CreateSegments(Map map, Dictionary<string, DoorNode> byRoom)
    {
        var adjacent = map.Rooms.Keys.ToDictionary(x => x, _ => new List<string>());
        foreach (var room in map.Rooms.Values)
        {
            foreach (var door in room.Doors)
            {
                if (door.Kind is DoorKinds.NoReturn or DoorKinds.Blocked || !adjacent.ContainsKey(door.Target))
                    continue;
                adjacent[room.Key].Add(door.Target);
                adjacent[door.Target].Add(room.Key);
            }
        }

        var result = ImmutableArray.CreateBuilder<DoorSegment>();
        if (map.BeginRoom is not MapRoom begin)
            return result.ToImmutable();

        var visited = new HashSet<string>();
        var queue = new Queue<string>([begin.Key]);
        while (queue.TryDequeue(out var start))
        {
            if (visited.Contains(start))
                continue;

            var rooms = new List<string>();
            var bfs = new Queue<string>([start]);
            while (bfs.TryDequeue(out var key))
            {
                if (!visited.Add(key))
                    continue;
                rooms.Add(key);
                foreach (var next in adjacent[key])
                    bfs.Enqueue(next);
            }

            // Exits, in room order: no-return doors and splits.
            string? exit = null;
            foreach (var key in rooms.Order(StringComparer.Ordinal))
            {
                var room = map.GetRoom(key)!;
                foreach (var door in room.Doors.Where(x => x.Kind == DoorKinds.NoReturn))
                {
                    exit ??= key;
                    queue.Enqueue(door.Target);
                }
                foreach (var split in map.Splits.Values.Where(x => x.From == key))
                {
                    exit ??= key;
                    foreach (var side in split.Sides.Values)
                        queue.Enqueue(side.Begin);
                }
                if (room.HasTag(MapTags.End))
                    exit ??= key;
            }
            result.Add(new DoorSegment(result.Count + 1, start, byRoom[start], byRoom[exit ?? start]));
        }
        return result.ToImmutable();
    }
}
