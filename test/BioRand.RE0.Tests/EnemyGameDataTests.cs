using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;
using IntelOrca.Biohazard.Mt.Arc;
using IntelOrca.Biohazard.Mt.Arrange;
using IntelOrca.Biohazard.Mt.Collision;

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
    private static ArcFile ReadLocTblArc()
    {
        var path = Path.Combine(Re0FactAttribute.GameDirectory!, "nativePC", LocTbl.ArcPath.Replace('\\', Path.DirectorySeparatorChar));
        return new ArcFile(File.ReadAllBytes(path));
    }

    private static ArrangeFile ReadTable(ArcFile arc, string path) =>
        new(arc.GetFileData(LocTbl.WithExtension(path)).ToArray());

    private static RoomCollision ReadRoomCollision(string room)
    {
        var path = Path.Combine(Re0FactAttribute.GameDirectory!, "nativePC", RoomCollision.GetSceneArcRelativePath(room));
        return RoomCollision.FromSceneArc(new ArcFile(File.ReadAllBytes(path)), room);
    }

    /// <summary>
    /// data/enemies.json is up to date with loctbl0100 and scene collision clearance, and Easy and Hard
    /// have the same enemy records at the same entry indices (so the Normal edits apply to them too).
    /// </summary>
    [Re0Fact]
    public void EmbeddedTable_MatchesGame()
    {
        var arc = ReadLocTblArc();
        var collisions = new Dictionary<string, RoomCollision>(StringComparer.OrdinalIgnoreCase);
        RoomCollision GetCollision(string room) =>
            collisions.TryGetValue(room, out var cached) ? cached : collisions[room] = ReadRoomCollision(room);

        var embedded = EnemyTable.LoadEmbedded().Records;
        foreach (var path in LocTbl.Campaign)
        {
            var game = EnemyTable.FromArrangeFile(ReadTable(arc, path), GetCollision).Records;
            Assert.Equal(embedded.Length, game.Length);
            for (var i = 0; i < game.Length; i++)
            {
                var (a, b) = (embedded[i], game[i]);
                Assert.Equal(a with { Position = default, Clearance = default }, b with { Position = default, Clearance = default });
                Assert.True((a.Position - b.Position).Length() < 0.1f, $"{path} {b}: position differs");
                Assert.True(a.Clearance.HasValue && b.Clearance.HasValue, $"{path} {b}: missing clearance");
                if (path == LocTbl.Normal)
                    Assert.True(a.Clearance == b.Clearance, $"{path} {b}: clearance differs ({a.Clearance} vs {b.Clearance})");
                else
                    Assert.True(MathF.Abs(a.Clearance.Value - b.Clearance.Value) < 0.1f, $"{path} {b}: clearance differs ({a.Clearance} vs {b.Clearance})");
            }
        }
    }

    /// <summary>
    /// Checks <c>&lt;room&gt;a.sbc</c> wide-enemy clearances against #82 tight spots, #60 in-game open rooms,
    /// and all vanilla Hunter / Plague Crawler spawns.
    /// </summary>
    [Re0Fact]
    public void WideClearance_MatchesGameCollision()
    {
        var arc = ReadLocTblArc();
        var collisions = new Dictionary<string, RoomCollision>(StringComparer.OrdinalIgnoreCase);
        var table = EnemyTable.FromArrangeFile(
            ReadTable(arc, LocTbl.Normal),
            room => collisions.TryGetValue(room, out var cached) ? cached : collisions[room] = ReadRoomCollision(room));

        float Clearance(string room, int entry) =>
            table.Records.Single(x => x.Room == room && x.EntryIndex == entry).Clearance!.Value;

        Assert.Equal(40f, Clearance("pl05", 0));
        Assert.Equal(40f, Clearance("pl05", 1));
        Assert.True(Clearance("pl05", 2) >= 85f);

        Assert.Equal(0f, Clearance("ch09", 1));
        Assert.Equal(0f, Clearance("dm01", 1));
        Assert.Equal(0f, Clearance("pl02", 1));
        Assert.Equal(0f, Clearance("pl03", 5));
        Assert.True(Clearance("pl02", 0) < EnemyTypes.WideClearance);
        Assert.True(Clearance("sh05", 2) < EnemyTypes.WideClearance);

        foreach (var (room, entry) in new[]
        {
            ("sh14", 0), ("sh14", 1), ("sh14", 2), ("sh14", 3),
            ("sh19", 0), ("sh19", 1),
            ("dm06", 0), ("dm06", 1),
            ("ch07", 0), ("ch07", 1),
            ("ch08", 0), ("ch08", 1), ("ch08", 2),
            ("ch00", 5), ("ch00", 6), ("ch00", 7),
        })
        {
            Assert.True(Clearance(room, entry) >= EnemyTypes.WideClearance, $"{room}/{entry} should have wide clearance");
        }

        var vanillaWide = table.Records.Where(r => r.Type is ArrangeEntityType.Hunter or ArrangeEntityType.PlagueCrawler);
        Assert.All(vanillaWide, r => Assert.True(EnemyTypes.HasWideClearance(r), $"{r}: vanilla wide clearance {r.Clearance} < {EnemyTypes.WideClearance}"));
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
        config[EnemyRandomizerOptions.DifficultyKey] = nameof(EnemyDifficulty.Medium);

        // A rebuild without edits is byte identical.
        foreach (var path in LocTbl.Campaign)
        {
            var table = ReadTable(arc, path);
            Assert.Equal(table.Data.ToArray(), table.ToBuilder().ToArrangeFile().Data.ToArray());
        }

        for (var seed = 0; seed < 10; seed++)
        {
            var edits = new EnemyRandomizer().Randomize(EnemyTable.LoadEmbedded(), map, config, new Rng(seed));
            Assert.NotEmpty(edits);

            var arcBuilder = arc.ToBuilder();
            foreach (var path in LocTbl.Campaign)
            {
                var builder = ReadTable(arc, path).ToBuilder();
                builder.Apply(edits);
                arcBuilder.Replace(LocTbl.WithExtension(path), builder.ToArrangeFile().Data);
            }

            var rebuilt = new ArcFile(arcBuilder.ToArcFile().Data.ToArray());
            Assert.Equal(arc.Entries.Select(x => x.Path), rebuilt.Entries.Select(x => x.Path));
            foreach (var path in LocTbl.Campaign)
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

    /// <summary>
    /// Verifies across seeds 0..19 with the default config (families always mix) that script-coupled
    /// enemy records in loctbl0100 (including dm0a Hunters 0x2F and pl14 Plague Crawlers 0x2C) stay
    /// byte-identical.
    /// </summary>
    [Re0Fact]
    public void ScriptCoupledRecords_UnchangedInGameLocTbl()
    {
        var arc = ReadLocTblArc();
        var map = Map.LoadEmbedded();
        var config = Re0ConfigurationDefinition.Create(map).GetDefault();

        var vanillaFile = ReadTable(arc, LocTbl.Normal);
        var vanillaTable = EnemyTable.FromArrangeFile(vanillaFile);
        var dm0aRoomId = (ushort)RoomIds.GetIndex("dm0a");
        var pl14RoomId = (ushort)RoomIds.GetIndex("pl14");

        var vanillaDm0a = vanillaFile.GetEntries(dm0aRoomId);
        var vanillaPl14 = vanillaFile.GetEntries(pl14RoomId);
        Assert.Equal(ArrangeEntityType.Hunter, vanillaDm0a[0].EntityType);
        Assert.Equal(ArrangeEntityType.Hunter, vanillaDm0a[1].EntityType);
        Assert.Equal(ArrangeEntityType.PlagueCrawler, vanillaPl14[0].EntityType);
        Assert.Equal(ArrangeEntityType.PlagueCrawler, vanillaPl14[1].EntityType);

        var randomizer = new EnemyRandomizer();
        for (var seed = 0; seed < 20; seed++)
        {
            var edits = randomizer.Randomize(vanillaTable, map, config, new Rng(seed));
            Assert.NotEmpty(edits);

            var builder = vanillaFile.ToBuilder();
            builder.Apply(edits);
            var afterFile = builder.ToArrangeFile();

            var afterDm0a = afterFile.GetEntries(dm0aRoomId);
            Assert.Equal(ArrangeEntityType.Hunter, afterDm0a[0].EntityType);
            Assert.Equal(ArrangeEntityType.Hunter, afterDm0a[1].EntityType);
            Assert.True(vanillaDm0a[0].Data.Span.SequenceEqual(afterDm0a[0].Data.Span));
            Assert.True(vanillaDm0a[1].Data.Span.SequenceEqual(afterDm0a[1].Data.Span));

            var afterPl14 = afterFile.GetEntries(pl14RoomId);
            Assert.Equal(ArrangeEntityType.PlagueCrawler, afterPl14[0].EntityType);
            Assert.Equal(ArrangeEntityType.PlagueCrawler, afterPl14[1].EntityType);
            Assert.True(vanillaPl14[0].Data.Span.SequenceEqual(afterPl14[0].Data.Span));
            Assert.True(vanillaPl14[1].Data.Span.SequenceEqual(afterPl14[1].Data.Span));

            foreach (var check in ArrangeEnemyInfo.ScriptChecks)
            {
                var beforeEntries = vanillaFile.GetEntries(check.CanonicalRoomId);
                var afterEntries = afterFile.GetEntries(check.CanonicalRoomId);
                Assert.Equal(beforeEntries.Count, afterEntries.Count);

                var matched = false;
                for (var i = 0; i < beforeEntries.Count; i++)
                {
                    var beforeEntry = beforeEntries[i];
                    if (beforeEntry.IsEnemy && check.Matches(beforeEntry.EntityType, beforeEntry.EnemySubId))
                    {
                        matched = true;
                        Assert.True(
                            beforeEntry.Data.Span.SequenceEqual(afterEntries[i].Data.Span),
                            $"seed {seed}: {check.RoomCode} entry[{i}] (0x{beforeEntry.EntityType:X2}) changed.");
                    }
                }
                Assert.True(matched, $"Expected matching enemy in canonical room {check.CanonicalRoomId} ({check.RoomCode}).");
            }
        }
    }
}
