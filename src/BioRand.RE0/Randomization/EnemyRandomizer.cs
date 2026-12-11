using System.Collections.Immutable;
using IntelOrca.Biohazard.BioRand.Extensions;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.Mt.Arrange;

namespace IntelOrca.Biohazard.BioRand.RE0.Randomization;

public enum EnemyDifficulty
{
    Vanilla,

    Easy,

    Medium,

    Hard,
}

public sealed class EnemyRandomizerOptions
{
    public const string RoomsKey = "enemies/rooms";
    public const string DifficultyKey = "enemies/difficulty";
    public const string DistributionKeyPrefix = "enemies/distribution/";

    public static readonly string[] DifficultyOptions = [.. Enum.GetNames<EnemyDifficulty>()];

    public double RoomFraction { get; init; } = 1;

    public EnemyDifficulty Difficulty { get; init; }

    public ImmutableDictionary<string, double> Weights { get; init; } =
        EnemyTypes.PlaceableFamilies.ToImmutableDictionary(x => x.Key, x => x.DefaultWeight);

    public double GetWeight(EnemyFamily family) => Weights.TryGetValue(family.Key, out var w) ? Math.Max(0, w) : 0;

    public static EnemyRandomizerOptions FromConfiguration(RandomizerConfiguration config)
    {
        var difficultyName = config.GetValueOrDefault(DifficultyKey, nameof(EnemyDifficulty.Vanilla));
        return new EnemyRandomizerOptions
        {
            RoomFraction = Math.Clamp(config.GetValueOrDefault(RoomsKey, 1.0), 0, 1),
            Difficulty = Enum.TryParse<EnemyDifficulty>(difficultyName, ignoreCase: true, out var d) ? d : EnemyDifficulty.Vanilla,
            Weights = EnemyTypes.PlaceableFamilies.ToImmutableDictionary(
                x => x.Key,
                x => config.GetValueOrDefault(DistributionKeyPrefix + x.Key, x.DefaultWeight)),
        };
    }
}

public sealed class EnemyRandomizer
{
    public ImmutableArray<EnemyEdit> Randomize(EnemyTable table, Map map, RandomizerConfiguration config, Rng rng) =>
        Randomize(table, map, EnemyRandomizerOptions.FromConfiguration(config), rng);

    public ImmutableArray<EnemyEdit> Randomize(EnemyTable table, Map map, EnemyRandomizerOptions options, Rng rng)
    {
        var excludedRooms = map.Rooms.Values
            .Where(x => x.HasTag(MapTags.Save) || x.HasTag(MapTags.Safe))
            .Select(x => x.GameId)
            .ToHashSet();

        var rooms = table.Rooms
            .Where(x => !excludedRooms.Contains(x.Key))
            .Where(x => !x.Any(r => EnemyTypes.IsBoss(r.Type)))
            .Select(x => new RoomState(x.Key, [.. x], options))
            .Where(x => x.CanChange)
            .ToList();

        var count = (int)Math.Round(options.RoomFraction * rooms.Count);
        var selected = rooms
            .Shuffle(rng)
            .Take(count)
            .OrderBy(x => RoomIds.GetIndex(x.Room))
            .ToList();

        AssignFamilies(selected, options, rng);

        var edits = new List<EnemyEdit>();
        foreach (var room in selected)
        {
            foreach (var record in room.Records)
            {
                if (EnemyTypes.IsFixed(record))
                    continue;

                var edit = RandomizeRecord(room, record, options, rng);
                if (edit.NewType != edit.OldType || edit.NewState != edit.OldState || edit.NewParam != edit.OldParam)
                    edits.Add(edit);
            }
        }
        return [.. edits];
    }

    private static void AssignFamilies(List<RoomState> rooms, EnemyRandomizerOptions options, Rng rng)
    {
        var candidates = rooms.Where(x => x.Supported.Length != 0).ToList();
        var totalWeight = EnemyTypes.PlaceableFamilies.Sum(options.GetWeight);
        if (candidates.Count == 0 || totalWeight <= 0)
            return;

        var quota = EnemyTypes.PlaceableFamilies.ToDictionary(
            x => x,
            x => (int)Math.Ceiling(candidates.Count * options.GetWeight(x) / totalWeight));

        foreach (var room in candidates.OrderBy(x => x.Supported.Length).ThenBy(x => RoomIds.GetIndex(x.Room)))
        {
            var family = room.Supported
                .Where(x => quota[x] > 0)
                .Shuffle(rng)
                .FirstOrDefault()
                ?? NextWeighted(room.Supported, options, rng);
            quota[family]--;
            room.Family = family;
        }
    }

    private static EnemyFamily NextWeighted(ImmutableArray<EnemyFamily> families, EnemyRandomizerOptions options, Rng rng)
    {
        var total = families.Sum(options.GetWeight);
        var n = rng.NextDouble(0, total);
        foreach (var family in families)
        {
            n -= options.GetWeight(family);
            if (n <= 0)
                return family;
        }
        return families[^1];
    }

    private static EnemyEdit RandomizeRecord(RoomState room, EnemyRecord record, EnemyRandomizerOptions options, Rng rng)
    {
        var source = EnemyTypes.GetPlaceableFamily(record.Type)!;
        var target = room.Family is EnemyFamily f && EnemyTypes.CanReplace(record) ? f : source;

        var roomId = (ushort)record.RoomId;
        var types = target.Types.Where(x => !ArrangeEnemyInfo.HasScriptCheck(roomId, x)).ToArray();
        var newType = types.Length == 1 ? types[0] : rng.NextOf(types);

        var targetInfo = ArrangeEnemyInfo.Get(newType);
        var sameFamily = ArrangeEnemyInfo.SharesSeFamily(record.Type, newType);
        var newState = sameFamily ? record.State : targetInfo.DefaultState;
        var newParam = GetNewParam(target, targetInfo, record.Param, options.Difficulty, rng);

        return new EnemyEdit(record.Room, record.EntryIndex, record.Type, newType, record.State, newState, record.Param, newParam);
    }

    private static ushort GetNewParam(
        EnemyFamily target,
        ArrangeEnemyInfo targetInfo,
        ushort currentParam,
        EnemyDifficulty difficulty,
        Rng rng)
    {
        if (target.SeFamily != ArrangeEnemySeFamily.Zombie)
            return 0;

        if (difficulty != EnemyDifficulty.Vanilla)
            return NextTier(EnemyTypes.ZombieHpTiers, difficulty, rng);

        return currentParam < targetInfo.HpTierCount ? currentParam : (ushort)0;
    }

    internal static ushort NextTier(ImmutableArray<ushort> tiers, EnemyDifficulty difficulty, Rng rng)
    {
        var half = tiers.Length / 2;
        var (start, end) = difficulty switch
        {
            EnemyDifficulty.Easy => (0, half),
            EnemyDifficulty.Hard => (half, tiers.Length),
            _ => (0, tiers.Length),
        };
        return tiers[rng.Next(start, end)];
    }

    private static bool CanHostRoom(
        string room,
        ImmutableArray<EnemyRecord> records,
        int replaceableCount,
        EnemyFamily family)
    {
        var kept = records.Where(r => !EnemyTypes.CanReplace(r)).ToArray();

        if (family.WaterOnly && kept.Any(r => family.Types.Contains(r.Type)))
            return false;

        foreach (var k in kept)
        {
            if (EnemyTypes.GetPlaceableFamily(k.Type) is not { } keptFamily || keptFamily == family)
                continue;
            if (records.Any(r => EnemyTypes.CanReplace(r) && r.EnemyFlag == k.EnemyFlag && EnemyTypes.GetPlaceableFamily(r.Type) == keptFamily))
                return false;
        }

        if (family.Wide && records.Any(r => EnemyTypes.CanReplace(r) && !EnemyTypes.HasWideClearance(r)))
            return false;

        var keptInPool = family.Pool == ArrangeEnemyPool.None
            ? 0
            : kept.Count(r => ArrangeEnemyInfo.Find(r.Type)?.Pool == family.Pool);
        return EnemyTypes.CanHost(room, family, replaceableCount + keptInPool);
    }

    private sealed class RoomState
    {
        public string Room { get; }
        public ImmutableArray<EnemyRecord> Records { get; }

        public ImmutableArray<EnemyFamily> Supported { get; }

        public EnemyFamily? Family { get; set; }

        public bool CanChange { get; }

        public RoomState(string room, ImmutableArray<EnemyRecord> records, EnemyRandomizerOptions options)
        {
            Room = room;
            Records = records;

            var swappable = records.Where(x => !EnemyTypes.IsFixed(x)).ToArray();
            var replaceableCount = swappable.Count(EnemyTypes.CanReplace);
            Supported = replaceableCount != 0
                ? [.. EnemyTypes.PlaceableFamilies.Where(x => options.GetWeight(x) > 0 && CanHostRoom(room, records, replaceableCount, x))]
                : [];
            CanChange = Supported.Length != 0 || swappable.Any(x => EnemyTypes.GetPlaceableFamily(x.Type)!.Types.Length > 1);
        }
    }
}
