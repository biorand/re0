using System.Buffers.Binary;
using System.Collections.Immutable;

namespace IntelOrca.Biohazard.BioRand.RE0.Randomization;

/// <summary>
/// Describes one enemy or boss entry in <c>re0hd.exe</c>'s <c>Enemy_Life_tbl</c> (<c>.rdata</c>,
/// Jan 28 2025 build) along with its verified vanilla HP values and config defaults.
/// </summary>
public sealed class EnemyHealthTarget
{
    internal EnemyHealthTarget(
        string key,
        string name,
        bool isBoss,
        int emTblNo,
        uint tableAddress,
        int tierCount,
        int defaultMinHp,
        int defaultMaxHp,
        ImmutableArray<ushort> vanillaValues,
        string? descriptionNote = null)
    {
        if (tierCount <= 0)
            throw new ArgumentOutOfRangeException(nameof(tierCount));
        if (vanillaValues.Length != tierCount * EnemyHealthTargets.SlotsPerTier)
        {
            throw new ArgumentException(
                $"Expected {tierCount * EnemyHealthTargets.SlotsPerTier} vanilla values for {key}, got {vanillaValues.Length}.",
                nameof(vanillaValues));
        }

        Key = key;
        Name = name;
        IsBoss = isBoss;
        EmTblNo = emTblNo;
        TableAddress = tableAddress;
        TierCount = tierCount;
        DefaultMinHp = defaultMinHp;
        DefaultMaxHp = defaultMaxHp;
        VanillaValues = vanillaValues;
        DescriptionNote = descriptionNote;
    }

    public string Key { get; }
    public string Name { get; }
    public bool IsBoss { get; }
    public int EmTblNo { get; }
    public uint TableAddress { get; }
    public int TierCount { get; }
    public int DefaultMinHp { get; }
    public int DefaultMaxHp { get; }
    public string? DescriptionNote { get; }

    /// <summary>
    /// Vanilla <c>u16</c> HP values in <c>re0hd.exe</c> (16 slots per tier, little-endian).
    /// </summary>
    public ImmutableArray<ushort> VanillaValues { get; }

    public int ByteSize => TierCount * EnemyHealthTargets.BytesPerTier;

    public string MinConfigKey =>
        (IsBoss ? EnemyHealthOptions.BossMinKeyPrefix : EnemyHealthOptions.EnemyMinKeyPrefix) + Key;

    public string MaxConfigKey =>
        (IsBoss ? EnemyHealthOptions.BossMaxKeyPrefix : EnemyHealthOptions.EnemyMaxKeyPrefix) + Key;

    /// <summary>
    /// Serializes <see cref="VanillaValues"/> as little-endian bytes for <see cref="Mod.MemoryPatch.ExpectedBytes"/>.
    /// </summary>
    public byte[] GetExpectedBytes()
    {
        var bytes = new byte[ByteSize];
        var span = bytes.AsSpan();
        for (var i = 0; i < VanillaValues.Length; i++)
            BinaryPrimitives.WriteUInt16LittleEndian(span.Slice(i * sizeof(ushort), sizeof(ushort)), VanillaValues[i]);
        return bytes;
    }

    public override string ToString() => Key;
}

/// <summary>
/// Statically verified Jan 28 2025 <c>re0hd.exe</c> <c>Enemy_Life_tbl</c> targets (<c>0x00D79E78</c>
/// pointer table into <c>.rdata</c> <c>0x00CBBAE8..0x00CBBEE8</c>) and the <c>uEnemy37::onLoad</c>
/// Proto-Tyrant 2nd table-lookup patch (<c>0x0047570B</c>).
/// </summary>
public static class EnemyHealthTargets
{
    public const uint EnemyLifeTablePointerAddress = 0x00D79E78u;
    public const int SlotsPerTier = 16;
    public const int BytesPerTier = SlotsPerTier * sizeof(ushort);
    public const uint ProtoTyrantInitPatchAddress = 0x0047570Bu;

    /// <summary>
    /// Vanilla decrypted <c>.text</c> bytes at <c>0x0047570B..0x0047572A</c> in <c>uEnemy37::onLoad</c>
    /// (shared by <c>0x37</c> Proto-Tyrant 1st and <c>0x38</c> Proto-Tyrant 2nd), which hardcode
    /// <c>push 0x0C</c> followed by 4 trailing <c>0xCC</c> padding bytes.
    /// </summary>
    public static ImmutableArray<byte> ProtoTyrantInitExpectedBytes { get; } =
    [
        0x6A, 0x0C,                         // push 0x0C
        0xE8, 0x4E, 0x51, 0x05, 0x00,       // call 0x004CA860 (uEnemyBase::getEnemyLife)
        0x8B, 0xCE,                         // mov ecx, esi
        0x50,                               // push eax
        0xE8, 0xF6, 0x3B, 0x0B, 0x00,       // call 0x00529310 (uCharaBase::setLife)
        0xC6, 0x47, 0x40, 0xFF,             // mov byte ptr [edi+0x40], 0xFF
        0x5F,                               // pop edi
        0x5E,                               // pop esi
        0x8B, 0xE5,                         // mov esp, ebp
        0x5D,                               // pop ebp
        0xC2, 0x04, 0x00,                   // ret 4
        0xCC, 0xCC, 0xCC, 0xCC,             // padding
    ];

    /// <summary>
    /// Patched <c>.text</c> bytes at <c>0x0047570B..0x0047572A</c>: replaces <c>push 0x0C</c> with
    /// <c>push dword ptr [esi+0x67A0]</c> (populated in <c>uEnemy37::onInit</c> at <c>0x00475608</c> via
    /// <c>charaIdToEmTblNo</c>: 12 for <c>0x37</c>, 13 for <c>0x38</c>) and shifts the epilogue 4 bytes
    /// into the trailing <c>0xCC</c> padding.
    /// </summary>
    public static ImmutableArray<byte> ProtoTyrantInitPatchedBytes { get; } =
    [
        0xFF, 0xB6, 0xA0, 0x67, 0x00, 0x00, // push dword ptr [esi+0x67A0]
        0xE8, 0x4A, 0x51, 0x05, 0x00,       // call 0x004CA860 (uEnemyBase::getEnemyLife)
        0x8B, 0xCE,                         // mov ecx, esi
        0x50,                               // push eax
        0xE8, 0xF2, 0x3B, 0x0B, 0x00,       // call 0x00529310 (uCharaBase::setLife)
        0xC6, 0x47, 0x40, 0xFF,             // mov byte ptr [edi+0x40], 0xFF
        0x5F,                               // pop edi
        0x5E,                               // pop esi
        0x8B, 0xE5,                         // mov esp, ebp
        0x5D,                               // pop ebp
        0xC2, 0x04, 0x00,                   // ret 4
    ];

    public static ImmutableArray<EnemyHealthTarget> Enemies { get; } =
    [
        new(
            key: "zombie",
            name: "Zombie",
            isBoss: false,
            emTblNo: 0,
            tableAddress: 0x00CBBAE8u,
            tierCount: 4,
            defaultMinHp: 85,
            defaultMaxHp: 118,
            vanillaValues:
            [
                // Tier 0 (0x00CBBAE8): standard campaign zombies
                85, 85, 85, 85, 92, 94, 94, 95, 95, 100, 100, 100, 118, 118, 118, 118,
                // Tier 1 (0x00CBBB08)
                60, 68, 68, 68, 68, 69, 69, 69, 63, 63, 63, 70, 70, 76, 85, 85,
                // Tier 2 (0x00CBBB28)
                150, 150, 150, 150, 150, 150, 150, 150, 150, 150, 150, 150, 150, 150, 150, 150,
                // Tier 3 (0x00CBBB48)
                20, 20, 20, 20, 21, 21, 21, 21, 21, 30, 30, 30, 30, 30, 31, 31,
            ]),
        new(
            key: "cerberus",
            name: "Cerberus",
            isBoss: false,
            emTblNo: 1,
            tableAddress: 0x00CBBB68u,
            tierCount: 1,
            defaultMinHp: 30,
            defaultMaxHp: 40,
            vanillaValues: [30, 30, 30, 30, 35, 35, 35, 35, 40, 40, 40, 40, 40, 40, 40, 40]),
        new(
            key: "crow",
            name: "Crow",
            isBoss: false,
            emTblNo: 2,
            tableAddress: 0x00CBBB88u,
            tierCount: 1,
            defaultMinHp: 1,
            defaultMaxHp: 1,
            vanillaValues: Repeat(1)),
        new(
            key: "plague-crawler",
            name: "Plague Crawler",
            isBoss: false,
            emTblNo: 3,
            tableAddress: 0x00CBBBA8u,
            tierCount: 1,
            defaultMinHp: 110,
            defaultMaxHp: 150,
            vanillaValues: [110, 110, 110, 120, 120, 130, 130, 135, 135, 135, 135, 140, 140, 150, 150, 150]),
        new(
            key: "hunter",
            name: "Hunter",
            isBoss: false,
            emTblNo: 6,
            tableAddress: 0x00CBBC08u,
            tierCount: 1,
            defaultMinHp: 110,
            defaultMaxHp: 130,
            vanillaValues: [110, 110, 110, 110, 115, 115, 115, 120, 120, 120, 120, 125, 125, 125, 130, 130]),
        new(
            key: "lurker",
            name: "Lurker",
            isBoss: false,
            emTblNo: 7,
            tableAddress: 0x00CBBC28u,
            tierCount: 1,
            defaultMinHp: 100,
            defaultMaxHp: 130,
            vanillaValues: [100, 100, 100, 100, 105, 105, 105, 110, 110, 110, 110, 120, 120, 120, 130, 130]),
        new(
            key: "giant-spider",
            name: "Giant Spider",
            isBoss: false,
            emTblNo: 10,
            tableAddress: 0x00CBBC68u,
            tierCount: 1,
            defaultMinHp: 89,
            defaultMaxHp: 119,
            vanillaValues: [89, 89, 94, 94, 94, 98, 98, 98, 99, 99, 109, 109, 109, 119, 119, 119]),
        new(
            key: "small-bat",
            name: "Small Bat",
            isBoss: false,
            emTblNo: 11,
            tableAddress: 0x00CBBC88u,
            tierCount: 1,
            defaultMinHp: 1,
            defaultMaxHp: 1,
            vanillaValues: Repeat(1)),
        new(
            key: "eliminator",
            name: "Eliminator",
            isBoss: false,
            emTblNo: 14,
            tableAddress: 0x00CBBD08u,
            tierCount: 4,
            defaultMinHp: 100,
            defaultMaxHp: 150,
            vanillaValues:
            [
                // Tier 0 (0x00CBBD08): campaign Eliminator
                100, 100, 100, 100, 100, 100, 100, 100, 150, 150, 150, 150, 150, 150, 150, 150,
                // Tier 1 (0x00CBBD28): Leech Hunter
                360, 360, 300, 300, 300, 300, 300, 300, 300, 300, 300, 300, 300, 300, 300, 300,
                // Tier 2 (0x00CBBD48): Leech Hunter
                420, 420, 350, 350, 350, 350, 350, 350, 350, 350, 350, 350, 350, 350, 350, 350,
                // Tier 3 (0x00CBBD68): Leech Hunter
                480, 480, 400, 400, 400, 400, 400, 400, 400, 400, 400, 400, 400, 400, 400, 400,
            ]),
        new(
            key: "leech",
            name: "Leech",
            isBoss: false,
            emTblNo: 18,
            tableAddress: 0x00CBBDE8u,
            tierCount: 1,
            defaultMinHp: 1,
            defaultMaxHp: 1,
            vanillaValues: Repeat(1)),
        new(
            key: "mimicry-marcus",
            name: "Mimicry Marcus",
            isBoss: false,
            emTblNo: 21,
            tableAddress: 0x00CBBE08u,
            tierCount: 2,
            defaultMinHp: 200,
            defaultMaxHp: 300,
            vanillaValues:
            [
                // Tier 0 (0x00CBBE08)
                .. Repeat(300),
                // Tier 1 (0x00CBBE28)
                .. Repeat(200),
            ]),
    ];

    public static ImmutableArray<EnemyHealthTarget> Bosses { get; } =
    [
        new(
            key: "stinger",
            name: "Stinger",
            isBoss: true,
            emTblNo: 8,
            tableAddress: 0x00CBBC48u,
            tierCount: 1,
            defaultMinHp: 500,
            defaultMaxHp: 500,
            vanillaValues: Repeat(500)),
        new(
            key: "centurion",
            name: "Centurion",
            isBoss: true,
            emTblNo: 15,
            tableAddress: 0x00CBBD88u,
            tierCount: 1,
            defaultMinHp: 600,
            defaultMaxHp: 600,
            vanillaValues: Repeat(600)),
        new(
            key: "infected-bat",
            name: "Infected Bat",
            isBoss: true,
            emTblNo: 16,
            tableAddress: 0x00CBBDA8u,
            tierCount: 1,
            defaultMinHp: 600,
            defaultMaxHp: 600,
            vanillaValues: Repeat(600)),
        new(
            key: "proto-tyrant-1",
            name: "Proto-Tyrant (1st)",
            isBoss: true,
            emTblNo: 12,
            tableAddress: 0x00CBBCA8u,
            tierCount: 2,
            defaultMinHp: 300,
            defaultMaxHp: 300,
            vanillaValues:
            [
                // Tier 0 (0x00CBBCA8)
                .. Repeat(300),
                // Tier 1 (0x00CBBCC8)
                .. Repeat(500),
            ]),
        new(
            key: "proto-tyrant-2",
            name: "Proto-Tyrant (2nd)",
            isBoss: true,
            emTblNo: 13,
            tableAddress: 0x00CBBCE8u,
            tierCount: 1,
            defaultMinHp: 300,
            defaultMaxHp: 300,
            vanillaValues: Repeat(300)),
        new(
            key: "queen-leech-1",
            name: "Queen Leech (Form 1)",
            isBoss: true,
            emTblNo: 24,
            tableAddress: 0x00CBBEA8u,
            tierCount: 1,
            defaultMinHp: 500,
            defaultMaxHp: 500,
            vanillaValues: Repeat(500)),
        new(
            key: "queen-leech-2",
            name: "Queen Leech (Form 2)",
            isBoss: true,
            emTblNo: 25,
            tableAddress: 0x00CBBEC8u,
            tierCount: 1,
            defaultMinHp: 500,
            defaultMaxHp: 500,
            vanillaValues: Repeat(500),
            descriptionNote: "Phase 1 HP before the roof-valve sequence"),
    ];

    public static ImmutableArray<EnemyHealthTarget> All { get; } = [.. Enemies, .. Bosses];

    private static readonly ImmutableDictionary<string, EnemyHealthTarget> ByKey =
        All.ToImmutableDictionary(x => x.Key, StringComparer.Ordinal);

    public static EnemyHealthTarget? Find(string key) => ByKey.GetValueOrDefault(key);

    private static ImmutableArray<ushort> Repeat(ushort value) =>
        [.. Enumerable.Repeat(value, SlotsPerTier)];
}
