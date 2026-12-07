using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;
using IntelOrca.Biohazard.Mt.Arc;
using IntelOrca.Biohazard.Mt.Arrange;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>
/// A fact that needs a Resident Evil 0 HD installation. Set the RE0_GAME_DIR environment variable to the
/// game directory (the one containing nativePC) to run it. The game files are only read.
/// </summary>
public sealed class Re0FactAttribute : FactAttribute
{
    public const string EnvironmentVariable = "RE0_GAME_DIR";

    public Re0FactAttribute()
    {
        if (string.IsNullOrEmpty(GameDirectory))
            Skip = $"{EnvironmentVariable} is not set.";
    }

    public static string? GameDirectory => Environment.GetEnvironmentVariable(EnvironmentVariable);
}

public class EnemyGameDataTests
{
    private static readonly string[] CampaignTables = [LocTbl.Easy, LocTbl.Normal, LocTbl.Hard];

    private static ArcFile ReadLocTblArc()
    {
        var path = Path.Combine(Re0FactAttribute.GameDirectory!, "nativePC", LocTbl.ArcPath.Replace('\\', Path.DirectorySeparatorChar));
        return new ArcFile(File.ReadAllBytes(path));
    }

    private static ArrangeFile ReadTable(ArcFile arc, string path) =>
        new(arc.GetFileData(LocTbl.WithExtension(path)).ToArray());

    /// <summary>
    /// data/enemies.json is up to date with loctbl0100, and Easy and Hard have the same enemy records
    /// at the same entry indices (so the Normal edits apply to them too).
    /// </summary>
    [Re0Fact]
    public void EmbeddedTable_MatchesGame()
    {
        var arc = ReadLocTblArc();
        var embedded = EnemyTable.LoadEmbedded().Records;
        foreach (var path in CampaignTables)
        {
            var game = EnemyTable.FromArrangeFile(ReadTable(arc, path)).Records;
            Assert.Equal(embedded.Length, game.Length);
            for (var i = 0; i < game.Length; i++)
            {
                var (a, b) = (embedded[i], game[i]);
                Assert.Equal(a with { Position = default }, b with { Position = default });
                Assert.True((a.Position - b.Position).Length() < 0.1f, $"{path} {b}: position differs");
            }
        }
    }

    /// <summary>
    /// Applies the edits of several seeds to the campaign tables with ArrangeFile, rebuilds loctbl.arc
    /// in memory, reads it back and checks that only the edited fields changed.
    /// </summary>
    [Re0Fact]
    public void Edits_RoundTripThroughLocTbl()
    {
        var arc = ReadLocTblArc();
        var map = Map.LoadEmbedded();
        var config = Re0ConfigurationDefinition.Create(map).GetDefault();
        config[EnemyRandomizerOptions.CrossFamilyKey] = true;
        config[EnemyRandomizerOptions.DifficultyKey] = nameof(EnemyDifficulty.Medium);

        // A rebuild without edits is byte identical.
        foreach (var path in CampaignTables)
        {
            var table = ReadTable(arc, path);
            Assert.Equal(table.Data.ToArray(), table.ToBuilder().ToArrangeFile().Data.ToArray());
        }

        for (var seed = 0; seed < 10; seed++)
        {
            var edits = new EnemyRandomizer().Randomize(EnemyTable.LoadEmbedded(), map, config, new Rng(seed));
            Assert.NotEmpty(edits);

            var arcBuilder = arc.ToBuilder();
            foreach (var path in CampaignTables)
            {
                var builder = ReadTable(arc, path).ToBuilder();
                builder.Apply(edits);
                arcBuilder.Replace(LocTbl.WithExtension(path), builder.ToArrangeFile().Data);
            }

            var rebuilt = new ArcFile(arcBuilder.ToArcFile().Data.ToArray());
            Assert.Equal(arc.Entries.Select(x => x.Path), rebuilt.Entries.Select(x => x.Path));
            foreach (var path in CampaignTables)
            {
                var before = ReadTable(arc, path);
                var after = ReadTable(rebuilt, path);
                Assert.Equal(before.Data.Length, after.Data.Length);
                Assert.Equal(
                    before.Rooms.Select(x => (x.RoomId, x.Entries.Count)),
                    after.Rooms.Select(x => (x.RoomId, x.Entries.Count)));
                EnemyRandomizerTests.AssertOnlyEditedBytesChanged(before, after, edits);
            }
        }
    }
}
