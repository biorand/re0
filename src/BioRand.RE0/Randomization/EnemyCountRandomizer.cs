using System.Collections.Immutable;
using System.Numerics;
using IntelOrca.Biohazard.BioRand.Extensions;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.Mt.Arrange;

namespace IntelOrca.Biohazard.BioRand.RE0.Randomization;

public sealed class EnemyCountOptions
{
    public const string EnabledKey = "enemies/count/enabled";
    public const string MinKey = "enemies/count/min";
    public const string MaxKey = "enemies/count/max";
    public const string EmptyRoomsPercentKey = "enemies/count/empty-rooms-percent";

    public const int MaxPerRoom = 16;
    public const int MaxAddedPerRoom = 16;
    public const int MaxPooledPerRoom = 20;
    public const int MaxUnitsPerRoom = 53;
    public const int MaxTableRecords = 880;

    public const int DefaultMin = 0;
    public const int DefaultMax = 6;
    public const int DefaultEmptyRoomsPercent = 25;

    public bool Enabled { get; init; }
    public int Min { get; init; } = DefaultMin;
    public int Max { get; init; } = DefaultMax;
    /// <summary>
    /// Share (0 to 1) of the vanilla empty rooms that are given enemies, from
    /// <see cref="EmptyRoomsPercentKey"/> (0 to 100).
    /// </summary>
    public double EmptyRooms { get; init; } = DefaultEmptyRoomsPercent / 100.0;

    public static EnemyCountOptions FromConfiguration(RandomizerConfiguration config)
    {
        var min = (int)Math.Clamp(Math.Round(config.GetValueOrDefault(MinKey, (double)DefaultMin)), 0, MaxPerRoom);
        var max = (int)Math.Clamp(Math.Round(config.GetValueOrDefault(MaxKey, (double)DefaultMax)), 0, MaxPerRoom);
        return new EnemyCountOptions
        {
            Enabled = config.GetValueOrDefault(EnabledKey, false),
            Min = Math.Min(min, max),
            Max = Math.Max(min, max),
            EmptyRooms = Math.Clamp(Math.Round(config.GetValueOrDefault(EmptyRoomsPercentKey, (double)DefaultEmptyRoomsPercent)), 0, 100) / 100.0,
        };
    }
}

public sealed record EnemyRemoval(string Room, int EntryIndex, byte Type, byte State, ushort Param)
{
    public int RoomId => RoomIds.GetIndex(Room);

    public override string ToString() => $"{Room}/{EntryIndex}: {EnemyTypes.GetName(Type)} removed";
}

public sealed record EnemyAddition(string Room, int EntryIndex, byte Type, byte State, ushort Param, Vector3 Position, float RotationY)
{
    public int RoomId => RoomIds.GetIndex(Room);

    public ArrangeBuilderEntry CreateEntry() =>
        ArrangeBuilderEntry.CreateEnemy(Type, Position, new Vector3(0, RotationY, 0), enemyState: State, enemyParam: Param);

    public override string ToString() => $"{Room}/{EntryIndex}: {EnemyTypes.GetName(Type)} added";
}

public sealed class EnemyCountResult(ImmutableArray<EnemyRemoval> removed, ImmutableArray<EnemyAddition> added)
{
    public static EnemyCountResult Empty { get; } = new([], []);

    public ImmutableArray<EnemyRemoval> Removed => removed;
    public ImmutableArray<EnemyAddition> Added => added;
    public bool IsEmpty => removed.IsEmpty && added.IsEmpty;

    public ImmutableArray<EnemyEdit> WithoutRemoved(ImmutableArray<EnemyEdit> edits)
    {
        if (removed.IsEmpty)
            return edits;
        var gone = removed.Select(x => (x.Room, x.EntryIndex)).ToHashSet();
        return [.. edits.Where(x => !gone.Contains((x.Room, x.EntryIndex)))];
    }
}

public sealed class EnemyCountRandomizer
{
    public const int MaxNewTypesPerRoom = 2;

    public static readonly ImmutableHashSet<string> SlotDeathRooms = ["tr02", "tr07", "tr0b", "tr10", "tr16", "tr1b", "tr1f"];

    public EnemyCountResult Randomize(
        EnemyTable table,
        EnemySpawnTable spawns,
        ImmutableArray<EnemyEdit> typeEdits,
        Map map,
        RandomizerConfiguration config,
        Rng rng) =>
        Randomize(table, spawns, typeEdits, map, EnemyCountOptions.FromConfiguration(config), EnemyRandomizerOptions.FromConfiguration(config), rng);

    public EnemyCountResult Randomize(
        EnemyTable table,
        EnemySpawnTable spawns,
        ImmutableArray<EnemyEdit> typeEdits,
        Map map,
        EnemyCountOptions options,
        EnemyRandomizerOptions enemyOptions,
        Rng rng)
    {
        if (!options.Enabled)
            return EnemyCountResult.Empty;

        var mapRooms = map.Rooms.Values.ToLookup(x => x.GameId);
        var current = ApplyTypeEdits(table, typeEdits);
        var rooms = current.Keys
            .Concat(spawns.Rooms.Keys)
            .Distinct()
            .Where(room => IsEligible(room, mapRooms, current))
            .OrderBy(RoomIds.GetIndex)
            .Shuffle(rng)
            .ToList();

        var removed = new List<EnemyRemoval>();
        var added = new List<EnemyAddition>();
        var addBudget = Math.Max(0, EnemyCountOptions.MaxTableRecords - spawns.TableRecords);
        foreach (var room in rooms)
        {
            var records = current.TryGetValue(room, out var r) ? r : [];
            if (records.Length == 0 && rng.NextDouble(0, 1) >= options.EmptyRooms)
                continue;

            var target = rng.Next(options.Min, options.Max + 1);
            if (target < records.Length)
            {
                removed.AddRange(records
                    .Where(IsRemovable)
                    .Shuffle(rng)
                    .Take(records.Length - target)
                    .OrderBy(x => x.EntryIndex)
                    .Select(x => ToRemoval(table, x)));
            }
            else if (target > records.Length && CanAddTo(room) && spawns.GetRoom(room) is { } spawnRoom)
            {
                var additions = Add(spawnRoom, records, target - records.Length, addBudget, enemyOptions, rng);
                addBudget -= additions.Count;
                added.AddRange(additions);
            }
        }

        return new EnemyCountResult(
            [.. removed.OrderBy(x => x.RoomId).ThenBy(x => x.EntryIndex)],
            [.. added.OrderBy(x => x.RoomId).ThenBy(x => x.EntryIndex)]);
    }

    public static bool IsRemovable(EnemyRecord record) =>
        !EnemyTypes.IsFixed(record) &&
        record.EnemyFlag == 0 &&
        record.ActFlag == 0 &&
        record.DisplayFlag == 0;

    public static bool CanAddTo(string room) =>
        !SlotDeathRooms.Contains(room) &&
        !ArrangeEnemyInfo.HasScriptCheck((ushort)RoomIds.GetIndex(room));

    public static EnemyFamily? GetRoomFamily(ImmutableArray<EnemyRecord> records, out bool mixed)
    {
        var families = records
            .Select(x => ArrangeEnemyInfo.Find(x.Type)?.SeFamily ?? ArrangeEnemySeFamily.None)
            .Distinct()
            .ToArray();
        mixed = families.Length > 1;
        return families.Length == 1 ? EnemyTypes.GetPlaceableFamily(records[0].Type) : null;
    }

    public static int GetAddLimit(EnemySpawnRoom spawnRoom, ImmutableArray<EnemyRecord> records, EnemyFamily family, int wanted, int budget)
    {
        var limit = Math.Min(wanted, EnemyCountOptions.MaxAddedPerRoom);
        limit = Math.Min(limit, budget);
        limit = Math.Min(limit, EnemyCountOptions.MaxUnitsPerRoom - spawnRoom.Records - spawnRoom.FixedRecords);
        limit = Math.Min(limit, spawnRoom.Points.Count(x => FitsPoint(family, x)));
        if (family.Pool != ArrangeEnemyPool.None)
        {
            var pooled = records.Count(x => ArrangeEnemyInfo.Find(x.Type)?.Pool == family.Pool);
            limit = Math.Min(limit, EnemyCountOptions.MaxPooledPerRoom - pooled);
        }
        return Math.Max(0, limit);
    }

    public static bool FitsPoint(EnemyFamily family, EnemySpawnPoint point) =>
        point.Clearance >= EnemySpawnRules.MinClearance &&
        (!family.Wide || point.Clearance >= EnemyTypes.WideClearance);

    private static List<EnemyAddition> Add(
        EnemySpawnRoom spawnRoom,
        ImmutableArray<EnemyRecord> records,
        int wanted,
        int budget,
        EnemyRandomizerOptions options,
        Rng rng)
    {
        var room = spawnRoom.Room;
        EnemyFamily family;
        if (records.Length == 0)
        {
            var families = EnemyTypes.PlaceableFamilies
                .Where(x => !x.WaterOnly && options.GetWeight(x) > 0 && EnemyTypes.CanHost(room, x))
                .Where(x => GetAddLimit(spawnRoom, records, x, wanted, budget) > 0)
                .ToArray();
            if (families.Length == 0)
                return [];
            family = NextWeighted(families, options, rng);
        }
        else
        {
            if (GetRoomFamily(records, out _) is not { WaterOnly: false } roomFamily || !EnemyTypes.CanHost(room, roomFamily))
                return [];
            family = roomFamily;
        }

        var count = GetAddLimit(spawnRoom, records, family, wanted, budget);
        if (count == 0)
            return [];

        // No script check to avoid: CanAddTo already skips every room that has one.
        var allowed = family.Types.ToArray();
        var roomTypes = records.Select(x => x.Type).Where(allowed.Contains).Distinct().ToArray();
        var types = roomTypes.Length != 0 ? roomTypes : [.. allowed.Shuffle(rng).Take(MaxNewTypesPerRoom)];
        if (types.Length == 0)
            return [];

        var zombieParams = records
            .Where(x => ArrangeEnemyInfo.Find(x.Type)?.SeFamily == ArrangeEnemySeFamily.Zombie)
            .Select(x => x.Param)
            .ToArray();
        var points = spawnRoom.Points
            .Where(x => FitsPoint(family, x))
            .Shuffle(rng)
            .Take(count)
            .ToArray();

        var result = new List<EnemyAddition>();
        for (var i = 0; i < points.Length; i++)
        {
            var type = types.Length == 1 ? types[0] : rng.NextOf(types);
            var info = ArrangeEnemyInfo.Get(type);
            var param = GetParam(family, info, zombieParams, options.Difficulty, rng);
            var rotation = MathF.Round((float)rng.NextDouble(-Math.PI, Math.PI), 2);
            result.Add(new EnemyAddition(room, spawnRoom.Records + i, type, info.DefaultState, param, points[i].Position, rotation));
        }
        return result;
    }

    private static ushort GetParam(EnemyFamily family, ArrangeEnemyInfo info, ushort[] zombieParams, EnemyDifficulty difficulty, Rng rng)
    {
        if (family.SeFamily != ArrangeEnemySeFamily.Zombie)
            return 0;
        if (difficulty != EnemyDifficulty.Vanilla)
            return EnemyRandomizer.NextTier(EnemyTypes.ZombieHpTiers, difficulty, rng);
        var param = zombieParams.Length == 0 ? (ushort)0 : rng.NextOf(zombieParams);
        return param < info.HpTierCount ? param : (ushort)0;
    }

    private static EnemyFamily NextWeighted(EnemyFamily[] families, EnemyRandomizerOptions options, Rng rng)
    {
        var n = rng.NextDouble(0, families.Sum(options.GetWeight));
        foreach (var family in families)
        {
            n -= options.GetWeight(family);
            if (n <= 0)
                return family;
        }
        return families[^1];
    }

    private static EnemyRemoval ToRemoval(EnemyTable table, EnemyRecord current)
    {
        var vanilla = table.Records.First(x => x.Room == current.Room && x.EntryIndex == current.EntryIndex);
        return new EnemyRemoval(vanilla.Room, vanilla.EntryIndex, vanilla.Type, vanilla.State, vanilla.Param);
    }

    private static bool IsEligible(string room, ILookup<string, MapRoom> mapRooms, Dictionary<string, ImmutableArray<EnemyRecord>> current)
    {
        if (!mapRooms.Contains(room))
            return false;
        if (mapRooms[room].Any(x => x.HasTag(MapTags.Save) || x.HasTag(MapTags.Safe) || x.HasTag(MapTags.Box)))
            return false;
        if (SlotDeathRooms.Contains(room))
            return false;
        return !current.TryGetValue(room, out var records) || !records.Any(x => EnemyTypes.IsBoss(x.Type));
    }

    private static Dictionary<string, ImmutableArray<EnemyRecord>> ApplyTypeEdits(EnemyTable table, ImmutableArray<EnemyEdit> edits)
    {
        var byRecord = edits.ToDictionary(x => (x.Room, x.EntryIndex));
        return table.Rooms.ToDictionary(
            x => x.Key,
            x => x.Select(r => byRecord.TryGetValue((r.Room, r.EntryIndex), out var e)
                ? r with { Type = e.NewType, State = e.NewState, Param = e.NewParam }
                : r).ToImmutableArray());
    }
}
