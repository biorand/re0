using System.IO.Compression;
using System.Text;
using System.Text.Json.Nodes;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Mod;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;
using IntelOrca.Biohazard.Mt.Arc;
using IntelOrca.Biohazard.Mt.Arrange;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>
/// Mod builder tests on the real game data (<c>RE0_GAME_DIR</c>).
/// </summary>
public class ModBuilderTests
{
    private const int Seed = 35825;
    private static readonly string LocTblZipPath = ModBuilder.GetModPath(LocTbl.ArcPath);

    private static RandomizerOutput Randomize(int seed = Seed, string config = "{}") =>
        new Re0Randomizer().Randomize(
            new RandomizerInput { Seed = seed, Configuration = RandomizerConfiguration.FromJson(config) },
            // A fixed generation time: the log header has it (biorand/re0#147), and the zips are compared.
            new Re0RandomizerOptions { GameInputPath = GameData.RequiredDirectory, GeneratedAt = DateTimeOffset.UnixEpoch });

    private static Dictionary<string, byte[]> ReadZip(byte[] zip) => SeedZip.ReadZip(zip);

    private static Dictionary<string, byte[]> ReadMod(byte[] seedZip) => SeedZip.ReadMod(seedZip);

    private static ArcFile ReadVanillaArc() => new(File.ReadAllBytes(ModBuilder.GetNativePath(GameData.RequiredDirectory, LocTbl.ArcPath)));

    private static (ArcFile Vanilla, ArcFile Patched, Re0Generation Generation) Generate(int seed = Seed)
    {
        var output = Randomize(seed);
        var files = ReadMod(output.Assets.Single(x => x.FileName.EndsWith(".zip")).Data);
        var randomizer = new Re0Randomizer();
        var generation = Re0Generator.Generate(randomizer.Map, randomizer.DefaultConfiguration, seed);
        return (ReadVanillaArc(), new ArcFile(files[LocTblZipPath]), generation);
    }

    private static ArrangeFile GetTable(ArcFile arc, string table) => new(arc.GetFileData(LocTbl.WithExtension(table)));

    [Theory]
    [InlineData("enhanced-debug.ini")]
    [InlineData("ENHANCED-DEBUG.INI")]
    [InlineData("/enhanced-debug.ini")]
    [InlineData("./enhanced-debug.ini")]
    [InlineData("enhanced-debug.ini.")]
    [InlineData("enhanced-debug.ini ")]
    [InlineData("nativePC\\enhanced-debug.ini")]
    [InlineData("mods/enhanced-debug.ini/")]
    public void AddFile_RejectsDebugIni(string path)
    {
        Assert.Throws<ArgumentException>(() => new ModBuilder("unused").AddFile(path, []));
    }

    [Theory]
    [InlineData("enhanced-debug.ini.txt")]
    [InlineData("enhanced-debug.ini/readme.txt")]
    public void AddFile_AllowsOtherPaths(string path)
    {
        Assert.False(ModBuilder.IsDebugIni(path));
        new ModBuilder("unused").AddFile(path, []);
    }

    [LoaderFact]
    public void Zip_HasOnlyLoaderAndMod()
    {
        var builder = new ModBuilder("unused").AddFile(Re0Randomizer.LogFileName, [1]);
        var zip = builder.BuildZip();
        var files = ReadZip(zip);
        Assert.Equal([ModBuilder.LoaderFileName, ModBuilder.ModZipPath], files.Keys.Order(StringComparer.Ordinal));
        Assert.Equal(LoaderDll.GetBytes(), files[ModBuilder.LoaderFileName]);
        var mod = ReadZip(files[ModBuilder.ModZipPath]);
        Assert.Equal([Re0Randomizer.LogFileName], mod.Keys);
        Assert.DoesNotContain(mod.Keys, ModBuilder.IsDebugIni);

        // The mod is stored as is in the seed zip.
        using var archive = new ZipArchive(new MemoryStream(zip), ZipArchiveMode.Read);
        var modEntry = archive.GetEntry(ModBuilder.ModZipPath)!;
        Assert.Equal(modEntry.Length, modEntry.CompressedLength);
    }

    [Fact]
    public void ModZip_StoresArcsAndDeflatesTheRest()
    {
        // Arcs are stored, so the loader reads them in place (biorand/re0#178); other files are deflated.
        var arc = Enumerable.Range(0, 4096).Select(i => (byte)(i % 7)).ToArray();
        var text = Encoding.ASCII.GetBytes(string.Concat(Enumerable.Repeat("log line\n", 200)));
        var mod = new ModBuilder("unused")
            .AddFile("nativePC/arc/scene/tr05.arc", arc)
            .AddFile("nativePC/arc/ui/X.ARC", arc)
            .AddFile("log.txt", text)
            .AddFile("mod.ini", text)
            .BuildModZip();
        var methods = ReadZipMethods(mod);
        Assert.Equal(0, methods["nativePC/arc/scene/tr05.arc"]);
        Assert.Equal(0, methods["nativePC/arc/ui/X.ARC"]);
        Assert.Equal(8, methods["log.txt"]);
        Assert.Equal(8, methods["mod.ini"]);
        var files = ReadZip(mod);
        Assert.Equal(arc, files["nativePC/arc/scene/tr05.arc"]);
        Assert.Equal(text, files["log.txt"]);
    }

    /// <summary>The compression method of each entry, from the zip's central directory.</summary>
    private static Dictionary<string, int> ReadZipMethods(byte[] zip)
    {
        var end = zip.Length - 22;
        while (BitConverter.ToUInt32(zip, end) != 0x06054B50)
            end--;
        var count = BitConverter.ToUInt16(zip, end + 10);
        var pos = (int)BitConverter.ToUInt32(zip, end + 16);
        var result = new Dictionary<string, int>();
        for (var i = 0; i < count; i++)
        {
            Assert.Equal(0x02014B50u, BitConverter.ToUInt32(zip, pos));
            int nameLength = BitConverter.ToUInt16(zip, pos + 28);
            var name = Encoding.UTF8.GetString(zip, pos + 46, nameLength);
            result[name] = BitConverter.ToUInt16(zip, pos + 10);
            pos += 46 + nameLength + BitConverter.ToUInt16(zip, pos + 30) + BitConverter.ToUInt16(zip, pos + 32);
        }
        return result;
    }

    /// <summary>
    /// A profile saved when BioRand had item box options (<c>itembox/mode</c>, <c>itembox/list</c>,
    /// <c>itembox/allow-leave</c>) still makes a seed, the same as without them: the item box is the loader's now.
    /// </summary>
    [GameDataFact]
    public void Randomize_OldItemBoxKeys_AreIgnored()
    {
        var old = Randomize(config: """{"itembox/mode": "Box", "itembox/list": false, "itembox/allow-leave": true}""");
        var plain = Randomize();
        var oldFiles = ReadMod(old.Assets[0].Data);
        var plainFiles = ReadMod(plain.Assets[0].Data);
        Assert.Equal(plainFiles.Keys, oldFiles.Keys);
        Assert.Equal(plainFiles[Re0Randomizer.ModIniFileName], oldFiles[Re0Randomizer.ModIniFileName]);
        Assert.Equal(plainFiles[LocTblZipPath], oldFiles[LocTblZipPath]);
        Assert.Equal(plainFiles[Re0Randomizer.LogFileName], oldFiles[Re0Randomizer.LogFileName]);
        Assert.DoesNotContain("item_box", Encoding.ASCII.GetString(oldFiles[Re0Randomizer.ModIniFileName]));
        Assert.DoesNotContain(oldFiles.Keys, x => x.StartsWith("nativePC/id/", StringComparison.Ordinal) || x.Contains("/ia7f", StringComparison.Ordinal));
        // config.json keeps the profile as it was given.
        Assert.Contains("itembox/mode", Encoding.UTF8.GetString(oldFiles[Re0Randomizer.MetadataFileName]));
    }

    [GameDataFact]
    public void Zip_HasLoaderAndModWithGameFilesAndLogs()
    {
        var output = Randomize();
        Assert.Equal(["biorand-re0-35825.zip", "biorand-re0-35825-log.html"], output.Assets.Select(x => x.FileName));

        // The seed zip: only the loader and the mod.
        var seed = ReadZip(output.Assets[0].Data);
        Assert.Equal([ModBuilder.LoaderFileName, ModBuilder.ModZipPath], seed.Keys.Order(StringComparer.Ordinal));
        Assert.Equal(LoaderDll.GetBytes(), seed[ModBuilder.LoaderFileName]);

        // The mod: game files under nativePC/, the seed's files at its root.
        var files = ReadZip(seed[ModBuilder.ModZipPath]);
        Assert.Equal(
            new[] { "nativePC/arc/arrange/loctbl.arc", "config.json", "log.txt", "mod.ini" }.Order(StringComparer.Ordinal),
            files.Keys.Order(StringComparer.Ordinal));
        Assert.Equal("nativePC/arc/arrange/loctbl.arc", LocTblZipPath);
        Assert.Contains("seed 35825", Encoding.UTF8.GetString(files[Re0Randomizer.LogFileName]));
        Assert.StartsWith("<!DOCTYPE html>", Encoding.UTF8.GetString(output.Assets[1].Data));
    }

    [GameDataFact]
    public void Zip_DoorRandomizer_HasStartInModIniAndSceneArcsInMod()
    {
        var output = Randomize(Seed, "{\"doors/randomize\": true}");
        var seed = ReadZip(output.Assets[0].Data);
        Assert.Equal([ModBuilder.LoaderFileName, ModBuilder.ModZipPath], seed.Keys.Order(StringComparer.Ordinal));
        var files = ReadZip(seed[ModBuilder.ModZipPath]);
        Assert.Contains("\nstart=", Encoding.ASCII.GetString(files["mod.ini"]));
        Assert.Contains(files.Keys, x => x.StartsWith("nativePC/arc/scene/", StringComparison.Ordinal) && x.EndsWith(".arc", StringComparison.Ordinal));
        Assert.All(files.Keys, x => Assert.True(
            x.StartsWith("nativePC/", StringComparison.Ordinal) || x is "mod.ini" or "patches.dat" or "config.json" or "log.txt", x));
    }

    [GameDataFact]
    public void PatchedTable_ReflectsEveryPlacement()
    {
        var (vanilla, patched, generation) = Generate();
        var map = new Re0Randomizer().Map;
        var vanillaTable = GetTable(vanilla, LocTbl.Normal);
        var table = GetTable(patched, LocTbl.Normal);

        var checkedCount = 0;
        foreach (var placement in generation.Placements)
        {
            var room = map.GetRoom(placement.Room)!;
            var location = room.Items.Single(x => x.Id == placement.LocationId);
            if (location.Id >= 100)
            {
                // Script pickups are not in the table and always keep their vanilla item.
                Assert.True(location.Fixed, placement.Location);
                Assert.Equal(location.Item, placement.ItemId);
                continue;
            }

            var roomId = RoomIds.GetIndex(room.GameId);
            var entry = table.GetEntries(roomId)[location.Id];
            var vanillaEntry = vanillaTable.GetEntries(roomId)[location.Id];
            Assert.True(vanillaEntry.IsItem, placement.Location);
            if (placement.IsEmpty)
            {
                Assert.Equal(0, entry.EntityType);
            }
            else
            {
                Assert.True(entry.IsItem, placement.Location);
                Assert.Equal(placement.ItemId, entry.ItemId);
                Assert.Equal(placement.Count, entry.Amount);
            }
            checkedCount++;
        }
        Assert.Equal(220, checkedCount);
        Assert.Contains(generation.Placements, x => !x.IsEmpty && map.GetRoom(x.Room)!.Items.Single(l => l.Id == x.LocationId).Item != x.ItemId);
    }

    [GameDataFact]
    public void PatchedTable_ChangesOnlyItemsAndEnemyEdits()
    {
        var (vanilla, patched, generation) = Generate();
        var vanillaTable = GetTable(vanilla, LocTbl.Normal);
        var table = GetTable(patched, LocTbl.Normal);
        var anyEmpty = generation.Placements.Any(x => x.IsEmpty);
        var enemyEdits = generation.Enemies.ToDictionary(x => (x.RoomId, x.EntryIndex));
        var map = new Re0Randomizer().Map;
        var fixedRecords = map.AllItemLocations
            .Where(x => x.Location.Fixed && x.Location.Id < 100)
            .Select(x => (RoomIds.GetIndex(x.Room.GameId), x.Location.Id))
            .ToHashSet();
        Assert.NotEmpty(fixedRecords);

        // Same layout: the record count and every record's position in the file are unchanged.
        Assert.Equal(vanillaTable.Data.Length, table.Data.Length);
        Assert.Equal(vanillaTable.Rooms.Select(x => (x.RoomId, x.Offset, x.Entries.Count)), table.Rooms.Select(x => (x.RoomId, x.Offset, x.Entries.Count)));
        Assert.Equal(vanillaTable.DemoRoomIds, table.DemoRoomIds);

        for (var r = 0; r < vanillaTable.Count; r++)
        {
            for (var i = 0; i < vanillaTable[r].Entries.Count; i++)
            {
                var before = vanillaTable[r].Entries[i].Data.ToArray();
                var after = table[r].Entries[i].Data.ToArray();
                if (enemyEdits.TryGetValue((vanillaTable[r].RoomId, i), out var enemy))
                {
                    // Enemy records: only type, state and param change, to the randomizer's values.
                    Assert.Equal(enemy.NewType, after[0]);
                    Assert.Equal(enemy.NewState, after[5]);
                    Assert.Equal(enemy.NewParam, BitConverter.ToUInt16(after, 6));
                    for (var b = 0; b < before.Length; b++)
                    {
                        if (b is not (0 or 5 or 6 or 7))
                            Assert.True(before[b] == after[b], $"enemy room {vanillaTable[r].RoomId} record {i} byte {b} changed");
                    }
                    continue;
                }
                if (before[0] != ArrangeEntityType.Item || fixedRecords.Contains((vanillaTable[r].RoomId, i)))
                {
                    // Non-item records and fixed locations (e.g. script-linked pickups) are untouched.
                    Assert.Equal(before, after);
                    continue;
                }
                // Item records: only the type (empty locations), item id and amount may change.
                for (var b = 0; b < before.Length; b++)
                {
                    if (b is 1 or 6 or 7 || (b == 0 && anyEmpty && after[0] == 0))
                        continue;
                    Assert.True(before[b] == after[b], $"room {vanillaTable[r].RoomId} record {i} byte {b} changed");
                }
            }
        }
    }

    [GameDataFact]
    public void PatchedArc_KeepsOtherTablesIdentical()
    {
        var (vanilla, patched, _) = Generate();
        Assert.Equal(vanilla.Count, patched.Count);
        for (var i = 0; i < vanilla.Count; i++)
        {
            Assert.Equal(vanilla[i].Path, patched[i].Path);
            Assert.Equal(vanilla[i].TypeHash, patched[i].TypeHash);
            if (string.Equals(vanilla[i].Path, LocTbl.Normal, StringComparison.OrdinalIgnoreCase))
                continue;
            // Not just the same contents: the original compressed stream is kept.
            Assert.Equal(vanilla.GetCompressedData(i).ToArray(), patched.GetCompressedData(i).ToArray());
            Assert.Equal(vanilla.GetFileData(i).ToArray(), patched.GetFileData(i).ToArray());
        }
    }

    [GameDataFact]
    public void SameSeedAndConfig_SameZip()
    {
        const string config = """{ "items/distribution/ammo/handgun": 0.5 }""";
        var a = Randomize(Seed, config).Assets[0].Data;
        var b = Randomize(Seed, config).Assets[0].Data;
        Assert.Equal(ReadZip(a).OrderBy(x => x.Key).Select(x => (x.Key, Convert.ToHexString(x.Value))), ReadZip(b).OrderBy(x => x.Key).Select(x => (x.Key, Convert.ToHexString(x.Value))));
        Assert.Equal(a, b);

        var other = ReadMod(Randomize(Seed + 1, config).Assets[0].Data);
        Assert.NotEqual(ReadMod(a)[LocTblZipPath], other[LocTblZipPath]);
    }

    [GameDataFact]
    public void TestOnlyRemoveEnemies_KeepsRecords()
    {
        var output = new Re0Randomizer().Randomize(
            new RandomizerInput { Seed = Seed },
            new Re0RandomizerOptions { GameInputPath = GameData.RequiredDirectory, TestOnlyRemoveEnemiesInRooms = ["tr06"] });
        var vanillaTable = GetTable(ReadVanillaArc(), LocTbl.Normal);
        var table = GetTable(new ArcFile(ReadMod(output.Assets[0].Data)[LocTblZipPath]), LocTbl.Normal);
        var before = vanillaTable.GetEntries(RoomIds.GetIndex("tr06"));
        var after = table.GetEntries(RoomIds.GetIndex("tr06"));
        Assert.Equal(before.Count, after.Count);
        Assert.Contains(before, x => x.IsEnemy);
        Assert.DoesNotContain(after, x => x.IsEnemy);
        Assert.Equal(vanillaTable.Data.Length, table.Data.Length);
    }

    [Fact]
    public void Randomize_RequiresGameDirectory()
    {
        Assert.Throws<RandomizerUserException>(() => new Re0Randomizer().Randomize(new RandomizerInput { Seed = 1 }));
    }

    [Fact]
    public void Randomize_FailsForMissingGameFiles()
    {
        var empty = Directory.CreateTempSubdirectory("biorand-re0-tests-");
        try
        {
            Assert.Throws<RandomizerUserException>(() => new Re0Randomizer().Randomize(
                new RandomizerInput { Seed = 1 },
                new Re0RandomizerOptions { GameInputPath = empty.FullName }));
        }
        finally
        {
            empty.Delete(recursive: true);
        }
    }

    [LoaderFact]
    public void Loader_IsEmbedded()
    {
        Assert.True(LoaderDll.IsAvailable, "src/BioRand.RE0/data/dinput8.dll was not embedded.");
        var dll = LoaderDll.GetBytes();
        Assert.Equal((byte)'M', dll[0]);
        Assert.Equal((byte)'Z', dll[1]);
    }

    [Fact]
    public void SpoilerLog_ListsEveryLocation()
    {
        var map = Mapping.Map.LoadEmbedded();
        var generation = Re0Generator.Generate(map, TestMaps.DefaultConfig(map), Seed);
        var html = SpoilerLogHtml.Create(map, Seed, generation, "test");
        Assert.Contains("<h2>Route</h2>", html);
        Assert.Contains("<h2>Key placements</h2>", html);
        foreach (var (room, location) in map.AllItemLocations)
            Assert.Contains($"<td>{System.Net.WebUtility.HtmlEncode(location.GetLocationId(room))}</td>", html);
        foreach (var key in generation.Keys.RouteOrder)
            Assert.Contains(System.Net.WebUtility.HtmlEncode(map.GetItem(key.ItemId)!.Name), html);
    }
    [Fact]
    public void SpoilerJson_MatchesTheEdits()
    {
        var map = Mapping.Map.LoadEmbedded();
        var generation = Re0Generator.Generate(map, TestMaps.DefaultConfig(map), Seed);
        var json = System.Text.Json.Nodes.JsonNode.Parse(SpoilerJson.Create(map, Seed, generation, "test"))!;
        Assert.Equal(Seed, (int)json["seed"]!);
        Assert.Equal(LocTbl.Normal, (string)json["table"]!);

        // Every location, addressed by game room and record index, as the item edits address it.
        var items = json["items"]!.AsArray();
        Assert.Equal(map.AllItemLocations.Count(), items.Count);
        var edits = ItemArrangeEdits.Create(map, generation.Placements)
            .ToDictionary(x => $"{RoomIds.GetCode(x.RoomId)}/{x.Index}");
        foreach (var item in items)
        {
            var key = $"{(string)item!["room"]!}/{(int)item["index"]!}";
            if ((bool)item["fixed"]! || (bool)item["script"]!)
            {
                Assert.False(edits.ContainsKey(key), key);
                continue;
            }
            var edit = edits[key];
            if ((bool)item["empty"]!)
            {
                Assert.Equal((byte)0, edit.EntityType);
            }
            else
            {
                Assert.Equal((byte)(int)item["item"]!, edit.SubType);
                Assert.Equal((ushort)(int)item["count"]!, edit.Amount);
            }
        }

        var enemies = json["enemies"]!.AsArray();
        Assert.Equal(generation.Enemies.Length, enemies.Count);
        foreach (var (node, edit) in enemies.Zip(generation.Enemies.OrderBy(x => x.RoomId).ThenBy(x => x.EntryIndex)))
        {
            Assert.Equal(edit.Room, (string)node!["room"]!);
            Assert.Equal(edit.EntryIndex, (int)node["index"]!);
            Assert.Equal(edit.NewType, (int)node["newType"]!);
            Assert.Equal(edit.NewState, (int)node["newState"]!);
            Assert.Equal(edit.NewParam, (int)node["newParam"]!);
        }

        Assert.Empty(json["doors"]!.AsArray());
    }

    [Theory]
    [InlineData(35825, 0.0)]
    [InlineData(7, 1.0)]
    public void SpoilerJson_DoorsMatchDoorChanges(int seed, double rooms)
    {
        var map = Mapping.Map.LoadEmbedded();
        var config = TestMaps.DefaultConfig(map) + RandomizerConfiguration.FromJson($$"""{"doors/randomize": true, "doors/rooms-percent": {{rooms * 100}}}""");
        var generation = Re0Generator.Generate(map, config, seed);
        Assert.NotEmpty(generation.Doors);

        var json = JsonNode.Parse(SpoilerJson.Create(map, seed, generation, "test"))!;
        var doors = json["doors"]!.AsArray();
        var expected = generation.Doors.OrderBy(x => x.Room, StringComparer.Ordinal).ThenBy(x => x.DoorId).ToArray();
        Assert.Equal(expected.Length, doors.Count);
        foreach (var (node, change) in doors.Zip(expected))
        {
            Assert.Equal(map.GetRoom(change.Room)?.GameId ?? change.Room, (string)node!["room"]!);
            Assert.Equal(change.DoorId, (int)node["door"]!);
            Assert.Equal(RoomIds.GetCode(change.OldTargetRoomId), (string)node["oldTarget"]!);
            Assert.Equal(change.OldTargetEntry, (int)node["oldTargetEntry"]!);
            Assert.Equal(change.IsSealed, (bool)node["sealed"]!);
            if (change.IsSealed)
            {
                Assert.Null(node["newTarget"]);
                Assert.Null(node["newTargetEntry"]);
            }
            else
            {
                Assert.Equal(RoomIds.GetCode(change.NewTargetRoomId), (string)node["newTarget"]!);
                Assert.Equal(change.NewTargetEntry, (int)node["newTargetEntry"]!);
            }
            Assert.Equal(change.Offsets.ToArray(), node["offsets"]!.AsArray().Select(x => (int)x!).ToArray());
        }

        // The start and the rooms of the seed are listed, and only their item locations.
        Assert.Equal(generation.DoorResult!.Start.Room, (string)json["start"]!["room"]!);
        Assert.Equal(generation.DoorResult.Rooms.ToArray(), json["rooms"]!.AsArray().Select(x => (string)x!).ToArray());
        Assert.All(json["items"]!.AsArray(), x => Assert.Contains(generation.Map.Rooms.Values, r => r.GameId == (string)x!["room"]!));
    }

    [Fact]
    public void SpoilerJson_DoorsOff_HasNoStartOrRooms()
    {
        var map = Mapping.Map.LoadEmbedded();
        var generation = Re0Generator.Generate(map, TestMaps.DefaultConfig(map), Seed);
        var json = JsonNode.Parse(SpoilerJson.Create(map, Seed, generation, "test"))!;
        Assert.Empty(json["doors"]!.AsArray());
        Assert.Null(json["start"]);
        Assert.Null(json["rooms"]);
    }
}
