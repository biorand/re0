using System.Collections.Immutable;
using System.Text;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;

namespace IntelOrca.Biohazard.BioRand.RE0.Randomization;

public sealed class Re0Generation(
    KeyRandomizerResult keys,
    ImmutableArray<ItemPlacement> items,
    string spoilerLog)
{
    public KeyRandomizerResult Keys => keys;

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
/// The randomizer pipeline: keys, then items. Writing placements into game
/// files is a later stage.
/// </summary>
public static class Re0Generator
{
    public static Re0Generation Generate(Map map, RandomizerConfiguration config, int seed)
    {
        var keys = new KeyRandomizer().Randomize(map, CreateRng(seed, "key"));
        var items = new ItemRandomizer().Randomize(map, config, CreateRng(seed, "item"), keys.Placements);
        var log = CreateSpoilerLog(map, seed, keys, items);
        return new Re0Generation(keys, items, log);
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

    private static string CreateSpoilerLog(Map map, int seed, KeyRandomizerResult keys, ImmutableArray<ItemPlacement> items)
    {
        var logger = new RandomizerLogger();
        logger.LogLine($"BioRand RE0, seed {seed}");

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
        return logger.Output;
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
