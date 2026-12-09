using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.Mt.Arrange;

namespace IntelOrca.Biohazard.BioRand.RE0.Randomization;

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
