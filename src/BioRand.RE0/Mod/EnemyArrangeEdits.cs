using IntelOrca.Biohazard.BioRand.RE0.Randomization;
using IntelOrca.Biohazard.Mt.Arrange;

namespace IntelOrca.Biohazard.BioRand.RE0.Mod;

/// <summary>
/// Turns the enemy randomizer's <see cref="EnemyEdit"/>s into record edits of the Normal table:
/// type, state (+0x05) and param (+0x06), each checked against its vanilla value first.
/// </summary>
public static class EnemyArrangeEdits
{
    /// <param name="except">Rooms (codes) to leave out, e.g. rooms whose enemies a test removes.</param>
    public static IEnumerable<ArrangeEdit> Create(IEnumerable<EnemyEdit> edits, IReadOnlyCollection<string>? except = null)
    {
        foreach (var edit in edits)
        {
            if (except != null && except.Contains(edit.Room, StringComparer.OrdinalIgnoreCase))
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
}
