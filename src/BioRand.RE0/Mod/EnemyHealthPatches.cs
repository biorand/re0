using System.Buffers.Binary;
using System.Collections.Immutable;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;

namespace IntelOrca.Biohazard.BioRand.RE0.Mod;

/// <summary>
/// Builds static <see cref="MemoryPatch"/> entries for <c>Enemy_Life_tbl</c> (<c>.rdata</c>) and
/// the <c>uEnemy37::onLoad</c> Proto-Tyrant 2nd table-lookup fix (<c>.text</c>).
/// </summary>
public static class EnemyHealthPatches
{
    public static ImmutableArray<MemoryPatch> Create(EnemyHealthResult? health)
    {
        if (health is null || health.IsEmpty)
            return [];

        var patches = new List<MemoryPatch>(health.Entries.Length + (health.RandomizeBosses ? 1 : 0));

        if (health.RandomizeBosses)
        {
            patches.Add(new MemoryPatch(
                EnemyHealthTargets.ProtoTyrantInitPatchAddress,
                EnemyHealthTargets.ProtoTyrantInitPatchedBytes.AsSpan(),
                EnemyHealthTargets.ProtoTyrantInitExpectedBytes.AsSpan(),
                "uEnemy37::onLoad use [esi+0x67A0] emTblNo for Proto-Tyrant 2nd"));
        }

        foreach (var entry in health.Entries)
        {
            var target = entry.Target;
            var replacement = new byte[target.ByteSize];
            var span = replacement.AsSpan();
            for (var tier = 0; tier < target.TierCount; tier++)
            {
                var tierOffset = tier * EnemyHealthTargets.BytesPerTier;
                for (var slot = 0; slot < EnemyHealthTargets.SlotsPerTier; slot++)
                {
                    BinaryPrimitives.WriteUInt16LittleEndian(
                        span.Slice(tierOffset + slot * sizeof(ushort), sizeof(ushort)),
                        entry.RolledSlots[slot]);
                }
            }

            patches.Add(new MemoryPatch(
                target.TableAddress,
                replacement,
                target.GetExpectedBytes(),
                $"Enemy_Life_tbl[{target.EmTblNo}] ({target.Name})"));
        }

        patches.Sort(static (a, b) => a.Address.CompareTo(b.Address));
        return [.. patches];
    }
}
