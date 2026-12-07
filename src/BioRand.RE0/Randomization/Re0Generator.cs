using System.Collections.Immutable;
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
    DoorRandomizerResult? doors = null)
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
    /// have the same records at the same indices).
    /// </summary>
    public ImmutableArray<EnemyEdit> Enemies => enemies;

    /// <summary>
    /// Non-key placements.
    /// </summary>
    public ImmutableArray<ItemPlacement> Items => items;

    /// <summary>
    /// All placements (keys and items) by location.
    /// </summary>
    public ImmutableArray<ItemPlacement> Placements { get; } =
        [.. keys.Placements.Concat(items).OrderBy(x => x.Location, StringComparer.Ordinal)];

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

    public static Re0Generation Generate(Map map, RandomizerConfiguration config, int seed, EnemyTable? enemyTable = null)
    {
        DoorRandomizerResult? doors = null;
        KeyRandomizerResult keys;
        var vanillaMap = map;
        var doorOptions = DoorRandomizerOptions.FromConfiguration(config);
        if (doorOptions.Enabled)
        {
            (doors, keys) = RandomizeDoorsAndKeys(map, doorOptions, seed);
            map = doors.Map;
        }
        else
        {
            keys = new KeyRandomizer().Randomize(map, CreateRng(seed, "key"));
        }
        var items = new ItemRandomizer().Randomize(map, config, CreateRng(seed, "item"), keys.Placements);
        var enemies = new EnemyRandomizer().Randomize(enemyTable ?? EnemyTable.LoadEmbedded(), map, config, CreateRng(seed, "enemy"));
        var log = CreateSpoilerLog(map, vanillaMap, seed, keys, items, enemies, doors);
        return new Re0Generation(map, keys, items, enemies, log, doors);
    }

    /// <summary>
    /// Builds a door layout, then places the keys on its graph. A layout the route finder can not
    /// solve is replaced by the next one.
    /// </summary>
    internal static (DoorRandomizerResult Doors, KeyRandomizerResult Keys) RandomizeDoorsAndKeys(Map map, DoorRandomizerOptions options, int seed)
    {
        var doorRng = CreateRng(seed, "door");
        var randomizer = new DoorRandomizer();
        var nodes = randomizer.GetNodes(map, options.Mode);
        RandomizerUserException? lastError = null;
        for (var i = 0; i < MaxDoorLayouts; i++)
        {
            var doors = randomizer.Randomize(nodes, options, doorRng);
            try
            {
                var keys = new KeyRandomizer().Randomize(doors.Map, CreateRng(seed, "key"), strict: true);
                return (doors, keys);
            }
            catch (RandomizerUserException ex)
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

    private static string CreateSpoilerLog(Map map, Map vanillaMap, int seed, KeyRandomizerResult keys, ImmutableArray<ItemPlacement> items, ImmutableArray<EnemyEdit> enemies, DoorRandomizerResult? doors)
    {
        var logger = new RandomizerLogger();
        logger.LogLine($"BioRand RE0, seed {seed}");

        // Only with door randomization on, so the log is unchanged otherwise.
        if (doors != null)
        {
            logger.LogHeader("Rooms");
            foreach (var segment in doors.Segments.Where(x => x.IsRandomized))
                logger.LogLine($"Segment {segment.Number} (from {GetRoomLabel(vanillaMap, segment.StartRoom)}): {segment.Rooms.Length} rooms");
            logger.LogLine($"Left out: {(doors.ExcludedRooms.IsEmpty ? "(none)" : string.Join(", ", doors.ExcludedRooms))}");

            logger.LogHeader("Doors");
            if (doors.Changes.IsEmpty)
                logger.LogLine("(none)");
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
            logger.LogLine("(none)");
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
        return logger.Output;
    }

    private static string GetRoomLabel(Map map, string gameId)
    {
        var room = map.GetRoom(gameId) ?? map.Rooms.Values.FirstOrDefault(x => x.GameId == gameId);
        return room?.Name is string name ? $"{gameId} ({name})" : gameId;
    }

    /// <summary>
    /// E.g. "door 2 (was sh04 (1F East Corridor)) -> sh13 (2F Trophy Room), entry 0", or
    /// "door 1 (was sh05 (...)) -> sealed".
    /// </summary>
    internal static string DescribeDoor(Map map, DoorChange change) => change.NewTarget is string target
        ? $"door {change.DoorId} (was {GetRoomLabel(map, change.OldTarget)}) -> {GetRoomLabel(map, target)}, entry {change.NewTargetEntry}"
        : $"door {change.DoorId} (was {GetRoomLabel(map, change.OldTarget)}) -> sealed";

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
