using System.Buffers.Binary;
using System.IO.Compression;
using System.Text.Json.Nodes;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Mod;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

public class EnemyHealthTests
{
    private static readonly Map RealMap = Map.LoadEmbedded();

    private static RandomizerConfiguration Config(string json) =>
        TestMaps.DefaultConfig(RealMap) + RandomizerConfiguration.FromJson(json);

    [Fact]
    public void ConfigurationDefinition_HasHealthPageWithExpectedControls()
    {
        var definition = Re0ConfigurationDefinition.Create(RealMap);
        var page = Assert.Single(definition.Pages, p => p.Label == "Health");
        Assert.Equal(
            ["General", "Enemies", "Bosses"],
            page.Groups.Select(g => g.Label ?? "").ToArray());

        var general = page.Groups[0];
        Assert.Equal(2, general.Items.Count);
        Assert.All(general.Items, item =>
        {
            Assert.Equal("switch", item.Type);
            Assert.Equal(false, item.Default);
        });
        Assert.Equal(
            [EnemyHealthOptions.RandomizeEnemiesKey, EnemyHealthOptions.RandomizeBossesKey],
            general.Items.Select(x => x.Id ?? "").ToArray());

        var enemiesGroup = page.Groups[1];
        Assert.Equal(EnemyHealthTargets.Enemies.Length * 2, enemiesGroup.Items.Count);
        for (var i = 0; i < EnemyHealthTargets.Enemies.Length; i++)
        {
            var target = EnemyHealthTargets.Enemies[i];
            var minItem = enemiesGroup.Items[i * 2];
            var maxItem = enemiesGroup.Items[i * 2 + 1];

            Assert.Equal(target.MinConfigKey, minItem.Id);
            Assert.Equal($"{target.Name} - Min", minItem.Label);
            Assert.Equal("range", minItem.Type);
            Assert.Equal(EnemyHealthOptions.MinHp, minItem.Min);
            Assert.Equal(EnemyHealthOptions.EnemySliderMax, minItem.Max);
            Assert.Equal(1, minItem.Step);
            Assert.Equal(target.DefaultMinHp, minItem.Default);

            Assert.Equal(target.MaxConfigKey, maxItem.Id);
            Assert.Equal($"{target.Name} - Max", maxItem.Label);
            Assert.Equal("range", maxItem.Type);
            Assert.Equal(EnemyHealthOptions.MinHp, maxItem.Min);
            Assert.Equal(EnemyHealthOptions.EnemySliderMax, maxItem.Max);
            Assert.Equal(1, maxItem.Step);
            Assert.Equal(target.DefaultMaxHp, maxItem.Default);
        }

        var bossesGroup = page.Groups[2];
        Assert.Equal(EnemyHealthTargets.Bosses.Length * 2, bossesGroup.Items.Count);
        for (var i = 0; i < EnemyHealthTargets.Bosses.Length; i++)
        {
            var target = EnemyHealthTargets.Bosses[i];
            var minItem = bossesGroup.Items[i * 2];
            var maxItem = bossesGroup.Items[i * 2 + 1];

            Assert.Equal(target.MinConfigKey, minItem.Id);
            Assert.Equal($"{target.Name} - Min", minItem.Label);
            Assert.Equal("range", minItem.Type);
            Assert.Equal(EnemyHealthOptions.MinHp, minItem.Min);
            Assert.Equal(EnemyHealthOptions.BossSliderMax, minItem.Max);
            Assert.Equal(1, minItem.Step);
            Assert.Equal(target.DefaultMinHp, minItem.Default);

            Assert.Equal(target.MaxConfigKey, maxItem.Id);
            Assert.Equal($"{target.Name} - Max", maxItem.Label);
            Assert.Equal("range", maxItem.Type);
            Assert.Equal(EnemyHealthOptions.MinHp, maxItem.Min);
            Assert.Equal(EnemyHealthOptions.BossSliderMax, maxItem.Max);
            Assert.Equal(1, maxItem.Step);
            Assert.Equal(target.DefaultMaxHp, maxItem.Default);
        }

        var defaults = definition.GetDefault();
        Assert.Equal(false, defaults[EnemyHealthOptions.RandomizeEnemiesKey]);
        Assert.Equal(false, defaults[EnemyHealthOptions.RandomizeBossesKey]);
        Assert.Equal(85, defaults["health/enemy/min/zombie"]);
        Assert.Equal(118, defaults["health/enemy/max/zombie"]);
        Assert.Equal(30, defaults["health/enemy/min/cerberus"]);
        Assert.Equal(40, defaults["health/enemy/max/cerberus"]);
        Assert.Equal(1, defaults["health/enemy/min/crow"]);
        Assert.Equal(110, defaults["health/enemy/min/plague-crawler"]);
        Assert.Equal(150, defaults["health/enemy/max/plague-crawler"]);
        Assert.Equal(110, defaults["health/enemy/min/hunter"]);
        Assert.Equal(130, defaults["health/enemy/max/hunter"]);
        Assert.Equal(100, defaults["health/enemy/min/lurker"]);
        Assert.Equal(130, defaults["health/enemy/max/lurker"]);
        Assert.Equal(89, defaults["health/enemy/min/giant-spider"]);
        Assert.Equal(119, defaults["health/enemy/max/giant-spider"]);
        Assert.Equal(1, defaults["health/enemy/min/small-bat"]);
        Assert.Equal(100, defaults["health/enemy/min/eliminator"]);
        Assert.Equal(150, defaults["health/enemy/max/eliminator"]);
        Assert.Equal(1, defaults["health/enemy/min/leech"]);
        Assert.Equal(200, defaults["health/enemy/min/mimicry-marcus"]);
        Assert.Equal(300, defaults["health/enemy/max/mimicry-marcus"]);
        Assert.Equal(500, defaults["health/boss/min/stinger"]);
        Assert.Equal(600, defaults["health/boss/min/centurion"]);
        Assert.Equal(600, defaults["health/boss/min/infected-bat"]);
        Assert.Equal(300, defaults["health/boss/min/proto-tyrant-1"]);
        Assert.Equal(300, defaults["health/boss/min/proto-tyrant-2"]);
        Assert.Equal(500, defaults["health/boss/min/queen-leech-1"]);
        Assert.Equal(500, defaults["health/boss/min/queen-leech-2"]);
    }

    [Fact]
    public void DefaultConfig_EmitsZeroPatches_AndLeavesOutputsUnchanged()
    {
        var config = TestMaps.DefaultConfig(RealMap);
        var generation = Re0Generator.Generate(RealMap, config, 35825);
        Assert.Null(generation.Health);
        Assert.Empty(EnemyHealthPatches.Create(generation.Health));
        Assert.DoesNotContain("Health", generation.SpoilerLog, StringComparison.Ordinal);

        var html = SpoilerLogHtml.Create(RealMap, 35825, generation, "test");
        Assert.DoesNotContain("<h2>Health</h2>", html, StringComparison.Ordinal);

        var json = JsonNode.Parse(SpoilerJson.Create(RealMap, 35825, generation, "test"))!;
        Assert.Null(json["health"]);

        // enemies/difficulty keeps working identically when custom enemy HP is off, emitting 0 patches.
        var hardConfig = Config($$"""{"{{EnemyRandomizerOptions.DifficultyKey}}": "{{nameof(EnemyDifficulty.Hard)}}"}""");
        var hardGeneration = Re0Generator.Generate(RealMap, hardConfig, 35825);
        Assert.Null(hardGeneration.Health);
        Assert.Empty(EnemyHealthPatches.Create(hardGeneration.Health));
        Assert.Contains(hardGeneration.Enemies, e => e.NewParam is 0 or 2 && e.NewParam != e.OldParam);
    }

    [Fact]
    public void CustomHealth_DoesNotChangeDoorsKeysItemsOrEnemyPlacements()
    {
        var baseConfig = Config("""{"doors/randomize": true, "doors/rooms": 0.5}""");
        var healthConfig = baseConfig + RandomizerConfiguration.FromJson("""
        {
            "health/enemy/random": true,
            "health/boss/random": true,
            "health/enemy/min/zombie": 50,
            "health/enemy/max/zombie": 200,
            "health/boss/min/stinger": 250,
            "health/boss/max/stinger": 750
        }
        """);

        for (var seed = 0; seed < 10; seed++)
        {
            var a = Re0Generator.Generate(RealMap, baseConfig, seed);
            var b = Re0Generator.Generate(RealMap, healthConfig, seed);
            Assert.Equal(a.Doors.ToArray(), b.Doors.ToArray());
            Assert.Equal(a.Keys.Placements.ToArray(), b.Keys.Placements.ToArray());
            Assert.Equal(a.Placements.ToArray(), b.Placements.ToArray());
            Assert.Equal(a.Enemies.ToArray(), b.Enemies.ToArray());
            Assert.NotNull(b.Health);
        }
    }

    [Fact]
    public void CustomHealth_IsDeterministic_AndStageIsolated()
    {
        var bothConfig = Config("""
        {
            "health/enemy/random": true,
            "health/boss/random": true,
            "health/enemy/min/zombie": 40,
            "health/enemy/max/zombie": 220,
            "health/boss/min/proto-tyrant-1": 200,
            "health/boss/max/proto-tyrant-1": 900,
            "health/boss/min/proto-tyrant-2": 200,
            "health/boss/max/proto-tyrant-2": 900
        }
        """);

        var a = Re0Generator.Generate(RealMap, bothConfig, 4242);
        var b = Re0Generator.Generate(RealMap, bothConfig, 4242);
        Assert.Equal(a.Health!.Entries.Length, b.Health!.Entries.Length);
        Assert.Equal(EnemyHealthPatches.Create(a.Health).ToArray(), EnemyHealthPatches.Create(b.Health).ToArray());
        Assert.Equal(a.SpoilerLog, b.SpoilerLog);

        var otherSeed = Re0Generator.Generate(RealMap, bothConfig, 4243);
        Assert.NotEqual(EnemyHealthPatches.Create(a.Health).ToArray(), EnemyHealthPatches.Create(otherSeed.Health).ToArray());

        // Toggling enemy switch off must not affect boss rolls, and vice versa.
        var bossesOnly = Re0Generator.Generate(RealMap, bothConfig + RandomizerConfiguration.FromJson("""{"health/enemy/random": false}"""), 4242);
        var enemiesOnly = Re0Generator.Generate(RealMap, bothConfig + RandomizerConfiguration.FromJson("""{"health/boss/random": false}"""), 4242);

        Assert.Equal(
            a.Health.Entries.Where(x => x.IsBoss).Select(x => x.SingleRolled),
            bossesOnly.Health!.Entries.Select(x => x.SingleRolled));
        Assert.Equal(
            a.Health.Entries.Where(x => !x.IsBoss).SelectMany(x => x.RolledSlots),
            enemiesOnly.Health!.Entries.SelectMany(x => x.RolledSlots));
    }

    [Fact]
    public void SwappedMinMax_AndOutOfBounds_AreHandledSafely()
    {
        var config = Config("""
        {
            "health/enemy/random": true,
            "health/boss/random": true,
            "health/enemy/min/zombie": 250,
            "health/enemy/max/zombie": 120,
            "health/enemy/min/crow": -10,
            "health/enemy/max/crow": 0,
            "health/enemy/min/hunter": 40000,
            "health/enemy/max/hunter": 50000,
            "health/boss/min/stinger": 900.4,
            "health/boss/max/stinger": 700.6,
            "health/boss/min/queen-leech-2": 50000,
            "health/boss/max/queen-leech-2": 99999
        }
        """);

        var result = new EnemyHealthRandomizer().Randomize(config, new Rng(11), new Rng(22))!;
        var byKey = result.Entries.ToDictionary(x => x.Target.Key);

        var zombie = byKey["zombie"];
        Assert.Equal(120, zombie.ConfiguredMin);
        Assert.Equal(250, zombie.ConfiguredMax);
        Assert.All(zombie.RolledSlots, hp => Assert.InRange(hp, (ushort)120, (ushort)250));

        var crow = byKey["crow"];
        Assert.Equal(1, crow.ConfiguredMin);
        Assert.Equal(1, crow.ConfiguredMax);
        Assert.All(crow.RolledSlots, hp => Assert.Equal((ushort)1, hp));

        var hunter = byKey["hunter"];
        Assert.Equal(EnemyHealthOptions.MaxHp, hunter.ConfiguredMin);
        Assert.Equal(EnemyHealthOptions.MaxHp, hunter.ConfiguredMax);
        Assert.All(hunter.RolledSlots, hp => Assert.Equal((ushort)EnemyHealthOptions.MaxHp, hp));

        var stinger = byKey["stinger"];
        Assert.Equal(701, stinger.ConfiguredMin);
        Assert.Equal(900, stinger.ConfiguredMax);
        Assert.InRange(stinger.SingleRolled, (ushort)701, (ushort)900);

        var ql2 = byKey["queen-leech-2"];
        Assert.Equal(EnemyHealthOptions.MaxHp, ql2.ConfiguredMin);
        Assert.Equal(EnemyHealthOptions.MaxHp, ql2.ConfiguredMax);
        Assert.Equal((ushort)EnemyHealthOptions.MaxHp, ql2.SingleRolled);
    }

    [Fact]
    public void Patches_AreNonOverlapping_CoverAllTiers_AndRoundTrip()
    {
        // Enemies only: 11 .rdata patches, no .text patch.
        var enemiesConfig = Config("""
        {
            "health/enemy/random": true,
            "health/enemy/min/zombie": 50,
            "health/enemy/max/zombie": 180
        }
        """);
        var enemiesResult = new EnemyHealthRandomizer().Randomize(enemiesConfig, new Rng(101), new Rng(202))!;
        var enemyPatches = EnemyHealthPatches.Create(enemiesResult);
        Assert.Equal(11, enemyPatches.Length);
        Assert.DoesNotContain(enemyPatches, p => p.Address == EnemyHealthTargets.ProtoTyrantInitPatchAddress);
        Assert.Equal(enemyPatches.ToArray(), MemoryPatchFile.Read(MemoryPatchFile.Write(enemyPatches)).ToArray());

        // Bosses only: 1 .text patch + 7 .rdata patches = 8 patches.
        var bossesJson = """
        {
            "health/boss/random": true,
            "health/boss/min/proto-tyrant-1": 250,
            "health/boss/max/proto-tyrant-1": 600,
            "health/boss/min/proto-tyrant-2": 400,
            "health/boss/max/proto-tyrant-2": 800
        }
        """;
        var bossesConfig = Config(bossesJson);
        var bossesResult = new EnemyHealthRandomizer().Randomize(bossesConfig, new Rng(101), new Rng(202))!;
        var bossPatches = EnemyHealthPatches.Create(bossesResult);
        Assert.Equal(8, bossPatches.Length);
        var textPatch = Assert.Single(bossPatches, p => p.Address == EnemyHealthTargets.ProtoTyrantInitPatchAddress);
        Assert.Equal(31, textPatch.Size);
        Assert.Equal(EnemyHealthTargets.ProtoTyrantInitExpectedBytes.ToArray(), textPatch.ExpectedBytes.ToArray());
        Assert.Equal(EnemyHealthTargets.ProtoTyrantInitPatchedBytes.ToArray(), textPatch.Bytes.ToArray());
        Assert.Equal(bossPatches.ToArray(), MemoryPatchFile.Read(MemoryPatchFile.Write(bossPatches)).ToArray());

        // Both on: 19 non-overlapping patches covering every tier cleanly.
        var bothConfig = enemiesConfig + RandomizerConfiguration.FromJson(bossesJson);
        var bothResult = new EnemyHealthRandomizer().Randomize(bothConfig, new Rng(101), new Rng(202))!;
        var allPatches = EnemyHealthPatches.Create(bothResult);
        Assert.Equal(19, allPatches.Length);
        Assert.Equal(allPatches.ToArray(), MemoryPatchFile.Read(MemoryPatchFile.Write(allPatches)).ToArray());

        // Single patch on shared rows 0x00CBBC48 (Stinger / unused 0x32) and 0x00CBBDE8 (Leech 0x40..0x42).
        Assert.Single(allPatches, p => p.Address == 0x00CBBC48u);
        Assert.Single(allPatches, p => p.Address == 0x00CBBDE8u);

        // Multi-tier rows replicate the 16 rolled slots across every tier.
        foreach (var entry in bothResult.Entries)
        {
            var patch = Assert.Single(allPatches, p => p.Address == entry.Target.TableAddress);
            Assert.Equal(entry.Target.ByteSize, patch.Size);
            Assert.Equal(entry.Target.GetExpectedBytes(), patch.ExpectedBytes.ToArray());
            for (var tier = 0; tier < entry.Target.TierCount; tier++)
            {
                for (var slot = 0; slot < EnemyHealthTargets.SlotsPerTier; slot++)
                {
                    var actual = BinaryPrimitives.ReadUInt16LittleEndian(
                        patch.Bytes.AsSpan().Slice(tier * EnemyHealthTargets.BytesPerTier + slot * sizeof(ushort), sizeof(ushort)));
                    Assert.Equal(entry.RolledSlots[slot], actual);
                }
            }

            if (entry.IsBoss)
                Assert.All(entry.RolledSlots, hp => Assert.Equal(entry.SingleRolled, hp));
        }
    }

    [Fact]
    public void ProtoTyrantInitPatch_PreservesCallTargets()
    {
        const uint baseAddr = EnemyHealthTargets.ProtoTyrantInitPatchAddress;
        var orig = EnemyHealthTargets.ProtoTyrantInitExpectedBytes.AsSpan();
        var patched = EnemyHealthTargets.ProtoTyrantInitPatchedBytes.AsSpan();

        // Original layout: E8 at +2 -> 0x004CA860; E8 at +10 -> 0x00529310.
        Assert.Equal((byte)0xE8, orig[2]);
        Assert.Equal(0x004CA860u, baseAddr + 2u + 5u + unchecked((uint)BinaryPrimitives.ReadInt32LittleEndian(orig.Slice(3, 4))));
        Assert.Equal((byte)0xE8, orig[10]);
        Assert.Equal(0x00529310u, baseAddr + 10u + 5u + unchecked((uint)BinaryPrimitives.ReadInt32LittleEndian(orig.Slice(11, 4))));

        // Patched layout: +4 byte push dword ptr [esi+0x67A0], so E8 shifts to +6 and +14.
        Assert.Equal((byte)0xE8, patched[6]);
        Assert.Equal(0x004CA860u, baseAddr + 6u + 5u + unchecked((uint)BinaryPrimitives.ReadInt32LittleEndian(patched.Slice(7, 4))));
        Assert.Equal((byte)0xE8, patched[14]);
        Assert.Equal(0x00529310u, baseAddr + 14u + 5u + unchecked((uint)BinaryPrimitives.ReadInt32LittleEndian(patched.Slice(15, 4))));
    }

    [Fact]
    public void SpoilerOutputs_IncludeCustomHealthWhenEnabled()
    {
        const string enemiesJson = """{"health/enemy/random": true, "health/enemy/min/zombie": 70, "health/enemy/max/zombie": 140}""";
        const string bossesJson = """{"health/boss/random": true, "health/boss/min/stinger": 400, "health/boss/max/stinger": 650}""";
        var enemiesOnly = Config(enemiesJson);
        var bossesOnly = Config(bossesJson);
        var both = enemiesOnly + RandomizerConfiguration.FromJson(bossesJson);

        var genEnemies = Re0Generator.Generate(RealMap, enemiesOnly, 555);
        Assert.Contains("Health", genEnemies.SpoilerLog);
        Assert.Contains("Enemies", genEnemies.SpoilerLog);
        Assert.DoesNotContain("Proto-Tyrant (1st):", genEnemies.SpoilerLog);
        var htmlEnemies = SpoilerLogHtml.Create(RealMap, 555, genEnemies, "test");
        Assert.Contains("<h2>Health</h2>", htmlEnemies);
        Assert.Contains("Zombie", htmlEnemies);
        Assert.DoesNotContain("Proto-Tyrant (1st)", htmlEnemies);
        var jsonEnemies = JsonNode.Parse(SpoilerJson.Create(RealMap, 555, genEnemies, "test"))!;
        Assert.True((bool)jsonEnemies["health"]!["enemies"]!);
        Assert.False((bool)jsonEnemies["health"]!["bosses"]!);
        Assert.Equal(11, jsonEnemies["health"]!["entries"]!.AsArray().Count);

        var genBosses = Re0Generator.Generate(RealMap, bossesOnly, 555);
        Assert.Contains("Health", genBosses.SpoilerLog);
        Assert.Contains("Stinger:", genBosses.SpoilerLog);
        Assert.DoesNotContain("Zombie:", genBosses.SpoilerLog);
        var jsonBosses = JsonNode.Parse(SpoilerJson.Create(RealMap, 555, genBosses, "test"))!;
        Assert.False((bool)jsonBosses["health"]!["enemies"]!);
        Assert.True((bool)jsonBosses["health"]!["bosses"]!);
        Assert.Equal(7, jsonBosses["health"]!["entries"]!.AsArray().Count);

        var genBoth = Re0Generator.Generate(RealMap, both, 555);
        var htmlBoth = SpoilerLogHtml.Create(RealMap, 555, genBoth, "test");
        Assert.Contains("Queen Leech (Form 2)", htmlBoth);
        Assert.Contains("Mimicry Marcus", htmlBoth);

        var jsonBoth = JsonNode.Parse(SpoilerJson.Create(RealMap, 555, genBoth, "test"))!;
        var patchesByAddr = EnemyHealthPatches.Create(genBoth.Health)
            .ToDictionary(p => $"0x{p.Address:X8}", StringComparer.Ordinal);
        foreach (var entryNode in jsonBoth["health"]!["entries"]!.AsArray())
        {
            var addr = (string)entryNode!["address"]!;
            var patch = patchesByAddr[addr];
            var firstSlot = BinaryPrimitives.ReadUInt16LittleEndian(patch.Bytes.AsSpan(0, 2));
            Assert.Equal((int)entryNode["min"]!, (int)firstSlot);
            if ((bool)entryNode["boss"]!)
            {
                Assert.Equal((int)entryNode["hp"]!, (int)firstSlot);
                Assert.Null(entryNode["slots"]);
            }
            else
            {
                var slots = entryNode["slots"]!.AsArray().Select(s => (ushort)(int)s!).ToArray();
                Assert.Equal(16, slots.Length);
                Assert.Equal(slots[0], firstSlot);
            }
        }
    }

    [LoaderFact]
    public void ModBuilder_WritesPatchesDatOnlyWhenCustomHealthEnabled()
    {
        var defaultGen = Re0Generator.Generate(RealMap, TestMaps.DefaultConfig(RealMap), 100);
        var defaultBuilder = new ModBuilder("unused");
        defaultBuilder.MemoryPatches.AddRange(EnemyHealthPatches.Create(defaultGen.Health));
        Assert.DoesNotContain(MemoryPatchFile.ModPath, defaultBuilder.BuildFiles().Keys);

        var customConfig = Config("""{"health/enemy/random": true, "health/boss/random": true}""");
        var customGen = Re0Generator.Generate(RealMap, customConfig, 100);
        var customPatches = EnemyHealthPatches.Create(customGen.Health);
        var customBuilder = new ModBuilder("unused");
        customBuilder.MemoryPatches.AddRange(customPatches);

        var zipBytes = customBuilder.BuildZip();
        using var archive = new ZipArchive(new MemoryStream(zipBytes), ZipArchiveMode.Read);
        var entry = archive.GetEntry(MemoryPatchFile.ModPath);
        Assert.NotNull(entry);
        using var stream = entry.Open();
        Assert.Equal(customPatches.ToArray(), MemoryPatchFile.Read(stream).ToArray());
    }
}
