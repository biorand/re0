using IntelOrca.Biohazard.BioRand.RE0.Randomization;
using IntelOrca.Biohazard.Mt.Arrange;

namespace IntelOrca.Biohazard.BioRand.RE0.Mod;

public static class EnemyArrangeEdits
{
    public static IEnumerable<ArrangeEdit> Create(IEnumerable<EnemyEdit> edits, IReadOnlyCollection<string>? except = null)
    {
        foreach (var edit in edits)
        {
            if (IsExcluded(edit.Room, except))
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

    public static IEnumerable<ArrangeEdit> Remove(IEnumerable<EnemyRemoval> removals, IReadOnlyCollection<string>? except = null)
    {
        foreach (var removal in removals)
        {
            if (IsExcluded(removal.Room, except))
                continue;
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

    public static IEnumerable<ArrangeAddition> Add(IEnumerable<EnemyAddition> additions, IReadOnlyCollection<string>? except = null)
    {
        foreach (var addition in additions)
        {
            if (IsExcluded(addition.Room, except))
                continue;
            yield return new ArrangeAddition(addition.RoomId, addition.EntryIndex, addition.CreateEntry())
            {
                Table = LocTbl.Normal,
                Description = $"enemy {addition}",
            };
        }
    }

    private static bool IsExcluded(string room, IReadOnlyCollection<string>? except) =>
        except != null && except.Contains(room, StringComparer.OrdinalIgnoreCase);
}
