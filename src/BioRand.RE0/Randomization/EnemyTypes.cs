using System.Collections.Immutable;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.Mt.Arrange;

namespace IntelOrca.Biohazard.BioRand.RE0.Randomization;

/// <summary>
/// Config-level enemy family descriptor backed by <see cref="ArrangeEnemyInfo"/> metadata.
/// </summary>
public sealed class EnemyFamily
{
    public EnemyFamily(string key, string name, ArrangeEnemySeFamily seFamily, double defaultWeight)
    {
        var entries = ArrangeEnemyInfo.Randomizable
            .Where(x => x.SeFamily == seFamily && (x.Traits & ArrangeEnemyTraits.ScriptedInVanillaRoom) == 0)
            .ToArray();
        if (entries.Length == 0)
            throw new ArgumentException($"No randomizable enemy types found for SE family {seFamily}.", nameof(seFamily));

        Key = key;
        Name = name;
        SeFamily = seFamily;
        Types = [.. entries.Select(x => x.EntityType)];
        Wide = entries.Any(x => (x.Traits & ArrangeEnemyTraits.WideFootprint) != 0);
        WaterOnly = entries.Any(x => (x.Traits & ArrangeEnemyTraits.WaterBound) != 0);
        Pool = entries[0].Pool;
        PoolCapacity = entries.Select(x => x.PoolCapacity).FirstOrDefault(x => x.HasValue);
        DefaultWeight = defaultWeight;
    }

    /// <summary>
    /// Config key part, as in <c>enemies/distribution/{key}</c>.
    /// </summary>
    public string Key { get; }

    public string Name { get; }

    public ArrangeEnemySeFamily SeFamily { get; }

    /// <summary>
    /// Placeable types of this family that the randomizer may emit.
    /// </summary>
    public ImmutableArray<byte> Types { get; }

    /// <summary>
    /// Too wide for narrow rooms (train cars and narrow corridors).
    /// </summary>
    public bool Wide { get; }

    /// <summary>
    /// Only in rooms with water basins.
    /// </summary>
    public bool WaterOnly { get; }

    public ArrangeEnemyPool Pool { get; }

    public int? PoolCapacity { get; }

    public double DefaultWeight { get; }

    public override string ToString() => Key;
}

/// <summary>
/// Randomizer-specific enemy pools and room-compatibility rules built on top of
/// <see cref="ArrangeEnemyInfo"/> and <see cref="ArrangeEntityType"/>.
/// </summary>
public static class EnemyTypes
{
    public static readonly EnemyFamily Zombie = new("zombie", "Zombie", ArrangeEnemySeFamily.Zombie, 1.0);
    public static readonly EnemyFamily Cerberus = new("cerberus", "Cerberus", ArrangeEnemySeFamily.Cerberus, 0.5);
    public static readonly EnemyFamily PlagueCrawler = new("plague-crawler", "Plague Crawler", ArrangeEnemySeFamily.PlagueCrawler, 0.3);
    public static readonly EnemyFamily Hunter = new("hunter", "Hunter", ArrangeEnemySeFamily.Hunter, 0.5);
    public static readonly EnemyFamily Eliminator = new("eliminator", "Eliminator", ArrangeEnemySeFamily.Eliminator, 0.5);
    public static readonly EnemyFamily Lurker = new("lurker", "Lurker", ArrangeEnemySeFamily.Lurker, 0.1);

    /// <summary>
    /// Families a room can be given, in config order.
    /// </summary>
    public static readonly ImmutableArray<EnemyFamily> PlaceableFamilies =
        [Zombie, Cerberus, PlagueCrawler, Hunter, Eliminator, Lurker];

    /// <summary>
    /// Zombie HP tiers (<c>param</c>) ordered weakest to strongest (mean HP: 25, 70, 99, 150).
    /// </summary>
    public static readonly ImmutableArray<ushort> ZombieHpTiers = [3, 1, 0, 2];

    /// <summary>
    /// Rooms too narrow for wide enemies: every train car (the aisles are narrower than the collision
    /// box), and rooms whose enemy collision box is under about 6 m on its short side.
    /// </summary>
    public static readonly ImmutableHashSet<string> NarrowRooms =
        ["sh0c", "sh16", "sh17", "dm03", "dm0b", "ch0c", "pl0e"];

    /// <summary>
    /// Treatment plant rooms with water basins, where the Lurker lives.
    /// </summary>
    public static readonly ImmutableHashSet<string> WaterRooms = ["pl0a", "pl0c", "pl0f", "pl16"];

    /// <summary>
    /// Records more than this far above or below the room origin are perched, on walls, or on a
    /// raised floor. They are only swapped within their family.
    /// </summary>
    public const float RaisedHeight = 50;

    /// <summary>
    /// Minimum horizontal containing-disk clearance (cm, measured from <c>&lt;room&gt;a.sbc</c>) for a
    /// spawn point to host wide families (Hunters, Plague Crawlers). Excludes tight spots like the
    /// <c>pl05</c> billiard-table pinch (<c>40 cm</c>, #82) while keeping all vanilla Hunters
    /// (<c>&gt;= 52.5 cm</c>) and Plague Crawlers (<c>&gt;= 104 cm</c>).
    /// </summary>
    public const float WideClearance = 50;

    private static readonly ImmutableDictionary<ArrangeEnemySeFamily, EnemyFamily> PlaceableBySeFamily =
        PlaceableFamilies.ToImmutableDictionary(x => x.SeFamily);

    public static EnemyFamily? GetPlaceableFamily(byte type) =>
        ArrangeEnemyInfo.Find(type) is { } info && PlaceableBySeFamily.TryGetValue(info.SeFamily, out var family)
            ? family
            : null;

    public static string GetName(byte type) =>
        ArrangeEnemyInfo.Find(type)?.Name ?? ArrangeEntityType.GetName(type) ?? $"Enemy 0x{type:X2}";

    public static bool IsBoss(byte type) => ArrangeEnemyInfo.Find(type)?.IsBoss == true;

    public static bool IsNarrow(string room) =>
        room.StartsWith("tr", StringComparison.Ordinal) || NarrowRooms.Contains(room);

    public static bool IsWater(string room) => WaterRooms.Contains(room);

    public static bool IsRaised(EnemyRecord record) => Math.Abs(record.Position.Y) > RaisedHeight;

    /// <summary>
    /// Whether a record has enough horizontal clearance in <c>&lt;room&gt;a.sbc</c> for wide enemies
    /// (Hunters, Plague Crawlers). Records without measured clearance are allowed.
    /// </summary>
    public static bool HasWideClearance(EnemyRecord record) =>
        record.Clearance is not float clearance || clearance >= WideClearance;

    /// <summary>
    /// The record must keep its type: bosses, Edward, special/non-standard creatures, and types
    /// coupled to a room script (<c>EnemyDeathTypeAll</c> opcode/trigger or <c>ObjPosSetOff</c>).
    /// </summary>
    public static bool IsFixed(EnemyRecord record)
    {
        var info = ArrangeEnemyInfo.Find(record.Type);
        if (info == null || !info.IsStandardRandomizable || (info.Traits & ArrangeEnemyTraits.ScriptedInVanillaRoom) != 0)
            return true;
        return ArrangeEnemyInfo.HasScriptCheck((ushort)record.RoomId, record.Type);
    }

    /// <summary>
    /// Whether a record may become another family: a swappable floor record of a standard family.
    /// </summary>
    public static bool CanReplace(EnemyRecord record) => !IsFixed(record) && !IsRaised(record);

    /// <summary>
    /// Whether <paramref name="family"/> fits <paramref name="room"/>: size, water, pool capacity, and
    /// room script checks (<c>EnemyDeathTypeAll</c> opcode/trigger and <c>ObjPosSetOff</c>).
    /// </summary>
    public static bool CanHost(string room, EnemyFamily family, int poolCount = 0)
    {
        if (family.Wide && IsNarrow(room))
            return false;
        if (family.WaterOnly && !IsWater(room))
            return false;
        if (family.PoolCapacity is int capacity && poolCount > capacity)
            return false;

        var roomId = (ushort)RoomIds.GetIndex(room);
        return !family.Types.Any(t => ArrangeEnemyInfo.HasScriptCheck(roomId, t));
    }
}
