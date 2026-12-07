namespace IntelOrca.Biohazard.BioRand.RE0.Mapping;

/// <summary>
/// Checks a map for schema errors and for split boundaries that would let one
/// character's items leak to the other while they are apart.
/// </summary>
public static class MapValidator
{
    public const int MaxSplits = 11;

    public static void Validate(Map map)
    {
        var errors = GetErrors(map);
        if (errors.Count != 0)
            throw new MapException("Invalid map:\n" + string.Join("\n", errors.Select(x => $"  {x}")));
    }

    public static List<string> GetErrors(Map map)
    {
        var errors = new List<string>();
        if (map.Rooms.Count == 0)
            return errors;

        ValidateItems(map, errors);
        ValidateCharacters(map, errors);
        ValidateSplits(map, errors);

        var beginCount = map.Rooms.Values.Count(x => x.HasTag(MapTags.Begin));
        if (beginCount != 1)
            errors.Add($"Expected exactly one room tagged '{MapTags.Begin}', found {beginCount}.");
        var endCount = map.Rooms.Values.Count(x => x.HasTag(MapTags.End));
        if (endCount != 1)
            errors.Add($"Expected exactly one room tagged '{MapTags.End}', found {endCount}.");

        var definedFlags = map.Rooms.Values
            .SelectMany(x => x.Flags)
            .Select(x => x.Name)
            .Where(x => x != null)
            .ToHashSet();

        foreach (var room in map.Rooms.Values)
        {
            if (room.Character != null && !Characters.IsKnown(room.Character))
                errors.Add($"{room.Key}: unknown character '{room.Character}'.");
            if (room.Split != null)
            {
                if (!map.Splits.TryGetValue(room.Split, out var split))
                    errors.Add($"{room.Key}: unknown split '{room.Split}'.");
                else if (room.Character == null || !split.Sides.ContainsKey(room.Character))
                    errors.Add($"{room.Key}: a split room needs the character of one of the split's sides.");
            }

            var locationIds = new HashSet<int>();
            foreach (var item in room.Items)
            {
                if (!locationIds.Add(item.Id))
                    errors.Add($"{room.Key}: duplicate item location id {item.Id}.");
                if ((item.Group & ~0xFF) != 0)
                    errors.Add($"{room.Key}/{item.Id}: group bits above bit 7 are reserved.");
                if (item.Item is int vanilla && map.GetItem(vanilla) == null)
                    errors.Add($"{room.Key}/{item.Id}: unknown vanilla item {vanilla}.");
                if (item.Fixed && item.Item == null)
                    errors.Add($"{room.Key}/{item.Id}: a fixed location needs a vanilla item.");
                if (item.AllowedKeys != null)
                {
                    if (item.Fixed || item.Optional)
                        errors.Add($"{room.Key}/{item.Id}: allowed keys on a fixed or optional location have no effect.");
                    foreach (var key in item.AllowedKeys)
                    {
                        if (map.GetItem(key) is not { IsKey: true })
                            errors.Add($"{room.Key}/{item.Id}: allowed key {key} is not a key item.");
                    }
                }
            }
            foreach (var flag in room.Flags)
            {
                if (string.IsNullOrEmpty(flag.Name))
                    errors.Add($"{room.Key}: flag without a name.");
            }

            foreach (var edge in room.AllEdges)
                ValidateRequirements(map, room, edge, definedFlags, errors);

            foreach (var door in room.Doors)
                ValidateDoor(map, room, door, errors);
        }

        ValidateSplitKeys(map, errors);
        ValidateFixedKeys(map, errors);
        return errors;
    }

    /// <summary>
    /// Fixed keys use group bits above the split side bits, two bits per key.
    /// </summary>
    private static void ValidateFixedKeys(Map map, List<string> errors)
    {
        var count = GetFixedKeys(map).Count;
        if (count != 0 && GetFixedKeyBitCount(count) > 32 - GetFixedKeyBitBase(map))
        {
            errors.Add($"Too many fixed keys ({count}) for {map.Splits.Count} splits.");
            return;
        }
        var lists = GetAllowedKeyLists(map).Count;
        if (lists > 32 - GetAllowedKeyBitBase(map))
            errors.Add($"Too many different allowed key lists ({lists}) for the group bits left.");
    }

    /// <summary>
    /// Gets the key items that are fixed at their vanilla location. Fixed locations that are also
    /// optional are not routed, so their items do not count.
    /// </summary>
    public static SortedSet<int> GetFixedKeys(Map map) =>
        [.. map.AllItemLocations
            .Where(x => x.Location.Fixed && !x.Location.Optional && x.Location.Item is int id && map.GetItem(id) is { IsKey: true })
            .Select(x => x.Location.Item!.Value)];

    /// <summary>
    /// Gets the distinct <see cref="MapItemLocation.AllowedKeys"/> lists of routed locations,
    /// sorted, in a stable order. Each list gets one group bit after the fixed key bits.
    /// </summary>
    public static List<int[]> GetAllowedKeyLists(Map map) =>
        [.. map.AllItemLocations
            .Select(x => x.Location)
            .Where(x => x.AllowedKeys != null && !x.Fixed && !x.Optional)
            .Select(x => x.AllowedKeys!.Distinct().Order().ToArray())
            .DistinctBy(x => string.Join(",", x))
            .OrderBy(x => string.Join(",", x), StringComparer.Ordinal)];

    /// <summary>
    /// First group bit after the fixed key bits, used for allowed key lists.
    /// </summary>
    internal static int GetAllowedKeyBitBase(Map map)
    {
        var fixedKeys = GetFixedKeys(map).Count;
        return GetFixedKeyBitBase(map) + (fixedKeys == 0 ? 0 : GetFixedKeyBitCount(fixedKeys));
    }

    /// <summary>
    /// First group bit after the split side bits. It marks keys and locations that are not fixed.
    /// </summary>
    internal static int GetFixedKeyBitBase(Map map) => 8 + (2 * map.Splits.Count);

    /// <summary>
    /// Number of bits (after the "not fixed" bit) needed to give each fixed key its own pair of bits.
    /// </summary>
    internal static int GetFixedKeyBitCount(int fixedKeys)
    {
        var bits = 2;
        while (bits * (bits - 1) / 2 < fixedKeys)
            bits++;
        return bits + 1;
    }

    /// <summary>
    /// A key needed on one side of a split must be found on that side (see the key group
    /// bits in KeyGraph). No location is on two sides, so the same key item can not be
    /// needed on two sides, of the same split or of different splits.
    /// </summary>
    private static void ValidateSplitKeys(Map map, List<string> errors)
    {
        var usage = map.Rooms.Values
            .Select(r => (Side: map.GetSplitSide(r), Room: r))
            .Where(x => x.Side != null)
            .SelectMany(x => x.Room.AllEdges.SelectMany(e => e.Requires).Select(r => (x.Side!.Value, Requirement: r)))
            .Where(x => MapRequirement.TryParse(x.Requirement, out var r) && r.Kind == MapRequirementKind.Item)
            .Select(x => (x.Value, ItemId: MapRequirement.Parse(x.Requirement).ItemId))
            .Distinct()
            .GroupBy(x => x.ItemId);
        foreach (var g in usage)
        {
            var sides = g.Select(x => x.Value).ToArray();
            if (sides.Length < 2)
                continue;
            var item = map.GetItem(g.Key);
            if (item == null)
                continue;
            var sameSplit = sides.GroupBy(x => x.Split).FirstOrDefault(x => x.Count() > 1);
            if (sameSplit != null)
                errors.Add($"Split '{sameSplit.Key}': {item.Name} ({g.Key}) is needed by both characters while they are apart.");
            else
                errors.Add($"{item.Name} ({g.Key}) is needed on more than one split side ({string.Join(", ", sides)}); use a separate key item for each.");
        }
    }

    private static void ValidateItems(Map map, List<string> errors)
    {
        foreach (var (id, item) in map.Items)
        {
            if (string.IsNullOrEmpty(item.Kind))
                errors.Add($"Item {id}: missing kind.");
            else if (item.IsKey && GetKeyKindName(item.Kind) is not ("reusable" or "reusuable" or "consumable" or "removable"))
                errors.Add($"Item {id}: unknown key kind '{item.Kind}'.");
            if ((item.Group & ~0xFF) != 0)
                errors.Add($"Item {id}: group bits above bit 7 are reserved.");
            if (item.Ammo != null)
            {
                foreach (var ammo in item.Ammo)
                {
                    if (map.GetItem(ammo) == null)
                        errors.Add($"Item {id}: unknown ammo item {ammo}.");
                }
            }
        }
    }

    private static void ValidateCharacters(Map map, List<string> errors)
    {
        foreach (var (name, character) in map.Characters)
        {
            if (!Characters.IsKnown(name))
                errors.Add($"Unknown character '{name}'.");
            if (character.Join == null || map.GetRoom(character.Join) == null)
                errors.Add($"Character '{name}': join room '{character.Join}' not found.");
            foreach (var entry in character.Inventory)
            {
                if (map.GetItem(entry.Item) == null)
                    errors.Add($"Character '{name}': unknown inventory item {entry.Item}.");
            }
        }
    }

    private static void ValidateSplits(Map map, List<string> errors)
    {
        if (map.Splits.Count > MaxSplits)
            errors.Add($"At most {MaxSplits} splits are supported.");

        foreach (var (name, split) in map.Splits)
        {
            var from = map.GetRoom(split.From);
            if (from == null)
                errors.Add($"Split '{name}': room '{split.From}' not found.");
            else if (from.Split != null)
                errors.Add($"Split '{name}': the split must start from a room where both characters are together.");

            if (split.Sides.Count != 2 || !Characters.All.All(split.Sides.ContainsKey))
            {
                errors.Add($"Split '{name}': needs exactly one side for each of {string.Join(", ", Characters.All)}.");
                continue;
            }

            foreach (var (character, side) in split.Sides)
            {
                foreach (var key in new[] { side.Begin, side.End })
                {
                    var room = map.GetRoom(key);
                    if (room == null)
                        errors.Add($"Split '{name}': room '{key}' not found.");
                    else if (room.Split != name || room.Character != character)
                        errors.Add($"Split '{name}': room '{key}' must be in split '{name}' for {character}.");
                }
            }
            foreach (var r in split.Requires)
            {
                if (!MapRequirement.TryParse(r, out _))
                    errors.Add($"Split '{name}': invalid requirement '{r}'.");
            }
        }
    }

    private static void ValidateRequirements(Map map, MapRoom room, MapEdge edge, HashSet<string?> definedFlags, List<string> errors)
    {
        var where = $"{room.Key}{(edge.Name != null ? $" [{edge.Name}]" : "")}";
        foreach (var r in edge.Requires)
        {
            if (!MapRequirement.TryParse(r, out var req))
            {
                errors.Add($"{where}: invalid requirement '{r}'.");
                continue;
            }

            switch (req.Kind)
            {
                case MapRequirementKind.Item:
                    if (!int.TryParse(req.Value, out var itemId) || map.GetItem(itemId) is not { IsKey: true })
                        errors.Add($"{where}: {req} is not a key item.");
                    break;
                case MapRequirementKind.Flag:
                    if (!definedFlags.Contains(req.Value))
                        errors.Add($"{where}: {req} is never set.");
                    break;
                case MapRequirementKind.Room:
                    if (map.GetRoom(req.Value) == null)
                        errors.Add($"{where}: {req} not found.");
                    break;
                case MapRequirementKind.Character:
                    if (!map.Characters.ContainsKey(req.Value))
                        errors.Add($"{where}: {req} has no join room.");
                    else if (room.Character != null && room.Character != req.Value)
                        errors.Add($"{where}: {req} in a room only {room.Character} can be in.");
                    break;
                case MapRequirementKind.Together:
                    if (!map.Splits.ContainsKey(req.Value))
                        errors.Add($"{where}: {req} refers to an unknown split.");
                    break;
            }
        }
    }

    private static void ValidateDoor(Map map, MapRoom room, MapDoor door, List<string> errors)
    {
        if (!DoorKinds.IsKnown(door.Kind))
            errors.Add($"{room.Key}: unknown door kind '{door.Kind}'.");

        var target = map.GetRoom(door.Target);
        if (target == null)
        {
            errors.Add($"{room.Key}: door target '{door.Target}' not found.");
            return;
        }
        if (door.Kind is DoorKinds.Blocked or DoorKinds.Locked)
            return;

        // Any door crossing the boundary of a split side must wait for the rejoin,
        // otherwise one character could carry items to the other while they are apart.
        var source = map.GetSplitSide(room);
        var dest = map.GetSplitSide(target);
        if (source == dest)
            return;

        foreach (var side in new[] { source, dest })
        {
            if (side is not SplitSide s)
                continue;
            var together = new MapRequirement(MapRequirementKind.Together, s.Split).ToString();
            if (!door.Requires.Contains(together))
                errors.Add($"{room.Key} -> {target.Key}: door crosses split side {s} and must require {together}.");
        }
    }

    internal static string GetKeyKindName(string kind) => kind.Split('/').ElementAtOrDefault(1) ?? "";
}
