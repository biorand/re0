using System.Buffers.Binary;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.Mt.Arrange;

namespace IntelOrca.Biohazard.BioRand.RE0.Randomization;

/// <summary>
/// An in-place change to one enemy record of a <c>.loc2</c> table: the record at
/// <see cref="EntryIndex"/> of <see cref="Room"/> gets a new type, and the fields that depend on the
/// type (<c>state</c> at +0x05, <c>param</c> at +0x06). Every other byte, including the flags and the
/// position, stays. Records are never added or removed, because that would shift the save slots.
/// </summary>
/// <remarks>
/// The entry indices come from <c>arrange\loctbl0100</c> (Normal). Easy (<c>loctbl0000</c>) and Hard
/// (<c>loctbl0200</c>) hold the same enemy records at the same indices, so the edits apply to them too.
/// </remarks>
public sealed record EnemyEdit(
    string Room,
    int EntryIndex,
    byte OldType,
    byte NewType,
    byte OldState,
    byte NewState,
    ushort OldParam,
    ushort NewParam)
{
    public int RoomId => RoomIds.GetIndex(Room);

    /// <summary>
    /// Writes the edit into a 32-byte record. Throws if the record does not hold the expected vanilla type.
    /// </summary>
    public void ApplyTo(Span<byte> record)
    {
        if (record.Length != ArrangeEntry.Size)
            throw new ArgumentException($"An arrange entry is {ArrangeEntry.Size} bytes.", nameof(record));
        if (record[EnemyOffsets.Type] != OldType)
        {
            throw new InvalidOperationException(
                $"{Room}/{EntryIndex}: expected type 0x{OldType:X2}, found 0x{record[EnemyOffsets.Type]:X2}.");
        }
        record[EnemyOffsets.Type] = NewType;
        record[EnemyOffsets.State] = NewState;
        BinaryPrimitives.WriteUInt16LittleEndian(record[EnemyOffsets.Param..], NewParam);
    }

    public override string ToString() =>
        $"{Room}/{EntryIndex}: {EnemyTypes.GetName(OldType)} -> {EnemyTypes.GetName(NewType)}";
}

public static class EnemyEditExtensions
{
    /// <summary>
    /// Applies enemy edits to a <c>.loc2</c> table being rebuilt.
    /// </summary>
    public static void Apply(this ArrangeFile.Builder builder, IEnumerable<EnemyEdit> edits)
    {
        foreach (var edit in edits)
        {
            var room = builder.FindRoom(edit.RoomId)
                ?? throw new InvalidOperationException($"Room {edit.Room} is not in the table.");
            if (edit.EntryIndex < 0 || edit.EntryIndex >= room.Entries.Count)
                throw new InvalidOperationException($"{edit.Room} has no entry {edit.EntryIndex}.");
            edit.ApplyTo(room.Entries[edit.EntryIndex].Data);
        }
    }
}
