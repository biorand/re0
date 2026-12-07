using System.Collections.Immutable;

namespace IntelOrca.Biohazard.BioRand.RE0.Randomization;

/// <summary>
/// An enemy family: types that share AI, animations and SE bank. Swaps inside a family only change
/// the model; swaps across families also reset the family-specific <c>state</c> and <c>param</c>.
/// </summary>
public sealed class EnemyFamily
{
    /// <summary>
    /// Config key part, as in <c>enemies/distribution/{key}</c>.
    /// </summary>
    public required string Key { get; init; }

    public required string Name { get; init; }

    /// <summary>
    /// Types the randomizer may place. Empty for families it never places.
    /// </summary>
    public ImmutableArray<byte> Types { get; init; } = [];

    /// <summary>
    /// Every type of the family, including ones the randomizer never places.
    /// </summary>
    public ImmutableArray<byte> AllTypes { get; init; } = [];

    /// <summary>
    /// Records of this family may be turned into another family (when cross-family swaps are on).
    /// </summary>
    public bool Replaceable { get; init; }

    /// <summary>
    /// Can be chosen as the family for a room (when cross-family swaps are on).
    /// </summary>
    public bool Placeable { get; init; }

    /// <summary>
    /// Too wide for narrow rooms (train cars and narrow corridors).
    /// </summary>
    public bool Wide { get; init; }

    /// <summary>
    /// Only in rooms with water basins.
    /// </summary>
    public bool WaterOnly { get; init; }

    /// <summary>
    /// HP tiers (<c>param</c>) the Normal table uses for this family, weakest to strongest.
    /// <c>param</c> indexes <c>Enemy_Life_tbl</c> without a bounds check, so only these are written.
    /// </summary>
    public ImmutableArray<ushort> HpTiers { get; init; } = [0];

    public double DefaultWeight { get; init; }

    public override string ToString() => Key;
}

/// <summary>
/// Enemy types, families and the per-room rules from the Enemy IDs and Enemy Spawn Format wiki pages
/// (Jan 28 2025 build).
/// </summary>
public static class EnemyTypes
{
    public const byte EdwardDewey = 0x14;

    /// <summary>
    /// Zombie models. All share the <c>em10</c> AI, motions and SE bank and the same HP table. Leaves out
    /// Edward (<c>0x14</c>, scripted in <c>tr07</c>) and the unused <c>0x13</c>/<c>0x65</c>.
    /// </summary>
    public static readonly ImmutableArray<byte> Zombies =
        [0x10, 0x11, 0x12, 0x15, 0x16, 0x17, 0x19, 0x1A, 0x50, 0x51, 0x5A, 0x5B, 0x6A, 0x6B];

    public static readonly EnemyFamily Zombie = new()
    {
        Key = "zombie",
        Name = "Zombie",
        Types = Zombies,
        AllTypes = [.. Zombies, EdwardDewey],
        Replaceable = true,
        Placeable = true,
        // Mean HP of tiers 3, 1, 0, 2: 25, 70, 99, 150.
        HpTiers = [3, 1, 0, 2],
        DefaultWeight = 1.0,
    };

    public static readonly EnemyFamily Cerberus = new()
    {
        Key = "cerberus",
        Name = "Cerberus",
        Types = [0x2A],
        AllTypes = [0x2A],
        Replaceable = true,
        Placeable = true,
        DefaultWeight = 0.5,
    };

    public static readonly EnemyFamily PlagueCrawler = new()
    {
        Key = "plague-crawler",
        Name = "Plague Crawler",
        Types = [0x2C],
        AllTypes = [0x2C],
        Replaceable = true,
        Placeable = true,
        Wide = true,
        DefaultWeight = 0.3,
    };

    public static readonly EnemyFamily Hunter = new()
    {
        Key = "hunter",
        Name = "Hunter",
        Types = [0x2F],
        AllTypes = [0x2F],
        Replaceable = true,
        Placeable = true,
        Wide = true,
        DefaultWeight = 0.5,
    };

    public static readonly EnemyFamily Eliminator = new()
    {
        Key = "eliminator",
        Name = "Eliminator",
        Types = [0x39],
        AllTypes = [0x39],
        Replaceable = true,
        Placeable = true,
        // Tiers 1-3 (300-410 HP) exist but the campaign never uses them.
        DefaultWeight = 0.5,
    };

    /// <summary>
    /// Vanilla Lurkers stay (terrain-bound, special flags). New ones only go in water rooms.
    /// </summary>
    public static readonly EnemyFamily Lurker = new()
    {
        Key = "lurker",
        Name = "Lurker",
        Types = [0x30],
        AllTypes = [0x30],
        Placeable = true,
        Wide = true,
        WaterOnly = true,
        DefaultWeight = 0.1,
    };

    /// <summary>
    /// Perched at raised positions with perch poses; never swapped.
    /// </summary>
    public static readonly EnemyFamily Crow = new() { Key = "crow", Name = "Crow", AllTypes = [0x2B] };

    /// <summary>
    /// Wall and ceiling poses (<c>state</c> 0x10/0x20); never swapped.
    /// </summary>
    public static readonly EnemyFamily Spider = new() { Key = "spider", Name = "Giant Spider", AllTypes = [0x34] };

    /// <summary>
    /// Flying; never swapped.
    /// </summary>
    public static readonly EnemyFamily Bat = new() { Key = "bat", Name = "Small Bat", AllTypes = [0x35] };

    /// <summary>
    /// Swarms of 15 or 30; turning them into full-size enemies would overflow the 20-slot pools.
    /// </summary>
    public static readonly EnemyFamily Leech = new() { Key = "leech", Name = "Leech", AllTypes = [0x40] };

    /// <summary>
    /// Mini-boss with companion units, at most one per room, checked by type in five room scripts.
    /// </summary>
    public static readonly EnemyFamily MimicryMarcus = new() { Key = "mimicry-marcus", Name = "Mimicry Marcus", AllTypes = [0x43], HpTiers = [0, 1] };

    public static readonly EnemyFamily Boss = new()
    {
        Key = "boss",
        Name = "Boss",
        AllTypes = [0x31, 0x37, 0x38, 0x3A, 0x3C, 0x46, 0x47],
    };

    public static readonly ImmutableArray<EnemyFamily> Families =
        [Zombie, Cerberus, PlagueCrawler, Hunter, Eliminator, Lurker, Crow, Spider, Bat, Leech, MimicryMarcus, Boss];

    /// <summary>
    /// Families a room can be given, in config order.
    /// </summary>
    public static readonly ImmutableArray<EnemyFamily> PlaceableFamilies = [.. Families.Where(x => x.Placeable)];

    private static readonly Dictionary<byte, string> Names = new()
    {
        [0x10] = "Zombie (Conductor)",
        [0x11] = "Zombie (Conductor, no hat)",
        [0x12] = "Zombie (Vest, 1 strap)",
        [0x14] = "Edward Dewey",
        [0x15] = "Zombie (Test Subject)",
        [0x16] = "Zombie (Vest, 2 straps)",
        [0x17] = "Zombie (Ripped Sleeve)",
        [0x19] = "Zombie (Jacket A)",
        [0x1A] = "Zombie (Jacket B)",
        [0x50] = "Zombie (Passenger, suit)",
        [0x51] = "Zombie (Passenger, vest)",
        [0x5A] = "Zombie (Worker, green)",
        [0x5B] = "Zombie (Worker, hardhat)",
        [0x6A] = "Zombie (Researcher, mustache)",
        [0x6B] = "Zombie (Researcher, bald)",
        [0x2A] = "Cerberus",
        [0x2B] = "Crow",
        [0x2C] = "Plague Crawler",
        [0x2F] = "Hunter",
        [0x30] = "Lurker",
        [0x31] = "Stinger",
        [0x34] = "Giant Spider",
        [0x35] = "Small Bat",
        [0x37] = "Proto-Tyrant",
        [0x38] = "Proto-Tyrant (2nd)",
        [0x39] = "Eliminator",
        [0x3A] = "Centurion",
        [0x3C] = "Infected Bat",
        [0x40] = "Leech",
        [0x43] = "Mimicry Marcus",
        [0x46] = "Queen Leech",
        [0x47] = "Queen Leech (2nd)",
    };

    /// <summary>
    /// Rooms whose script checks enemy deaths by type (<c>EnemyDeathTypeAll(type, 0)</c>), to stop
    /// combat BGM or open the way on. Records of these types stay, and no record becomes one.
    /// </summary>
    /// <remarks>
    /// Checked against every <c>.bes2</c> in <c>nativePC/event</c> and <c>nativePC/arc/scene/*.arc</c>.
    /// The <c>bgchange.bct2</c> variants <c>ch11</c>/<c>ch1f</c> (ch01), <c>ch1b</c> (ch0b) and <c>sh26</c>
    /// (sh13) run the canonical room's script and have no <c>.loc2</c> records of their own, so they are
    /// covered by the canonical entries.
    /// </remarks>
    public static readonly ImmutableDictionary<string, ImmutableArray<byte>> ScriptTypeChecks =
        new Dictionary<string, ImmutableArray<byte>>
        {
            ["tr09"] = [0x2A],
            ["sh05"] = [0x43],
            ["sh13"] = [0x2B],
            ["sh16"] = [0x43],
            ["sh17"] = [0x43],
            ["sh1b"] = [0x43],
            ["dm08"] = [0x2C, 0x2D, 0x2E],
            ["ch01"] = [0x3C],
            ["ch0b"] = [0x43],
            ["pl17"] = [0x46],
        }.ToImmutableDictionary();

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

    public static EnemyFamily? GetFamily(byte type) => Families.FirstOrDefault(x => x.AllTypes.Contains(type));

    public static string GetName(byte type) => Names.TryGetValue(type, out var name) ? name : $"Enemy 0x{type:X2}";

    public static bool IsNarrow(string room) => room.StartsWith("tr", StringComparison.Ordinal) || NarrowRooms.Contains(room);

    public static bool IsWater(string room) => WaterRooms.Contains(room);

    public static ImmutableArray<byte> GetScriptTypes(string room) =>
        ScriptTypeChecks.TryGetValue(room, out var types) ? types : [];

    /// <summary>
    /// The record must keep its type: bosses, Edward, families that are never swapped, and types a
    /// room script checks.
    /// </summary>
    public static bool IsFixed(EnemyRecord record)
    {
        var family = GetFamily(record.Type);
        if (family == null || !family.Types.Contains(record.Type))
            return true;
        // A family that is never replaced and has one type (the Lurker) can not change either.
        if (!family.Replaceable && family.Types.Length == 1)
            return true;
        return GetScriptTypes(record.Room).Contains(record.Type);
    }

    public static bool IsRaised(EnemyRecord record) => Math.Abs(record.Position.Y) > RaisedHeight;

    /// <summary>
    /// Whether <paramref name="family"/> fits <paramref name="room"/>: size, water and script checks.
    /// </summary>
    public static bool CanHost(string room, EnemyFamily family)
    {
        if (!family.Placeable)
            return false;
        if (family.Wide && IsNarrow(room))
            return false;
        if (family.WaterOnly && !IsWater(room))
            return false;
        var scriptTypes = GetScriptTypes(room);
        return !family.AllTypes.Any(scriptTypes.Contains);
    }
}
