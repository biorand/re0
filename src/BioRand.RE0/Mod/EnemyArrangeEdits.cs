using IntelOrca.Biohazard.BioRand.RE0.Randomization;
using IntelOrca.Biohazard.Mt.Arrange;

namespace IntelOrca.Biohazard.BioRand.RE0.Mod;

/// <summary>
/// Turns the enemy randomizer's <see cref="EnemyEdit"/>s into record edits of the Normal table:
/// type, state (+0x05) and param (+0x06), each checked against its vanilla value first. Enemy Count
/// removals and additions (<see cref="Remove"/>, <see cref="Add"/>) also go to the Normal table only.
/// </summary>
public static class EnemyArrangeEdits
{
    /// <param name="except">Rooms (codes) to leave out, e.g. rooms whose enemies a test removes.</param>
    /// <param name="removedOnNormal">
    /// Records Enemy Count removes. Their type edit is left out of the Normal table, where
    /// <see cref="Remove"/> sets them to type 0 instead, but would still apply to any other table.
    /// </param>
    public static IEnumerable<ArrangeEdit> Create(
        IEnumerable<EnemyEdit> edits,
        IReadOnlyCollection<string>? except = null,
        IEnumerable<EnemyRemoval>? removedOnNormal = null)
    {
        var removed = (removedOnNormal ?? []).Select(x => (x.RoomId, x.EntryIndex)).ToHashSet();
        foreach (var edit in edits)
        {
            if (except != null && except.Contains(edit.Room, StringComparer.OrdinalIgnoreCase))
                continue;
            if (removed.Contains((edit.RoomId, edit.EntryIndex)))
                continue;
            yield return new ArrangeEdit(edit.RoomId, edit.EntryIndex)
            {
                Table = LocTbl.Normal,
                ExpectedEntityType = edit.OldType,
                ExpectedParam5 = edit.OldState,
                ExpectedAmount = edit.OldParam,
                EntityType = edit.NewType,
                Param5 = edit.NewState,
                Amount = edit.NewParam,
                Description = $"enemy {edit}",
            };
        }
    }

    /// <summary>
    /// Takes the records Enemy Count removes out of the Normal table (entity type 0, the value the
    /// game writes for a dead enemy), keeping every record in its slot.
    /// </summary>
    public static IEnumerable<ArrangeEdit> Remove(IEnumerable<EnemyRemoval> removals)
    {
        foreach (var removal in removals)
        {
            yield return new ArrangeEdit(removal.RoomId, removal.EntryIndex)
            {
                Table = LocTbl.Normal,
                ExpectedEntityType = removal.Type,
                ExpectedParam5 = removal.State,
                ExpectedAmount = removal.Param,
                EntityType = 0,
                Description = $"enemy {removal}",
            };
        }
    }

    /// <summary>
    /// Appends the records Enemy Count adds to their room blocks of the Normal table.
    /// </summary>
    public static IEnumerable<ArrangeAddition> Add(IEnumerable<EnemyAddition> additions)
    {
        foreach (var addition in additions)
        {
            yield return new ArrangeAddition(addition.RoomId, addition.EntryIndex, addition.CreateEntry())
            {
                Table = LocTbl.Normal,
                Description = $"enemy {addition}",
            };
        }
    }
}
