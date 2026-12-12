using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.Mt.Arrange;

namespace IntelOrca.Biohazard.BioRand.RE0.Mod;

/// <summary>
/// Edits used only by automated in-game tests. See <see cref="Re0RandomizerOptions.TestOnlyRemoveEnemiesInRooms"/>.
/// </summary>
internal static class TestOnlyEdits
{
    /// <summary>
    /// Takes every enemy record of the given rooms out of the Easy, Normal and Hard tables (entity
    /// type 0, the same value the game writes for a dead enemy), keeping every record in its slot.
    /// </summary>
    public static IEnumerable<ArrangeEdit> RemoveEnemies(ModBuilder mod, IReadOnlyList<string> roomCodes)
    {
        if (roomCodes.Count == 0)
            yield break;

        foreach (var tableName in LocTbl.Campaign)
        {
            var table = mod.ReadVanillaTable(tableName);
            foreach (var code in roomCodes)
            {
                var roomId = RoomIds.GetIndex(code);
                var entries = table.GetEntries(roomId);
                for (var i = 0; i < entries.Count; i++)
                {
                    if (!entries[i].IsEnemy)
                        continue;
                    yield return new ArrangeEdit(roomId, i)
                    {
                        Table = tableName,
                        ExpectedEntityType = entries[i].EntityType,
                        EntityType = 0,
                        Description = $"test only: remove enemy in {code}",
                    };
                }
            }
        }
    }
}
