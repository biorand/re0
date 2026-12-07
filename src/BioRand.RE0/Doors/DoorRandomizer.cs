using System.Collections.Immutable;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;

namespace IntelOrca.Biohazard.BioRand.RE0.Doors;

/// <summary>
/// A door whose target changed: the script door in <see cref="Room"/> now leads to
/// <see cref="NewTargetRoomId"/>:<see cref="NewTargetEntry"/>.
/// </summary>
/// <param name="Room">Map room (and game room) of the door.</param>
/// <param name="DoorId">Door index (<see cref="MapDoor.Id"/>).</param>
/// <param name="OldTarget">Vanilla target map room.</param>
/// <param name="NewTarget">New target map room.</param>
public sealed record DoorChange(
    string Room,
    int DoorId,
    string OldTarget,
    string NewTarget,
    int OldTargetRoomId,
    int OldTargetEntry,
    int NewTargetRoomId,
    int NewTargetEntry,
    ImmutableArray<int> Offsets)
{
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

    public override string ToString() =>
        $"{Room} door {DoorId}: {RoomIds.GetCode(OldTargetRoomId)}:{OldTargetEntry} -> {RoomIds.GetCode(NewTargetRoomId)}:{NewTargetEntry}";
}

/// <summary>
/// Part of the game between two no-return points (the train, the facility up to the cable car,
/// Rebecca's side of the cable car split, the treatment plant, ...). Doors are only reconnected
/// within a segment, so every no-return edge stays where it is. RE0's segments are fixed by the
/// story (classic's <c>doors/segments</c> picks segment ends, which RE0 can not move).
/// </summary>
/// <param name="Start">First room of the segment (begin room, target of a no-return door or a split side).</param>
public sealed record DoorSegment(int Number, string? Start, ImmutableArray<string> Rooms);

public sealed class DoorRandomizerResult(Map map, ImmutableArray<DoorChange> changes, ImmutableArray<DoorSegment> segments)
{
    /// <summary>
    /// The map with the new door targets.
    /// </summary>
    public Map Map => map;

    /// <summary>
    /// Doors whose target changed, by room and door id.
    /// </summary>
    public ImmutableArray<DoorChange> Changes => changes;

    public ImmutableArray<DoorSegment> Segments => segments;
}

/// <summary>
/// Reconnects doors between rooms, adapted from BioRand classic's <c>DoorRandomizer</c>.
/// </summary>
/// <remarks>
/// <para>
/// RE0 doors can only be retargeted (their <c>.bes2</c> operands), not locked, sealed or given new
/// locks, so unlike classic every room stays in the game and every shuffled door is connected to
/// another shuffled door. Locks stay on their vanilla doors and the key randomizer is run again on
/// the new graph.
/// </para>
/// <para>
/// Doors are only reconnected within a <see cref="DoorSegment"/>. In a segment, rooms joined by
/// plain doors that stay form pieces, and pieces joined by the shuffled doors in vanilla form
/// clusters: inside a cluster every room is reached from every other without a key, and clusters
/// are joined only by doors that stay (locks, flags, one-way doors). In vanilla each cluster is a
/// tree of pieces. Each cluster is rebuilt as a new random tree: from a root piece, a random open
/// door of the pieces placed so far is connected to a door of a new piece, until every piece is
/// placed. While only one open door is left, only pieces with several doors (hubs) are taken, so the
/// tree never closes early (classic's "ensure free door"). A door is never connected to a door of its
/// own room or of a room it already leads to.
/// </para>
/// <para>
/// So every lock, flag and one-way door still guards the same rooms, and the game needs the same keys
/// in the same order, just through different doors. The only exception is filler: dead ends and
/// corridors with nothing but shuffled doors (no typewriter, fixed key or <c>room(...)</c>
/// requirement). Fillers with the same number of doors trade clusters, which moves their items
/// earlier or later; the key randomizer is run on the new graph and a layout it can not route is
/// replaced.
/// </para>
/// <para>
/// A layout is kept only if a typewriter (<see cref="MapTags.Save"/>) can be reached from each
/// segment start through doors without requirements, when vanilla allows it.
/// </para>
/// </remarks>
public sealed class DoorRandomizer
{
    public const int MaxAttempts = 500;

    private static readonly Lazy<DoorTable> s_embeddedTable = new(DoorTable.LoadEmbedded);

    private readonly DoorTable _table;

    public DoorRandomizer(DoorTable? table = null)
    {
        _table = table ?? s_embeddedTable.Value;
    }

    public DoorRandomizerResult Randomize(Map map, DoorRandomizerOptions options, Rng rng)
    {
        var segments = GetSegments(map);
        var saveSegments = segments.Where(x => x.Start != null && HasAccessibleSave(map, x.Start)).ToArray();
        var pairs = PickPairs(map, options, rng);
        var segmentOf = segments.SelectMany(s => s.Rooms.Select(r => (r, s.Number))).ToDictionary(x => x.r, x => x.Number);

        for (var attempt = 0; attempt < MaxAttempts; attempt++)
        {
            var connections = new List<(DoorSlot, DoorSlot)>();
            var ok = true;
            foreach (var segment in segments)
            {
                var segmentPairs = pairs.Where(x => segmentOf[x.A.Room.Key] == segment.Number).ToArray();
                if (segmentPairs.Length == 0)
                    continue;
                if (!TryShuffleSegment(map, segment, segmentPairs, rng, connections))
                {
                    ok = false;
                    break;
                }
            }
            if (!ok)
                continue;

            var result = Apply(map, connections, segments);
            if (saveSegments.All(x => HasAccessibleSave(result.Map, x.Start!)))
                return result;
        }
        throw new RandomizerUserException("Door randomizer: no layout found that connects every room.");
    }

    /// <summary>
    /// Gets the door pairs to shuffle: those allowed by <see cref="DoorRules"/> whose two rooms are
    /// both picked by <see cref="DoorRandomizerOptions.RoomFraction"/>.
    /// </summary>
    private ImmutableArray<DoorPair> PickPairs(Map map, DoorRandomizerOptions options, Rng rng)
    {
        var pairs = DoorRules.GetPairs(map, _table, options.Mode);
        if (options.RoomFraction >= 1)
            return pairs;

        var rooms = pairs.SelectMany(x => new[] { x.A.Room.Key, x.B.Room.Key }).Distinct().Order(StringComparer.Ordinal).ToList();
        Shuffle(rooms, rng);
        var picked = rooms.Take((int)Math.Round(rooms.Count * options.RoomFraction)).ToHashSet();
        return [.. pairs.Where(x => picked.Contains(x.A.Room.Key) && picked.Contains(x.B.Room.Key))];
    }

    private static bool TryShuffleSegment(Map map, DoorSegment segment, DoorPair[] pairs, Rng rng, List<(DoorSlot, DoorSlot)> connections)
    {
        var shuffled = pairs.SelectMany(x => new[] { x.A, x.B }).ToArray();
        var shuffledDoors = shuffled.Select(x => x.Door).ToHashSet();

        // Pieces: rooms of the segment joined by doors that stay and can be walked through both
        // ways without any requirement. Locked, one-way and flag doors do not join pieces: a piece
        // attached behind one could cut the rest of the segment off behind a lock.
        var pieceOf = new Dictionary<string, string>();
        string Find(string x)
        {
            while (pieceOf[x] != x)
                x = pieceOf[x] = pieceOf[pieceOf[x]];
            return x;
        }
        foreach (var room in segment.Rooms)
            pieceOf[room] = room;

        // Rooms already directly connected (by doors that stay), so no second door is added between them.
        var linked = new HashSet<(string, string)>();
        foreach (var key in segment.Rooms)
        {
            var room = map.GetRoom(key)!;
            foreach (var door in room.Doors)
            {
                if (shuffledDoors.Contains(door) || !pieceOf.ContainsKey(door.Target))
                    continue;
                linked.Add((key, door.Target));
                linked.Add((door.Target, key));
                if (door.Kind == null && door.Requires.Length == 0)
                    pieceOf[Find(key)] = Find(door.Target);
            }
        }

        var pieces = shuffled
            .GroupBy(x => Find(x.Room.Key))
            .ToDictionary(x => x.Key, x => x.OrderBy(s => s.Room.Key, StringComparer.Ordinal).ThenBy(s => s.DoorId).ToList());

        // Clusters: pieces joined by the shuffled doors in vanilla. Inside a cluster every room can be
        // reached from every other one without a key. Clusters are joined to each other only by
        // doors that stay (locks, flags, one-way doors).
        var clusterOf = pieces.Keys.ToDictionary(x => x, x => x);
        string FindCluster(string x)
        {
            while (clusterOf[x] != x)
                x = clusterOf[x] = clusterOf[clusterOf[x]];
            return x;
        }
        foreach (var pair in pairs)
            clusterOf[FindCluster(Find(pair.A.Room.Key))] = FindCluster(Find(pair.B.Room.Key));
        var assignment = pieces.Keys.ToDictionary(x => x, FindCluster);

        // Filler: pieces with nothing but shuffled doors (dead ends and corridors). Fillers with the
        // same number of doors trade clusters, so each cluster keeps as many doors as it needs to
        // stay connected. Everything else is an anchor and stays in its cluster.
        var anchors = GetAnchors(map, segment, pieceOf.Keys, Find, shuffledDoors);
        foreach (var group in pieces.Keys.Where(x => !anchors.Contains(x)).Order(StringComparer.Ordinal).GroupBy(x => pieces[x].Count))
        {
            var fillers = group.ToList();
            var clusters = fillers.Select(x => assignment[x]).ToList();
            Shuffle(clusters, rng);
            for (var i = 0; i < fillers.Count; i++)
                assignment[fillers[i]] = clusters[i];
        }

        var result = new List<(DoorSlot, DoorSlot)>();
        foreach (var cluster in assignment.GroupBy(x => x.Value).OrderBy(x => x.Key, StringComparer.Ordinal))
        {
            var members = cluster.Select(x => x.Key).Order(StringComparer.Ordinal).ToList();
            var root = members.FirstOrDefault(anchors.Contains) ?? members[0];
            if (!TryConnectCluster(pieces, members, root, linked, rng, result))
                return false;
        }

        connections.AddRange(result);
        return true;
    }

    /// <summary>
    /// Gets the pieces that must stay in their vanilla cluster: those with a door that stays (lock,
    /// flag, one-way door, door from another segment), the segment start, typewriters, fixed keys
    /// (which the key randomizer can not move later in the route) and rooms named by a
    /// <c>room(...)</c> requirement.
    /// </summary>
    private static HashSet<string> GetAnchors(Map map, DoorSegment segment, IEnumerable<string> segmentRooms, Func<string, string> find, HashSet<MapDoor> shuffledDoors)
    {
        var rooms = segmentRooms.ToHashSet();
        var anchors = new HashSet<string>();
        void Add(string room)
        {
            if (rooms.Contains(room))
                anchors.Add(find(room));
        }

        if (segment.Start != null)
            Add(segment.Start);
        foreach (var room in map.Rooms.Values)
        {
            foreach (var door in room.Doors)
            {
                if (shuffledDoors.Contains(door))
                    continue;
                var inside = rooms.Contains(room.Key) && rooms.Contains(door.Target) && find(room.Key) == find(door.Target);
                if (inside && door.Kind == null && door.Requires.Length == 0)
                    continue;
                Add(room.Key);
                Add(door.Target);
            }

            if (room.HasTag(MapTags.Save))
                Add(room.Key);
            if (room.Items.Any(x => x.Fixed && x.Item is int item && map.GetItem(item) is { IsKey: true }))
                Add(room.Key);
            foreach (var requirement in room.AllEdges.SelectMany(x => x.Requirements))
            {
                if (requirement.Kind == MapRequirementKind.Room)
                    Add(requirement.Value);
            }
        }
        return anchors;
    }

    /// <summary>
    /// Connects the pieces of a cluster into a random tree, from <paramref name="root"/>. Doors left
    /// over (only when the cluster has more doors than a tree needs) are paired with each other.
    /// </summary>
    private static bool TryConnectCluster(
        Dictionary<string, List<DoorSlot>> pieces,
        List<string> members,
        string root,
        HashSet<(string, string)> linked,
        Rng rng,
        List<(DoorSlot, DoorSlot)> result)
    {
        var frontier = new List<DoorSlot>(pieces[root]);
        var remaining = members.Where(x => x != root).ToList();
        while (remaining.Count != 0)
        {
            var options = new List<(DoorSlot From, DoorSlot To, string Piece)>();
            foreach (var piece in remaining)
            {
                var slots = pieces[piece];
                // Keep a free door open while pieces are left to place.
                if (remaining.Count > 1 && frontier.Count - 1 + slots.Count - 1 <= 0)
                    continue;
                foreach (var from in frontier)
                {
                    foreach (var to in slots)
                    {
                        if (CanConnect(from, to, linked))
                            options.Add((from, to, piece));
                    }
                }
            }
            if (options.Count == 0)
                return false;

            var (a, b, placed) = options[rng.Next(0, options.Count)];
            Connect(a, b, linked, result);
            frontier.Remove(a);
            frontier.AddRange(pieces[placed].Where(x => x != b));
            remaining.Remove(placed);
        }

        // Filler: pair the doors that are left.
        Shuffle(frontier, rng);
        while (frontier.Count != 0)
        {
            var a = frontier[0];
            var index = frontier.FindIndex(1, x => CanConnect(a, x, linked));
            if (index == -1)
                return false;
            var b = frontier[index];
            Connect(a, b, linked, result);
            frontier.RemoveAt(index);
            frontier.RemoveAt(0);
        }
        return true;
    }

    private static bool CanConnect(DoorSlot a, DoorSlot b, HashSet<(string, string)> linked) =>
        a.Room.Key != b.Room.Key && !linked.Contains((a.Room.Key, b.Room.Key));

    private static void Connect(DoorSlot a, DoorSlot b, HashSet<(string, string)> linked, List<(DoorSlot, DoorSlot)> result)
    {
        linked.Add((a.Room.Key, b.Room.Key));
        linked.Add((b.Room.Key, a.Room.Key));
        result.Add((a, b));
    }

    private static DoorRandomizerResult Apply(Map map, List<(DoorSlot, DoorSlot)> connections, ImmutableArray<DoorSegment> segments)
    {
        var result = map.Clone();
        var changes = ImmutableArray.CreateBuilder<DoorChange>();
        foreach (var (a, b) in connections)
        {
            SetTarget(a, b);
            SetTarget(b, a);
        }
        return new DoorRandomizerResult(
            result,
            [.. changes.OrderBy(x => x.Room, StringComparer.Ordinal).ThenBy(x => x.DoorId)],
            segments);

        void SetTarget(DoorSlot from, DoorSlot to)
        {
            var door = result.GetRoom(from.Room.Key)!.Doors.Single(x => x.Id == from.DoorId && x.Target == from.Door.Target);
            door.Target = to.Room.Key;
            var newRoomId = RoomIds.GetIndex(to.Room.GameId);
            if (newRoomId == from.Script.TargetRoomId && to.Entry == from.Script.TargetEntry)
                return;
            changes.Add(new DoorChange(
                from.Room.Key,
                from.DoorId,
                from.Door.Target,
                to.Room.Key,
                from.Script.TargetRoomId,
                from.Script.TargetEntry,
                newRoomId,
                to.Entry,
                from.Script.Offsets));
        }
    }

    /// <summary>
    /// Doors that join rooms within a segment: everything except no-return and blocked doors.
    /// </summary>
    private static bool IsSegmentEdge(MapDoor door) => door.Kind is not (DoorKinds.NoReturn or DoorKinds.Blocked);

    /// <summary>
    /// Splits the map into segments: rooms joined by doors other than no-return and blocked doors.
    /// A segment's start is the begin room, the target of a no-return door or the first room of a
    /// split side.
    /// </summary>
    public static ImmutableArray<DoorSegment> GetSegments(Map map)
    {
        var adjacent = map.Rooms.Keys.ToDictionary(x => x, _ => new List<string>());
        foreach (var room in map.Rooms.Values)
        {
            foreach (var door in room.Doors)
            {
                if (!IsSegmentEdge(door) || !adjacent.ContainsKey(door.Target))
                    continue;
                adjacent[room.Key].Add(door.Target);
                adjacent[door.Target].Add(room.Key);
            }
        }

        var starts = new List<string>();
        if (map.BeginRoom is MapRoom begin)
            starts.Add(begin.Key);
        foreach (var room in map.Rooms.Values)
        {
            foreach (var door in room.Doors.Where(x => x.Kind == DoorKinds.NoReturn))
                starts.Add(door.Target);
        }
        foreach (var split in map.Splits.Values)
            starts.AddRange(split.Sides.Values.Select(x => x.Begin));

        var visited = new HashSet<string>();
        var result = ImmutableArray.CreateBuilder<DoorSegment>();
        foreach (var first in starts.Concat(map.Rooms.Keys))
        {
            if (visited.Contains(first))
                continue;
            var rooms = new List<string>();
            var queue = new Queue<string>([first]);
            while (queue.TryDequeue(out var key))
            {
                if (!visited.Add(key))
                    continue;
                rooms.Add(key);
                foreach (var next in adjacent[key])
                    queue.Enqueue(next);
            }
            var start = starts.Contains(first) ? first : null;
            result.Add(new DoorSegment(result.Count + 1, start, [.. rooms.Order(StringComparer.Ordinal)]));
        }
        return result.ToImmutable();
    }

    /// <summary>
    /// Whether a typewriter can be reached from <paramref name="start"/> through doors without any
    /// requirement (no key, flag or partner), without crossing a no-return door.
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
            // Plain doors listed only on the other side.
            foreach (var other in map.Rooms.Values)
            {
                if (other.Doors.Any(x => x.Target == key && x.Kind == null && x.Requires.Length == 0))
                    queue.Enqueue(other.Key);
            }
        }
        return false;
    }

    private static void Shuffle<T>(List<T> list, Rng rng)
    {
        for (var i = list.Count - 1; i > 0; i--)
        {
            var j = rng.Next(0, i + 1);
            (list[i], list[j]) = (list[j], list[i]);
        }
    }
}
