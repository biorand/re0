using IntelOrca.Biohazard.BioRand.RE0.Randomization;
using IntelOrca.Biohazard.Mt.Arrange;

namespace IntelOrca.Biohazard.BioRand.RE0.Mod;

public static class EnemyArrangeEdits
{
    public static IEnumerable<ArrangeEdit> Create(IEnumerable<EnemyEdit> edits, IReadOnlyCollection<string>? except = null)
    {
        foreach (var edit in edits)
        {
            if (except != null && except.Contains(edit.Room, StringComparer.OrdinalIgnoreCase))
                continue;
            foreach (var table in LocTbl.Campaign)
            {
                yield return new ArrangeEdit(edit.RoomId, edit.EntryIndex)
                {
                    Table = table,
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
}
