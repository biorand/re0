using System.Collections.Immutable;
using IntelOrca.Biohazard.BioRand.Extensions;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.Mt.Arrange;

namespace IntelOrca.Biohazard.BioRand.RE0.Randomization;

/// <summary>
/// How much HP the randomized zombies get (<c>param</c>, the HP tier).
/// </summary>
public enum EnemyDifficulty
{
    /// <summary>Keep each record's tier.</summary>
    Vanilla,

    /// <summary>The two weaker tiers.</summary>
    Easy,

    /// <summary>Any tier.</summary>
    Medium,

    /// <summary>The two stronger tiers.</summary>
    Hard,
}

public sealed class EnemyRandomizerOptions
{
    public const string RoomsKey = "enemies/rooms";
    public const string DifficultyKey = "enemies/difficulty";
    public const string DistributionKeyPrefix = "enemies/distribution/";

    public static readonly string[] DifficultyOptions = [.. Enum.GetNames<EnemyDifficulty>()];

    /// <summary>
    /// Fraction of the rooms with enemies that are randomized.
    /// </summary>
    public double RoomFraction { get; init; } = 1;

    public EnemyDifficulty Difficulty { get; init; }

    /// <summary>
    /// Relative number of rooms given each family. Zombie is one of the families, so a room given
    /// zombies only swaps between zombie models. With every weight 0, rooms only get variant swaps
    /// within their own family.
    /// </summary>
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

/// <summary>
/// Changes the types of the vanilla enemy records in place, room by room. Based on BioRand classic's
/// <c>EnemyRandomizer</c>: a share of the rooms (<c>enemies/rooms</c>) is randomized, save and safe
/// rooms are left alone, and each room gets one family, chosen by
/// <c>enemies/distribution/{family}</c> from the families that fit the room. Records that can not
/// change family, and rooms that fit no weighted family, only swap between variants of their own
/// family (zombie models).
/// </summary>
/// <remarks>
/// Unlike classic, records can not be added or removed (that would shift save slots), so the number
/// of enemies per room stays vanilla. Rules, from <see cref="ArrangeEnemyInfo"/> and the Enemy IDs
/// and Enemy Spawn Format wiki pages:
/// <list type="bullet">
/// <item>Boss rooms stay vanilla. Bosses, Edward, Mimicry Marcus, Leeches, Crows, Giant Spiders,
/// Small Bats and Lurkers keep their type.</item>
/// <item>Types coupled to a room script (<c>EnemyDeathTypeAll</c> opcode/trigger or <c>ObjPosSetOff</c>) stay, and no record becomes one.</item>
/// <item>Zombies swap between zombie models, keeping <c>state</c> (shared AI and motions).</item>
/// <item>Cross-family swaps only touch floor records of zombies, Cerberus,
/// Plague Crawlers, Hunters and Eliminators, reset <c>state</c> to the target default and keep
/// <c>param</c> within the campaign tiers the new family uses. Wide families stay out of narrow rooms
/// and rooms where any replaceable record lacks <see cref="EnemyTypes.WideClearance"/> in
/// <c>&lt;room&gt;a.sbc</c>, Lurkers out of dry ones, and pooled families stay within their 20-slot pool cap.
/// A room that keeps a Lurker gets no second one, and a room whose kept records spawn together with
/// replaceable records of their sound family keeps that family (one enemy sound bank at a time; in practice <c>tr07</c>).</item>
/// <item>The flags (spawn, AI activation, display) and the position never change, so room scripts
/// still trigger the same records.</item>
/// </list>
/// </remarks>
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

        // Only rooms in the map: with door randomization the seed's map leaves some rooms out.
        var mapRooms = map.Rooms.Values.Select(x => x.GameId).ToHashSet();
        var rooms = table.Rooms
            .Where(x => mapRooms.Contains(x.Key))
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

    /// <summary>
    /// Gives each room one family, in the proportions of the distribution weights (as in classic),
    /// handling the rooms with the fewest choices first.
    /// </summary>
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
        // Only zombies have campaign HP tiers; Eliminator tiers 1-3 are 300-480 HP Leech Hunter tiers.
        if (target.SeFamily != ArrangeEnemySeFamily.Zombie)
            return 0;

        if (difficulty != EnemyDifficulty.Vanilla)
            return NextTier(EnemyTypes.ZombieHpTiers, difficulty, rng);

        return currentParam < targetInfo.HpTierCount ? currentParam : (ushort)0;
    }

    private static ushort NextTier(ImmutableArray<ushort> tiers, EnemyDifficulty difficulty, Rng rng)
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

        // The Lurker AI moves to the room's water basin whatever the record's position, so a second
        // Lurker lands on the kept one and both get pushed out of the basin (seen in game, #60).
        if (family.WaterOnly && kept.Any(r => family.Types.Contains(r.Type)))
            return false;

        // A kept record that spawns with replaceable records (same spawn flag) and shares their sound
        // bank family must keep that family. Otherwise the room needs two enemy sound banks at once,
        // and the game holds one: in tr07 the Eliminator bank loaded and Edward's zombie bank was
        // requested again every second without loading (seen in game, #60).
        foreach (var k in kept)
        {
            if (EnemyTypes.GetPlaceableFamily(k.Type) is not { } keptFamily || keptFamily == family)
                continue;
            if (records.Any(r => EnemyTypes.CanReplace(r) && r.EnemyFlag == k.EnemyFlag && EnemyTypes.GetPlaceableFamily(r.Type) == keptFamily))
                return false;
        }

        // Wide families (Hunter, Plague Crawler) get trapped in tight furniture gaps or behind
        // wall edges where zombies fit (seen in game on pl05/0 in the billiard table, #82).
        // Checking every replaceable record at the room level keeps each room on one SE bank (#81).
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

        /// <summary>
        /// Families this room can be given.
        /// </summary>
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
