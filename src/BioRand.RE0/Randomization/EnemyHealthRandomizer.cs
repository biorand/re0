using System.Collections.Immutable;
using System.Text.Json;

namespace IntelOrca.Biohazard.BioRand.RE0.Randomization;

public readonly record struct HpRange(int Min, int Max)
{
    public static HpRange Normalize(int min, int max)
    {
        var clampedMin = Math.Clamp(min, EnemyHealthOptions.MinHp, EnemyHealthOptions.MaxHp);
        var clampedMax = Math.Clamp(max, EnemyHealthOptions.MinHp, EnemyHealthOptions.MaxHp);
        return clampedMin <= clampedMax
            ? new HpRange(clampedMin, clampedMax)
            : new HpRange(clampedMax, clampedMin);
    }
}

public sealed class EnemyHealthOptions
{
    public const string RandomizeEnemiesKey = "health/enemy/random";
    public const string RandomizeBossesKey = "health/boss/random";
    public const string EnemyMinKeyPrefix = "health/enemy/min/";
    public const string EnemyMaxKeyPrefix = "health/enemy/max/";
    public const string BossMinKeyPrefix = "health/boss/min/";
    public const string BossMaxKeyPrefix = "health/boss/max/";

    public const int MinHp = 1;
    public const int MaxHp = short.MaxValue;
    public const int EnemySliderMax = 1000;
    public const int BossSliderMax = 5000;

    public bool RandomizeEnemies { get; init; }
    public bool RandomizeBosses { get; init; }
    public bool Enabled => RandomizeEnemies || RandomizeBosses;

    public ImmutableDictionary<string, HpRange> Ranges { get; init; } =
        EnemyHealthTargets.All.ToImmutableDictionary(
            x => x.Key,
            x => HpRange.Normalize(x.DefaultMinHp, x.DefaultMaxHp),
            StringComparer.Ordinal);

    public HpRange GetRange(EnemyHealthTarget target) =>
        Ranges.TryGetValue(target.Key, out var range)
            ? HpRange.Normalize(range.Min, range.Max)
            : HpRange.Normalize(target.DefaultMinHp, target.DefaultMaxHp);

    public static EnemyHealthOptions FromConfiguration(RandomizerConfiguration config)
    {
        ArgumentNullException.ThrowIfNull(config);

        var ranges = ImmutableDictionary.CreateBuilder<string, HpRange>(StringComparer.Ordinal);
        foreach (var target in EnemyHealthTargets.All)
        {
            var min = GetInt(config, target.MinConfigKey, target.DefaultMinHp);
            var max = GetInt(config, target.MaxConfigKey, target.DefaultMaxHp);
            ranges[target.Key] = HpRange.Normalize(min, max);
        }

        return new EnemyHealthOptions
        {
            RandomizeEnemies = GetBool(config, RandomizeEnemiesKey, false),
            RandomizeBosses = GetBool(config, RandomizeBossesKey, false),
            Ranges = ranges.ToImmutable(),
        };
    }

    private static bool GetBool(RandomizerConfiguration config, string key, bool fallback)
    {
        if (!config.TryGetValue(key, out var raw) || raw is null)
            return fallback;
        return raw switch
        {
            bool b => b,
            JsonElement { ValueKind: JsonValueKind.True } => true,
            JsonElement { ValueKind: JsonValueKind.False } => false,
            _ => config.GetValueOrDefault(key, fallback),
        };
    }

    private static int GetInt(RandomizerConfiguration config, string key, int fallback)
    {
        if (!config.TryGetValue(key, out var raw) || raw is null)
            return fallback;

        return raw switch
        {
            int i => i,
            long l => ClampToInt(l),
            double d => ClampDoubleToInt(d),
            float f => ClampDoubleToInt(f),
            decimal m => ClampDoubleToInt((double)m),
            JsonElement el when el.ValueKind == JsonValueKind.Number =>
                el.TryGetInt32(out var ji) ? ji : ClampDoubleToInt(el.GetDouble()),
            _ => config.GetValueOrDefault(key, fallback),
        };
    }

    private static int ClampToInt(long value) =>
        (int)Math.Clamp(value, MinHp, MaxHp);

    private static int ClampDoubleToInt(double value)
    {
        if (double.IsNaN(value))
            return MinHp;
        if (value <= MinHp)
            return MinHp;
        if (value >= MaxHp)
            return MaxHp;
        return (int)Math.Round(value);
    }
}

public sealed record EnemyHealthEntry(
    EnemyHealthTarget Target,
    int ConfiguredMin,
    int ConfiguredMax,
    ImmutableArray<ushort> RolledSlots)
{
    public bool IsBoss => Target.IsBoss;
    public ushort MinRolled => RolledSlots[0];
    public ushort MaxRolled => RolledSlots[^1];
    public double MeanRolled => RolledSlots.Average(x => (double)x);
    public ushort SingleRolled => RolledSlots[0];
}

public sealed record EnemyHealthResult(
    bool RandomizeEnemies,
    bool RandomizeBosses,
    ImmutableArray<EnemyHealthEntry> Entries)
{
    public bool IsEmpty => Entries.IsEmpty;
}

/// <summary>
/// Deterministically rolls custom <c>Enemy_Life_tbl</c> HP values per seed when enabled.
/// Standard enemies draw 16 sorted <c>u16</c> slots in <c>[Min, Max]</c>; bosses roll a single HP
/// value repeated across all 16 slots so phase thresholds stay synchronized with spawned HP.
/// </summary>
public sealed class EnemyHealthRandomizer
{
    public EnemyHealthResult? Randomize(RandomizerConfiguration config, Rng enemyRng, Rng bossRng) =>
        Randomize(EnemyHealthOptions.FromConfiguration(config), enemyRng, bossRng);

    public EnemyHealthResult? Randomize(EnemyHealthOptions options, Rng rng) =>
        Randomize(options, rng, rng);

    public EnemyHealthResult? Randomize(EnemyHealthOptions options, Rng enemyRng, Rng bossRng)
    {
        ArgumentNullException.ThrowIfNull(options);
        ArgumentNullException.ThrowIfNull(enemyRng);
        ArgumentNullException.ThrowIfNull(bossRng);

        if (!options.Enabled)
            return null;

        var entries = ImmutableArray.CreateBuilder<EnemyHealthEntry>();

        if (options.RandomizeEnemies)
        {
            foreach (var target in EnemyHealthTargets.Enemies)
            {
                var range = options.GetRange(target);
                var slots = new ushort[EnemyHealthTargets.SlotsPerTier];
                for (var i = 0; i < slots.Length; i++)
                    slots[i] = (ushort)enemyRng.Next(range.Min, range.Max + 1);
                Array.Sort(slots);
                entries.Add(new EnemyHealthEntry(target, range.Min, range.Max, [.. slots]));
            }
        }

        if (options.RandomizeBosses)
        {
            foreach (var target in EnemyHealthTargets.Bosses)
            {
                var range = options.GetRange(target);
                var hp = (ushort)bossRng.Next(range.Min, range.Max + 1);
                ImmutableArray<ushort> slots = [.. Enumerable.Repeat(hp, EnemyHealthTargets.SlotsPerTier)];
                entries.Add(new EnemyHealthEntry(target, range.Min, range.Max, slots));
            }
        }

        return new EnemyHealthResult(options.RandomizeEnemies, options.RandomizeBosses, entries.ToImmutable());
    }
}
