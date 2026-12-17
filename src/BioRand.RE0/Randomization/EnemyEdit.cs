using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.Mt.Arrange;

namespace IntelOrca.Biohazard.BioRand.RE0.Randomization;

/// <summary>
/// An in-place change to one enemy record of a <c>.loc2</c> table: the record at
/// <see cref="EntryIndex"/> of <see cref="Room"/> gets a new type, and the fields that depend on the
/// type (<c>state</c> at +0x05, <c>param</c> at +0x06). Every other byte, including the flags and the
/// position, stays. An edit never adds or removes a record; Enemy Count
/// (<see cref="EnemyCountRandomizer"/>, off by default) does that separately, on the Normal table only.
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
    /// Applies the edit to an <see cref="ArrangeBuilderEntry"/> via
    /// <see cref="ArrangeBuilderEntry.SetEnemyType"/>. Throws if the entry does not hold the
    /// expected vanilla type, state and param, so an edit is never applied to the wrong table or
    /// applied twice.
    /// </summary>
    public void ApplyTo(ArrangeBuilderEntry entry)
    {
        ArgumentNullException.ThrowIfNull(entry);
        if (entry.EntityType != OldType || entry.EnemyState != OldState || entry.EnemyParam != OldParam)
        {
            throw new InvalidOperationException(
                $"{Room}/{EntryIndex}: expected type 0x{OldType:X2}, state 0x{OldState:X2}, param {OldParam}; " +
                $"found type 0x{entry.EntityType:X2}, state 0x{entry.EnemyState:X2}, param {entry.EnemyParam}.");
        }

        var preserveState = ArrangeEnemyInfo.SharesSeFamily(OldType, NewType);
        entry.SetEnemyType(NewType, preserveState: preserveState);
        if (entry.EnemyState != NewState)
            entry.EnemyState = NewState;
        if (entry.EnemyParam != NewParam)
            entry.EnemyParam = NewParam;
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
            edit.ApplyTo(room.Entries[edit.EntryIndex]);
        }
    }
}
