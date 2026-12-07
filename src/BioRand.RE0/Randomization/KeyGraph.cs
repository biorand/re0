using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.Routing;

namespace IntelOrca.Biohazard.BioRand.RE0.Randomization;

/// <summary>
/// Converts a <see cref="Map"/> into a BioRand.Common routing graph.
/// </summary>
/// <remarks>
/// Characters and splits are expressed with the generic solver only:
/// <list type="bullet">
/// <item><c>character(x)</c> is a node, reached from the room the character joins in.</item>
/// <item>A split is a no-return edge from its <c>from</c> room into a virtual hub node, which
/// connects to the first room of each side.</item>
/// <item><c>together(split)</c> is a node, reached from one side's end room and requiring the
/// other side's end room.</item>
/// <item>Each split side has a key group bit. A key required on an edge inside a side gets that
/// side's bit, and only that side's item locations carry it, so a key needed by one character
/// during a split is always found by that character during the split.</item>
/// </list>
/// </remarks>
internal sealed class KeyGraph
{
    public const int SideBitBase = 8;

    public Map Map { get; }
    public Graph Graph { get; }
    public IReadOnlyDictionary<Node, (MapRoom Room, MapItemLocation Location)> ItemNodes { get; }
    public IReadOnlyDictionary<Key, int> KeyToItemId { get; }

    private KeyGraph(
        Map map,
        Graph graph,
        IReadOnlyDictionary<Node, (MapRoom, MapItemLocation)> itemNodes,
        IReadOnlyDictionary<Key, int> keyToItemId)
    {
        Map = map;
        Graph = graph;
        ItemNodes = itemNodes;
        KeyToItemId = keyToItemId;
    }

    public static int GetSideBit(SplitSide side) =>
        1 << (SideBitBase + (side.SplitIndex * 2) + Characters.GetIndex(side.Character));

    /// <summary>
    /// Gets the group bits a location has because of the split side its room is in.
    /// </summary>
    public static int GetLocationSideBits(Map map, MapRoom room) =>
        map.GetSplitSide(room) is SplitSide side ? GetSideBit(side) : 0;

    /// <summary>
    /// Gets, for each key item, the bits of all split sides in which it is required.
    /// </summary>
    public static Dictionary<int, int> GetKeySideBits(Map map)
    {
        var result = new Dictionary<int, int>();
        foreach (var room in map.Rooms.Values)
        {
            if (map.GetSplitSide(room) is not SplitSide side)
                continue;

            var bit = GetSideBit(side);
            foreach (var edge in room.AllEdges)
            {
                foreach (var r in edge.Requirements)
                {
                    if (r.Kind != MapRequirementKind.Item)
                        continue;
                    result[r.ItemId] = result.GetValueOrDefault(r.ItemId) | bit;
                }
            }
        }
        return result;
    }

    public static KeyGraph Build(Map map)
    {
        MapValidator.Validate(map);
        var beginRoom = map.BeginRoom ?? throw new MapException("Map has no begin room.");

        var builder = new GraphBuilder();
        var startNode = builder.Room("START");
        var roomNodes = new Dictionary<string, Node>();
        var flagNodes = new Dictionary<string, Node>();
        var itemIdToKey = new Dictionary<int, Key>();
        var keyToItemId = new Dictionary<Key, int>();
        var itemNodes = new Dictionary<Node, (MapRoom, MapItemLocation)>();

        var keySideBits = GetKeySideBits(map);
        var fixedBits = GetFixedKeyBits(map);
        var notFixedBit = fixedBits.Count == 0 ? 0 : 1 << MapValidator.GetFixedKeyBitBase(map);
        var allowedKeyBits = GetAllowedKeyBits(map);
        var mayBeAbsent = map.Characters.Keys.ToDictionary(x => x, x => GetRoomsReachableWithout(map, x));
        foreach (var (itemId, definition) in map.Items.OrderBy(x => x.Key))
        {
            if (!definition.IsKey)
                continue;

            var group = definition.Group | keySideBits.GetValueOrDefault(itemId) | fixedBits.GetValueOrDefault(itemId, notFixedBit)
                | allowedKeyBits.GetKeyBits(itemId);
            var key = builder.Key(definition.Name, group, GetKeyKind(definition.Kind));
            itemIdToKey[itemId] = key;
            keyToItemId[key] = itemId;
        }

        foreach (var room in map.Rooms.Values)
            roomNodes[room.Key] = builder.Room(room.Label);
        builder.Door(startNode, roomNodes[beginRoom.Key]);

        // Flag-like nodes (characters, together, map flags) are reached with BlockedDoor so
        // they can not be walked back out of. A two-way edge would connect every room that
        // sets the same flag, letting the route finder skip the doors between them.
        foreach (var (name, character) in map.Characters)
            builder.BlockedDoor(roomNodes[character.Join!], GetOrCreateFlag(CharacterFlag(name)));

        foreach (var (name, split) in map.Splits)
        {
            // A split needs both characters, so it also requires any character that may not have joined yet.
            var hub = builder.Room($"split({name})");
            var splitRequires = split.Requires
                .Select(MapRequirement.Parse)
                .Concat(map.Characters.Keys.Select(x => new MapRequirement(MapRequirementKind.Character, x)))
                .Distinct();
            builder.NoReturn(roomNodes[split.From], hub, GetRequirements(splitRequires, split.From));
            foreach (var side in split.Sides.Values)
                builder.Door(hub, roomNodes[side.Begin]);

            var ends = split.Sides.Values.Select(x => roomNodes[x.End]).ToArray();
            builder.BlockedDoor(ends[0], GetOrCreateFlag(TogetherFlag(name)), new Requirement(ends[1]));
        }

        foreach (var room in map.Rooms.Values)
        {
            var source = roomNodes[room.Key];
            foreach (var door in room.Doors)
            {
                if (door.Kind is DoorKinds.Blocked or DoorKinds.Locked)
                    continue;

                var target = roomNodes[door.Target];
                var requirements = GetRequirements(door.Requirements, room.Key);

                // Requirements on an unblock door are only satisfied from this side,
                // so the plain door listed on the other side must not repeat them.
                var opposite = map.GetRoom(door.Target)!.Doors.FirstOrDefault(x => x.Target == room.Key);
                if (opposite?.Kind == DoorKinds.Unblock && door.Kind != DoorKinds.Unblock)
                    requirements = [];

                _ = door.Kind switch
                {
                    DoorKinds.OneWay => builder.OneWay(source, target, requirements),
                    DoorKinds.NoReturn => builder.NoReturn(source, target, requirements),
                    DoorKinds.Unblock or DoorKinds.Unlock => builder.BlockedDoor(source, target, requirements),
                    _ => builder.Door(source, target, requirements),
                };
            }

            var sideBits = GetLocationSideBits(map, room);
            foreach (var location in room.Items)
            {
                if (location.Optional)
                    continue;

                // A fixed location only takes its own vanilla key; other fixed locations are not routed.
                int locationBits;
                if (location.Fixed)
                {
                    if (location.Item is not int vanilla || !fixedBits.TryGetValue(vanilla, out locationBits))
                        continue;
                    locationBits |= location.Group;
                }
                else
                {
                    locationBits = location.Group | notFixedBit;
                }
                locationBits |= allowedKeyBits.GetLocationBits(location);

                var label = $"{location.GetLocationId(room)}{(location.Name != null ? $" ({location.Name})" : "")}";
                var node = builder.Item(label, locationBits | sideBits, source, GetRequirements(location.Requirements, room.Key));
                itemNodes[node] = (room, location);
            }

            foreach (var flag in room.Flags)
                builder.BlockedDoor(source, GetOrCreateFlag(flag.Name!), GetRequirements(flag.Requirements, room.Key));
        }

        return new KeyGraph(map, builder.ToGraph(), itemNodes, keyToItemId);

        Requirement[] GetRequirements(IEnumerable<MapRequirement> requirements, string roomKey)
        {
            return requirements
                // The route finder forgets visited nodes after a no-return edge, so a character
                // flag is only kept where the character may not have joined yet.
                .Where(r => r.Kind != MapRequirementKind.Character || mayBeAbsent[r.Value].Contains(roomKey))
                .Select(r => r.Kind switch
                {
                    MapRequirementKind.Item => new Requirement(itemIdToKey[r.ItemId]),
                    MapRequirementKind.Flag => new Requirement(GetOrCreateFlag(r.Value)),
                    MapRequirementKind.Room => new Requirement(roomNodes[r.Value]),
                    MapRequirementKind.Character => new Requirement(GetOrCreateFlag(CharacterFlag(r.Value))),
                    MapRequirementKind.Together => new Requirement(GetOrCreateFlag(TogetherFlag(r.Value))),
                    _ => throw new NotSupportedException(r.ToString()),
                })
                .ToArray();
        }

        Node GetOrCreateFlag(string name)
        {
            if (!flagNodes.TryGetValue(name, out var node))
            {
                node = builder.Room(name);
                flagNodes[name] = node;
            }
            return node;
        }
    }

    /// <summary>
    /// Gets the rooms that can be reached from the begin room without the given character:
    /// without entering the room they join in, using an edge that requires them, or splitting up.
    /// Requirements are otherwise ignored. Everywhere else the character is guaranteed to be present.
    /// </summary>
    internal static HashSet<string> GetRoomsReachableWithout(Map map, string character)
    {
        var join = map.Characters.TryGetValue(character, out var c) ? c.Join : null;
        var characterRequirement = new MapRequirement(MapRequirementKind.Character, character).ToString();

        // Plain, unblock and unlock doors can be walked back through; one-way doors can not.
        var adjacent = map.Rooms.Keys.ToDictionary(x => x, _ => new List<string>());
        foreach (var room in map.Rooms.Values)
        {
            foreach (var door in room.Doors)
            {
                if (door.Kind is DoorKinds.Blocked or DoorKinds.Locked || door.Requires.Contains(characterRequirement))
                    continue;
                adjacent[room.Key].Add(door.Target);
                if (door.Kind is null or DoorKinds.Unblock or DoorKinds.Unlock)
                    adjacent[door.Target].Add(room.Key);
            }
        }

        var result = new HashSet<string>();
        var queue = new Queue<string>();
        if (map.BeginRoom is MapRoom begin && begin.Key != join)
            queue.Enqueue(begin.Key);
        while (queue.TryDequeue(out var key))
        {
            if (key == join || !result.Add(key))
                continue;
            foreach (var next in adjacent[key])
                queue.Enqueue(next);
        }
        return result;
    }

    /// <summary>
    /// Gets a unique pair of group bits for each fixed key. A fixed key only fits a location with
    /// both of its bits, and only its own fixed locations have them. Every other key and location
    /// has the "not fixed" bit, which fixed locations lack, so no other key is placed there.
    /// </summary>
    internal static Dictionary<int, int> GetFixedKeyBits(Map map)
    {
        var fixedKeys = MapValidator.GetFixedKeys(map);
        var result = new Dictionary<int, int>();
        if (fixedKeys.Count == 0)
            return result;

        var first = MapValidator.GetFixedKeyBitBase(map) + 1;
        var bits = MapValidator.GetFixedKeyBitCount(fixedKeys.Count) - 1;
        var pairs = new List<int>();
        for (var a = 0; a < bits && pairs.Count < fixedKeys.Count; a++)
        {
            for (var b = a + 1; b < bits && pairs.Count < fixedKeys.Count; b++)
                pairs.Add((1 << (first + a)) | (1 << (first + b)));
        }
        foreach (var (itemId, bitPair) in fixedKeys.Zip(pairs))
            result[itemId] = bitPair;
        return result;
    }

    /// <summary>
    /// Gets one group bit for each allowed key list. Every key that is not in a list has that
    /// list's bit, and every location except the ones with that list has it too. So a location
    /// with a list only takes the keys in it, and other locations are not affected.
    /// </summary>
    internal static AllowedKeyBits GetAllowedKeyBits(Map map)
    {
        var lists = MapValidator.GetAllowedKeyLists(map);
        var first = MapValidator.GetAllowedKeyBitBase(map);
        return new AllowedKeyBits(lists.Select((x, i) => (Keys: x.ToHashSet(), Bit: 1 << (first + i))).ToArray());
    }

    internal sealed class AllowedKeyBits((HashSet<int> Keys, int Bit)[] lists)
    {
        public int GetKeyBits(int itemId) =>
            lists.Where(x => !x.Keys.Contains(itemId)).Aggregate(0, (bits, x) => bits | x.Bit);

        public int GetLocationBits(MapItemLocation location)
        {
            var own = location.AllowedKeys?.ToHashSet();
            return lists.Where(x => own == null || !x.Keys.SetEquals(own)).Aggregate(0, (bits, x) => bits | x.Bit);
        }
    }

    private static string CharacterFlag(string name) => $"character({name})";
    private static string TogetherFlag(string split) => $"together({split})";

    internal static KeyKind GetKeyKind(string kind) => MapValidator.GetKeyKindName(kind) switch
    {
        "reusable" or "reusuable" => KeyKind.Reusuable,
        "consumable" => KeyKind.Consumable,
        "removable" => KeyKind.Removable,
        _ => throw new MapException($"Unknown key kind '{kind}'."),
    };
}
