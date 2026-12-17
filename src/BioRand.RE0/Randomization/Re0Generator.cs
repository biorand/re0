using System.Collections.Immutable;
using System.Globalization;
using System.Text;
using IntelOrca.Biohazard.BioRand.RE0.Doors;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;

namespace IntelOrca.Biohazard.BioRand.RE0.Randomization;

public sealed class Re0Generation(
    Map map,
    KeyRandomizerResult keys,
    ImmutableArray<ItemPlacement> items,
    ImmutableArray<EnemyEdit> enemies,
    string spoilerLog,
    DoorRandomizerResult? doors = null,
    EnemyHealthResult? health = null,
    EnemyCountResult? enemyCount = null,
    ImmutableArray<EnemyEdit>? typeEdits = null)
{
    /// <summary>
    /// The map the keys were placed on: the input map, or a copy with the new door targets when
    /// doors are randomized.
    /// </summary>
    public Map Map => map;

    /// <summary>
    /// The door randomizer's result, or null when doors are not randomized.
    /// </summary>
    public DoorRandomizerResult? DoorResult => doors;

    /// <summary>
    /// Doors whose target changed (empty when doors are not randomized).
    /// </summary>
    public ImmutableArray<DoorChange> Doors => doors?.Changes ?? [];

    public KeyRandomizerResult Keys => keys;

    /// <summary>
    /// In-place changes to the enemy records of <c>arrange\loctbl0100</c> (Normal; Easy and Hard
    /// have the same records at the same indices). Records that Enemy Count removes are left out.
    /// </summary>
    public ImmutableArray<EnemyEdit> Enemies => enemies;

    /// <summary>
    /// <see cref="Enemies"/> plus the type edits of the records Enemy Count removes. Removals only
    /// apply to the Normal table, so any other table still needs those edits.
    /// </summary>
    public ImmutableArray<EnemyEdit> TypeEdits => typeEdits ?? enemies;

    /// <summary>
    /// Non-key placements.
    /// </summary>
    public ImmutableArray<ItemPlacement> Items => items;

    /// <summary>
    /// All placements (keys and items) by location.
    /// </summary>
    public ImmutableArray<ItemPlacement> Placements { get; } =
        [.. keys.Placements.Concat(items).OrderBy(x => x.Location, StringComparer.Ordinal)];

    /// <summary>
    /// Custom <c>Enemy_Life_tbl</c> HP rolls, or null when both custom health switches are off.
    /// </summary>
    public EnemyHealthResult? Health => health;

    /// <summary>
    /// Enemy records Enemy Count removes from and adds to the Normal table; empty when it is off.
    /// </summary>
    public EnemyCountResult EnemyCount => enemyCount ?? EnemyCountResult.Empty;

    public string SpoilerLog => spoilerLog;
}

/// <summary>
/// The randomizer pipeline: doors (when enabled), then keys, then items, then enemies. Writing
/// placements and enemy edits into game files is a later stage.
/// </summary>
public static class Re0Generator
{
    /// <summary>
    /// Door layouts tried before giving up, when the key randomizer can not route one.
    /// </summary>
    public const int MaxDoorLayouts = 20;

    /// <param name="excludedRooms">Rooms (codes) Enemy Count leaves alone, e.g. rooms whose enemies a test removes.</param>
    public static Re0Generation Generate(
        Map map,
        RandomizerConfiguration config,
        int seed,
        EnemyTable? enemyTable = null,
        EnemySpawnTable? spawnTable = null,
        IReadOnlyCollection<string>? excludedRooms = null)
    {
        DoorRandomizerResult? doors = null;
        KeyRandomizerResult keys;
        var vanillaMap = map;
        var doorOptions = DoorRandomizerOptions.FromConfiguration(config);
        var itemOptions = ItemRandomizerOptions.FromConfiguration(config);
        if (doorOptions.Enabled)
        {
            if (!itemOptions.RandomizeKeys)
                throw new RandomizerUserException("Randomize doors needs Randomize keys: the keys are placed for the new map.");
            (doors, keys) = RandomizeDoorsAndKeys(map, doorOptions, seed);
            map = doors.Map;
        }
        else if (itemOptions.RandomizeKeys)
        {
            keys = new KeyRandomizer().Randomize(map, CreateRng(seed, "key"));
        }
        else
        {
            keys = KeyRandomizer.Vanilla(map);
        }
        var items = new ItemRandomizer().Randomize(map, config, CreateRng(seed, "item"), keys.Placements);
        enemyTable ??= EnemyTable.LoadEmbedded();
        var typeEdits = new EnemyRandomizer().Randomize(enemyTable, map, config, CreateRng(seed, "enemy"));
        // The enemy-count stage is drawn only when the switch is on, so other seeds are unchanged.
        var enemyCount = EnemyCountOptions.FromConfiguration(config).Enabled
            ? new EnemyCountRandomizer().Randomize(enemyTable, spawnTable ?? EnemySpawnTable.LoadEmbedded(), typeEdits, map, config, CreateRng(seed, "enemy-count"))
            : EnemyCountResult.Empty;
        if (excludedRooms is { Count: > 0 })
        {
            var excluded = excludedRooms.ToHashSet(StringComparer.OrdinalIgnoreCase);
            enemyCount = new EnemyCountResult(
                [.. enemyCount.Removed.Where(x => !excluded.Contains(x.Room))],
                [.. enemyCount.Added.Where(x => !excluded.Contains(x.Room))]);
        }
        var enemies = enemyCount.WithoutRemoved(typeEdits);
        var health = new EnemyHealthRandomizer().Randomize(config, CreateRng(seed, "health-enemy"), CreateRng(seed, "health-boss"));
        var log = CreateSpoilerLog(map, vanillaMap, seed, keys, items, enemies, enemyCount, doors, health);
        return new Re0Generation(map, keys, items, enemies, log, doors, health, enemyCount, typeEdits);
    }

    /// <summary>
    /// Builds a door layout, then places the keys on its map. A layout the key randomizer can not
    /// route is replaced by the next one.
    /// </summary>
    internal static (DoorRandomizerResult Doors, KeyRandomizerResult Keys) RandomizeDoorsAndKeys(Map map, DoorRandomizerOptions options, int seed)
    {
        var doorRng = CreateRng(seed, "door");
        var randomizer = new DoorRandomizer();
        Exception? lastError = null;
        for (var i = 0; i < MaxDoorLayouts; i++)
        {
            var doors = randomizer.Randomize(map, options, doorRng);
            try
            {
                var keys = new KeyRandomizer().Randomize(doors.Map, CreateRng(seed, "key"));
                return (doors, keys);
            }
            catch (Exception ex) when (ex is RandomizerUserException or MapException)
            {
                lastError = ex;
            }
        }
        throw new RandomizerUserException($"Door randomizer: no door layout could be routed. {lastError?.Message}");
    }

    /// <summary>
    /// Creates an RNG for a randomizer stage, so that stages do not affect each other.
    /// Uses a stable hash (FNV-1a) rather than <see cref="string.GetHashCode()"/>,
    /// which differs per process.
    /// </summary>
    public static Rng CreateRng(int seed, string stage)
    {
        var hash = 2166136261u;
        foreach (var b in Encoding.UTF8.GetBytes(stage))
        {
            hash ^= b;
            hash *= 16777619;
        }
        return new Rng(seed ^ (int)hash);
    }

    private static string CreateSpoilerLog(
        Map map,
        Map vanillaMap,
        int seed,
        KeyRandomizerResult keys,
        ImmutableArray<ItemPlacement> items,
        ImmutableArray<EnemyEdit> enemies,
        EnemyCountResult enemyCount,
        DoorRandomizerResult? doors,
        EnemyHealthResult? health)
    {
        var logger = new RandomizerLogger();
        logger.LogLine($"BioRand RE0, seed {seed}");

        // Only with door randomization on, so the log is unchanged otherwise.
        if (doors != null)
        {
            logger.LogHeader("Doors");
            logger.LogLine($"Start: {GetRoomLabel(vanillaMap, doors.Start.Room)}, entry {doors.Start.Entry}");
            if (doors.Start.Solo)
                logger.LogLine($"Mode: Solo (Rebecca alone; Billy joins at {GetRoomLabel(vanillaMap, doors.Start.PartnerJoin!.Value.Room)}, entry {doors.Start.PartnerJoin.Value.Entry})");
            logger.LogLine($"Rooms: {string.Join(", ", doors.Rooms)}");
            foreach (var room in doors.Changes.GroupBy(x => x.Room))
            {
                logger.Push(GetRoomLabel(vanillaMap, room.Key));
                foreach (var change in room)
                    logger.LogLine(DescribeDoor(vanillaMap, change));
                logger.Pop();
            }
        }

        logger.LogHeader("Key Items (route order)");
        if (keys.RouteOrder.IsEmpty)
            logger.LogLine(keys.Placements.IsEmpty ? "(none)" : "(not randomized)");
        foreach (var placement in keys.RouteOrder)
            logger.LogLine(Describe(map, placement));

        logger.LogHeader("Items");
        foreach (var room in map.Rooms.Values)
        {
            var roomItems = items
                .Concat(keys.Placements)
                .Where(x => x.Room == room.Key)
                .OrderBy(x => x.LocationId)
                .ToArray();
            if (roomItems.Length == 0)
                continue;

            logger.Push(room.Label + GetSideSuffix(map, room));
            foreach (var placement in roomItems)
                logger.LogLine($"{placement.LocationId}: {GetItemName(map, placement)}");
            logger.Pop();
        }

        logger.LogHeader("Enemies");
        if (enemies.IsEmpty)
            logger.LogLine("(none)");
        foreach (var room in enemies.GroupBy(x => x.Room))
        {
            logger.Push(GetRoomLabel(map, room.Key));
            foreach (var edit in room)
                logger.LogLine(DescribeEnemy(edit));
            logger.Pop();
        }

        // Only with Enemy Count on, so the log is unchanged otherwise.
        if (!enemyCount.IsEmpty)
        {
            logger.LogHeader("Enemy Count");
            var rooms = enemyCount.Removed.Select(x => x.Room)
                .Concat(enemyCount.Added.Select(x => x.Room))
                .Distinct()
                .OrderBy(RoomIds.GetIndex);
            foreach (var room in rooms)
            {
                logger.Push(GetRoomLabel(map, room));
                foreach (var removal in enemyCount.Removed.Where(x => x.Room == room))
                    logger.LogLine($"{removal.EntryIndex}: {EnemyTypes.GetName(removal.Type)} removed");
                foreach (var addition in enemyCount.Added.Where(x => x.Room == room))
                    logger.LogLine(DescribeAddition(addition));
                logger.Pop();
            }
        }

        // Only with custom enemy or boss HP on, so the log is unchanged otherwise.
        if (health is { IsEmpty: false })
        {
            logger.LogHeader("Health");
            LogHealthSection(logger, "Enemies", health.Entries.Where(x => !x.IsBoss));
            LogHealthSection(logger, "Bosses", health.Entries.Where(x => x.IsBoss));
        }
        return logger.Output;
    }

    private static void LogHealthSection(RandomizerLogger logger, string title, IEnumerable<EnemyHealthEntry> entries)
    {
        var list = entries.ToArray();
        if (list.Length == 0)
            return;

        logger.Push(title);
        foreach (var entry in list)
            logger.LogLine(DescribeHealth(entry));
        logger.Pop();
    }

    private static string DescribeHealth(EnemyHealthEntry entry)
    {
        var range = $"{entry.ConfiguredMin}-{entry.ConfiguredMax}";
        if (entry.IsBoss)
            return string.Create(CultureInfo.InvariantCulture, $"{entry.Target.Name}: {entry.SingleRolled} HP (range {range})");

        var rolled = entry.MinRolled == entry.MaxRolled
            ? $"{entry.MinRolled}"
            : string.Create(CultureInfo.InvariantCulture, $"{entry.MinRolled}-{entry.MaxRolled} (avg {entry.MeanRolled:0.0})");
        return $"{entry.Target.Name}: {rolled} HP (range {range})";
    }

    private static string GetRoomLabel(Map map, string gameId)
    {
        var room = map.GetRoom(gameId) ?? map.Rooms.Values.FirstOrDefault(x => x.GameId == gameId);
        return room?.Name is string name ? $"{gameId} ({name})" : gameId;
    }

    /// <summary>
    /// E.g. "door 2 (was sh04 (1F East Corridor)) -> sh13 (2F Trophy Room), entry 0".
    /// </summary>
    internal static string DescribeDoor(Map map, DoorChange change) => change.NewTarget is string target
        ? $"door {change.DoorId} (was {GetRoomLabel(map, change.OldTarget)}) -> {GetRoomLabel(map, target)}, entry {change.NewTargetEntry}"
        : $"door {change.DoorId} (was {GetRoomLabel(map, change.OldTarget)}) -> sealed";

    internal static string DescribeAddition(EnemyAddition addition)
    {
        var p = addition.Position;
        var result = string.Create(CultureInfo.InvariantCulture, $"{addition.EntryIndex}: {EnemyTypes.GetName(addition.Type)} added at ({p.X:0}, {p.Y:0}, {p.Z:0})");
        if (addition.Param != 0)
            result += $" (HP tier {addition.Param})";
        return result;
    }

    private static string DescribeEnemy(EnemyEdit edit)
    {
        var result = $"{edit.EntryIndex}: {EnemyTypes.GetName(edit.OldType)} -> {EnemyTypes.GetName(edit.NewType)}";
        if (edit.NewParam != edit.OldParam)
            result += $" (HP tier {edit.OldParam} -> {edit.NewParam})";
        return result;
    }

    private static string Describe(Map map, ItemPlacement placement)
    {
        var room = map.GetRoom(placement.Room)!;
        return $"{GetItemName(map, placement)} at {room.Label}/{placement.LocationId}{GetSideSuffix(map, room)}";
    }

    private static string GetSideSuffix(Map map, MapRoom room)
    {
        if (map.GetSplitSide(room) is SplitSide side)
            return $" [{side.Character} only, split {side.Split}]";
        if (room.Character != null)
            return $" [{room.Character} only]";
        return "";
    }

    private static string GetItemName(Map map, ItemPlacement placement)
    {
        if (placement.IsEmpty)
            return "(empty)";
        var name = map.GetItem(placement.ItemId)?.Name ?? $"item {placement.ItemId}";
        return placement.Count > 1 ? $"{name} x{placement.Count}" : name;
    }
}
