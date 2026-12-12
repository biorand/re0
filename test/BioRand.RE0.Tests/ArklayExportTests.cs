using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;
using System.Xml.Linq;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Rooms;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>Skipped where the process cannot create directory symbolic links (Windows without Developer Mode or admin rights).</summary>
public sealed class SymlinkFactAttribute : FactAttribute
{
    public SymlinkFactAttribute()
    {
        var dir = Path.Combine(Path.GetTempPath(), "biorand-re0-probe-" + Guid.NewGuid().ToString("N"));
        try
        {
            Directory.CreateDirectory(dir);
            Directory.CreateSymbolicLink(Path.Combine(dir, "link"), dir);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or PlatformNotSupportedException)
        {
            Skip = "Directory symbolic links cannot be created here.";
        }
        finally
        {
            try { Directory.Delete(dir, recursive: true); } catch (IOException) { }
        }
    }
}

/// <summary>Skipped on case-insensitive filesystems, which cannot hold two spellings of one directory.</summary>
public sealed class CaseSensitiveFileSystemFactAttribute : FactAttribute
{
    public CaseSensitiveFileSystemFactAttribute()
    {
        var dir = Path.Combine(Path.GetTempPath(), "biorand-re0-probe-" + Guid.NewGuid().ToString("N"));
        try
        {
            Directory.CreateDirectory(dir);
            File.WriteAllText(Path.Combine(dir, "a"), "");
            if (File.Exists(Path.Combine(dir, "A")))
                Skip = "The temp filesystem is case-insensitive.";
        }
        finally
        {
            try { Directory.Delete(dir, recursive: true); } catch (IOException) { }
        }
    }
}

public sealed partial class ArklayExportTests
{
    private static readonly Map RealMap = Map.LoadEmbedded();
    private static readonly Lazy<ArklayExportBundle> Bundle = new(() => ArklayExporter.Generate(RealMap, RoomsDirectory()));

    private static readonly Dictionary<string, string[]> AllowedAttributes = new()
    {
        ["map"] = [],
        ["begin-end"] = ["start", "end"],
        ["items"] = [],
        ["random"] = [],
        ["room"] = ["key", "name", "tags", "player"],
        ["door"] = ["id", "name", "target", "kind", "randomize", "requires"],
        ["flag"] = ["name", "requires"],
        ["item"] = ["id", "type", "amount", "group", "name", "requires", "optional", "kind", "max", "ammo"],
    };

    private static readonly Dictionary<string, string[]> AllowedChildren = new()
    {
        ["map"] = ["begin-end", "items"],
        ["items"] = ["item"],
        ["random"] = ["room"],
        ["room"] = ["door", "flag", "item"],
    };

    [GeneratedRegex(@"^(item\(\d{1,3}\)|flag\([^()\s]+\)|room\([^()\s]+\))$")]
    private static partial Regex ArklayAtom();

    [GeneratedRegex(@"^[0-9A-F]{2}-[0-9A-F]{2}(/[A-Z0-9-]+)?$")]
    private static partial Regex ArklayRoomKey();

    [Theory]
    [InlineData("tr05", "01-05")]
    [InlineData("tr0c", "01-0C")]
    [InlineData("sh31", "02-31")]
    [InlineData("dm0b", "03-0B")]
    [InlineData("ch20", "04-20")]
    [InlineData("bt04", "05-04")]
    [InlineData("pl21", "06-21")]
    public void SceneToLongId_UsesStageNumberAndRoomByte(string scene, string longId)
    {
        Assert.Equal(longId, ArklayIds.SceneToLongId(scene));
        Assert.Equal(scene, ArklayIds.LongIdToScene(longId));
    }

    [Fact]
    public void SceneToLongId_RoundTripsEveryGameplayRoom()
    {
        var longIds = new HashSet<string>(StringComparer.Ordinal);
        for (var index = 0; index < RoomIds.GameplayRoomCount; index++)
        {
            var scene = RoomIds.GetCode(index);
            var longId = ArklayIds.SceneToLongId(scene);
            Assert.True(longIds.Add(longId), $"{scene} -> {longId} is not unique");
            Assert.Equal(scene, ArklayIds.LongIdToScene(longId));
        }
    }

    [Theory]
    [InlineData("xx05")]
    [InlineData("tr5")]
    [InlineData("trzz")]
    public void SceneToLongId_RejectsNonScenes(string scene) =>
        Assert.Throws<ArgumentException>(() => ArklayIds.SceneToLongId(scene));

    [Theory]
    [InlineData("00-05")]
    [InlineData("07-05")]
    [InlineData("105")]
    [InlineData("01_05")]
    public void LongIdToScene_RejectsNonRe0Ids(string longId) =>
        Assert.Throws<ArgumentException>(() => ArklayIds.LongIdToScene(longId));

    [Fact]
    public void RoomKeys_RoundTripEveryMapRoom()
    {
        var keys = new ArklayRoomKeys(RealMap);
        var seen = new HashSet<string>(StringComparer.Ordinal);
        foreach (var room in RealMap.Rooms.Values)
        {
            var arklayKey = keys.ToArklay(room.Key);
            Assert.Matches(ArklayRoomKey(), arklayKey);
            Assert.True(seen.Add(arklayKey), $"{room.Key} -> {arklayKey} is not unique");
            Assert.Equal(room.Key, keys.ToMap(arklayKey));
            Assert.Equal(ArklayIds.SceneToLongId(room.GameId).ToLowerInvariant(), ArklayIds.DirectoryOf(arklayKey));
            Assert.Equal(room.Key == room.GameId, !arklayKey.Contains('/'));
        }
        Assert.Equal(RealMap.Rooms.Count, seen.Count);
    }

    [Theory]
    [InlineData("tr05", "01-05")]
    [InlineData("tr0c-west", "01-0C/WEST")]
    [InlineData("sh09-1f", "02-09/1F")]
    [InlineData("pl0e-solo", "06-0E/SOLO")]
    [InlineData("cable-car-billy", "04-03/CABLE-CAR-BILLY")]
    public void RoomKeys_MapLogicalRoomsToParts(string mapKey, string arklayKey)
    {
        var keys = new ArklayRoomKeys(RealMap);
        Assert.Equal(arklayKey, keys.ToArklay(mapKey));
        Assert.Equal(mapKey, keys.ToMap(arklayKey));
    }

    [Fact]
    public void Players_MapRebeccaToJillAndBillyToChris()
    {
        Assert.Equal("jill", ArklayIds.PlayerOf(Characters.Rebecca));
        Assert.Equal("chris", ArklayIds.PlayerOf(Characters.Billy));
        foreach (var character in Characters.All)
            Assert.Equal(character, ArklayIds.CharacterOf(ArklayIds.PlayerOf(character)));
    }

    [Fact]
    public void Export_IsDeterministic()
    {
        var first = ArklayExporter.Generate(RealMap, RoomsDirectory());
        var second = ArklayExporter.Generate(Map.LoadEmbedded(), RoomsDirectory());
        Assert.Equal(first.Files.Select(f => f.Path), second.Files.Select(f => f.Path));
        foreach (var ((_, a), (_, b)) in first.Files.Zip(second.Files))
            Assert.Equal(a, b);
        Assert.Equal(first.Files.Select(f => f.Path).Order(StringComparer.Ordinal), first.Files.Select(f => f.Path));
    }

    [Fact]
    public void WriteOutput_ThenCheckOutput_IsByteIdenticalAndRemovesStaleRooms()
    {
        var bundle = Bundle.Value;
        var outDir = Path.Combine(Path.GetTempPath(), "biorand-re0-arklay-" + Guid.NewGuid().ToString("N"));
        try
        {
            var stale = Path.Combine(outDir, ArklayExporter.RoomFile("09-40"));
            Directory.CreateDirectory(Path.GetDirectoryName(stale)!);
            File.WriteAllText(stale, "<random/>");
            Assert.Contains(ArklayExporter.CheckOutput(bundle, outDir), m => m.StartsWith("Unexpected", StringComparison.Ordinal));

            ArklayExporter.WriteOutput(bundle, outDir);
            Assert.Empty(ArklayExporter.CheckOutput(bundle, outDir));
            Assert.False(File.Exists(stale));

            File.AppendAllText(Path.Combine(outDir, ArklayExporter.MapFile), " ");
            Assert.Single(ArklayExporter.CheckOutput(bundle, outDir));
        }
        finally
        {
            if (Directory.Exists(outDir))
                Directory.Delete(outDir, recursive: true);
        }
    }

    [SymlinkFact]
    public void WriteOutput_DoesNotDeleteThroughDirectoryLinks()
    {
        var bundle = Bundle.Value;
        var tempDir = Path.Combine(Path.GetTempPath(), "biorand-re0-arklay-" + Guid.NewGuid().ToString("N"));
        var outDir = Path.Combine(tempDir, "out");
        var outside = Path.Combine(tempDir, "outside");
        var link = Path.Combine(outDir, ArklayExporter.RoomRoot, "linked");
        try
        {
            ArklayExporter.WriteOutput(bundle, outDir);
            Directory.CreateDirectory(outside);
            var external = Path.Combine(outside, "random.xml");
            File.WriteAllText(external, "<random/>");
            Directory.CreateSymbolicLink(link, outside);

            Assert.Empty(ArklayExporter.CheckOutput(bundle, outDir));
            ArklayExporter.WriteOutput(bundle, outDir);
            Assert.True(File.Exists(external));
        }
        finally
        {
            if (Directory.Exists(link))
                Directory.Delete(link);
            if (Directory.Exists(tempDir))
                Directory.Delete(tempDir, recursive: true);
        }
    }

    [Fact]
    public void CheckOutput_RejectsEncodingOnlyChange()
    {
        var bundle = Bundle.Value;
        var outDir = Path.Combine(Path.GetTempPath(), "biorand-re0-arklay-" + Guid.NewGuid().ToString("N"));
        try
        {
            ArklayExporter.WriteOutput(bundle, outDir);
            var mapFile = Path.Combine(outDir, ArklayExporter.MapFile);
            File.WriteAllText(mapFile, bundle.GetFile(ArklayExporter.MapFile), Encoding.Unicode);

            Assert.StartsWith("Differs", Assert.Single(ArklayExporter.CheckOutput(bundle, outDir)));
        }
        finally
        {
            if (Directory.Exists(outDir))
                Directory.Delete(outDir, recursive: true);
        }
    }

    [CaseSensitiveFileSystemFact]
    public void WriteOutput_RemovesCaseOnlyDuplicateRoomDirectory()
    {
        var bundle = Bundle.Value;
        var outDir = Path.Combine(Path.GetTempPath(), "biorand-re0-arklay-" + Guid.NewGuid().ToString("N"));
        try
        {
            ArklayExporter.WriteOutput(bundle, outDir);
            var canonical = Path.Combine(outDir, ArklayExporter.RoomFile("01-0c"));
            var duplicate = Path.Combine(outDir, ArklayExporter.RoomFile("01-0C"));
            Directory.CreateDirectory(Path.GetDirectoryName(duplicate)!);
            File.Copy(canonical, duplicate);
            Assert.StartsWith("Unexpected", Assert.Single(ArklayExporter.CheckOutput(bundle, outDir)));

            ArklayExporter.WriteOutput(bundle, outDir);
            Assert.False(Directory.Exists(Path.GetDirectoryName(duplicate)));
            Assert.True(File.Exists(canonical));
            Assert.Empty(ArklayExporter.CheckOutput(bundle, outDir));
        }
        finally
        {
            if (Directory.Exists(outDir))
                Directory.Delete(outDir, recursive: true);
        }
    }

    [Fact]
    public void Export_WritesPackLayout()
    {
        var paths = Bundle.Value.Files.Select(f => f.Path).ToArray();
        Assert.Contains(ArklayExporter.MapFile, paths);
        Assert.Contains(ArklayExporter.SidecarFile, paths);
        var roomFiles = paths.Where(p => p.StartsWith(ArklayExporter.RoomRoot, StringComparison.Ordinal)).ToArray();
        var expectedDirs = RealMap.Rooms.Values
            .Select(r => ArklayIds.SceneToLongId(r.GameId).ToLowerInvariant())
            .Distinct()
            .Order(StringComparer.Ordinal)
            .Select(ArklayExporter.RoomFile);
        Assert.Equal(expectedDirs, roomFiles);
        Assert.Equal(paths.Length, roomFiles.Length + 2);
        Assert.All(paths, p => Assert.DoesNotContain('\\', p));
    }

    [Fact]
    public void Export_MatchesArklaySchema()
    {
        foreach (var (path, content) in Bundle.Value.Files.Where(f => f.Path.EndsWith(".xml", StringComparison.Ordinal)))
        {
            Assert.StartsWith("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n", content);
            Assert.DoesNotContain("<!--", content);
            Assert.DoesNotContain('\r', content);
            var doc = XDocument.Parse(content);
            Assert.Equal(path == ArklayExporter.MapFile ? "map" : "random", doc.Root!.Name.LocalName);
            foreach (var element in doc.Root.DescendantsAndSelf())
            {
                var name = element.Name.LocalName;
                Assert.True(AllowedAttributes.ContainsKey(name), $"{path}: unexpected <{name}>");
                foreach (var attribute in element.Attributes())
                    Assert.Contains(attribute.Name.LocalName, AllowedAttributes[name]);
                foreach (var child in element.Elements())
                    Assert.Contains(child.Name.LocalName, AllowedChildren.GetValueOrDefault(name, []));
                Assert.True(element.Nodes().All(n => n is XElement), $"{path}: <{name}> holds text");
                AssertAttributeValues(path, element);
            }
            if (path != ArklayExporter.MapFile)
            {
                var directory = path[ArklayExporter.RoomRoot.Length..^"/random.xml".Length];
                Assert.All(doc.Root.Elements("room"), room => Assert.Equal(directory, ArklayIds.DirectoryOf((string)room.Attribute("key")!)));
            }
        }
    }

    [Fact]
    public void Export_MapXmlHoldsBeginEndAndEveryItem()
    {
        var keys = new ArklayRoomKeys(RealMap);
        var map = XDocument.Parse(Bundle.Value.GetFile(ArklayExporter.MapFile)).Root!;
        var beginEnd = map.Element("begin-end")!;
        Assert.Equal(keys.ToArklay(RealMap.BeginRoom!.Key), (string?)beginEnd.Attribute("start"));
        Assert.Equal(keys.ToArklay(RealMap.EndRoom!.Key), (string?)beginEnd.Attribute("end"));
        var items = map.Element("items")!.Elements("item").ToArray();
        Assert.Equal(RealMap.Items.Keys.Order(), items.Select(i => (int)i.Attribute("id")!));
        foreach (var element in items)
        {
            var item = RealMap.Items[(int)element.Attribute("id")!];
            Assert.Equal(item.Name, (string?)element.Attribute("name"));
            Assert.Equal(item.Kind, (string?)element.Attribute("kind"));
            Assert.Equal(item.Max, (int)element.Attribute("max")!);
            Assert.Equal(item.Ammo ?? [], ((string?)element.Attribute("ammo"))?.Split(' ').Select(int.Parse).ToArray() ?? []);
        }
    }

    [Fact]
    public void Export_RepresentsEveryRoomDoorItemAndFlag()
    {
        var keys = new ArklayRoomKeys(RealMap);
        var sidecar = SidecarRooms();
        var exportedRooms = 0;
        foreach (var room in RealMap.Rooms.Values)
        {
            var key = keys.ToArklay(room.Key);
            var element = RoomElement(key);
            exportedRooms++;
            var player = room.Character != null ? ArklayIds.PlayerOf(room.Character) : null;
            Assert.Equal(room.Name, (string?)element.Attribute("name"));
            // Arklay drops a room for the other player, so the room states the player once for its children.
            Assert.Equal(player, (string?)element.Attribute("player"));
            Assert.DoesNotContain(element.Elements(), e => e.Attribute("player") != null);
            Assert.Equal(room.Tags.ToArray(), ((string?)element.Attribute("tags"))?.Split(' ') ?? []);

            var doors = element.Elements("door").ToArray();
            Assert.Equal(room.Doors.Length, doors.Length);
            for (var i = 0; i < doors.Length; i++)
            {
                var door = room.Doors[i];
                var target = (string)doors[i].Attribute("target")!;
                Assert.Equal(keys.ToArklay(door.Target), target.Split(':')[0]);
                Assert.Equal(door.Id, (int?)doors[i].Attribute("id"));
                Assert.Equal(door.Kind, (string?)doors[i].Attribute("kind"));
                Assert.Equal(door.Name, (string?)doors[i].Attribute("name"));
                var vanillaOnly = door.Randomize == false || room.DoorRandoDisabled != null;
                Assert.Equal(vanillaOnly ? "false" : null, (string?)doors[i].Attribute("randomize"));
                AssertRequires(keys, door.Requires, doors[i], SidecarDropped(sidecar[key], "doors", "index", i));
            }

            var flags = element.Elements("flag").ToArray();
            Assert.Equal(room.Flags.Select(f => f.Name), flags.Select(f => (string?)f.Attribute("name")));
            for (var i = 0; i < flags.Length; i++)
                AssertRequires(keys, room.Flags[i].Requires, flags[i], SidecarDropped(sidecar[key], "flags", "name", room.Flags[i].Name!));

            var items = element.Elements("item").ToArray();
            Assert.Equal(room.Items.Select(x => x.Id), items.Select(x => (int)x.Attribute("id")!));
            for (var i = 0; i < items.Length; i++)
            {
                var item = room.Items[i];
                Assert.Equal(item.Item, (int?)items[i].Attribute("type"));
                var amount = (int?)items[i].Attribute("amount") ?? SidecarEntry(sidecar[key], "items", "id", item.Id)?.GetProperty("amount").GetInt32();
                Assert.Equal(item.Count, amount);
                Assert.Equal(item.Optional ? "true" : null, (string?)items[i].Attribute("optional"));
                Assert.Equal(item.Name, (string?)items[i].Attribute("name"));
                AssertRequires(keys, item.Requires, items[i], SidecarDropped(sidecar[key], "items", "id", item.Id));
                var sidecarItem = SidecarEntry(sidecar[key], "items", "id", item.Id);
                Assert.Equal(item.Fixed, sidecarItem?.TryGetProperty("fixed", out var isFixed) == true && isFixed.GetBoolean());
                if (item.AllowedKeys != null)
                    Assert.Equal(item.AllowedKeys, sidecarItem!.Value.GetProperty("allowedKeys").EnumerateArray().Select(x => x.GetInt32()));
            }
        }
        var arklayRooms = Bundle.Value.Files
            .Where(f => f.Path.StartsWith(ArklayExporter.RoomRoot, StringComparison.Ordinal))
            .Sum(f => XDocument.Parse(f.Content).Root!.Elements("room").Count());
        Assert.Equal(RealMap.Rooms.Count, exportedRooms);
        Assert.Equal(RealMap.Rooms.Count, arklayRooms);
    }

    [Fact]
    public void Export_ReferencesResolveLikeArklaysReader()
    {
        var map = XDocument.Parse(Bundle.Value.GetFile(ArklayExporter.MapFile)).Root!;
        var itemIds = map.Element("items")!.Elements("item").Select(i => (string)i.Attribute("id")!).ToHashSet();
        var rooms = Bundle.Value.Files
            .Where(f => f.Path.StartsWith(ArklayExporter.RoomRoot, StringComparison.Ordinal))
            .SelectMany(f => XDocument.Parse(f.Content).Root!.Elements("room"))
            .ToDictionary(r => (string)r.Attribute("key")!);
        var flags = rooms.Values.SelectMany(r => r.Elements("flag")).Select(f => (string)f.Attribute("name")!).ToHashSet();
        Assert.Contains((string)map.Element("begin-end")!.Attribute("start")!, rooms.Keys);
        Assert.Contains((string)map.Element("begin-end")!.Attribute("end")!, rooms.Keys);
        foreach (var (key, room) in rooms)
        {
            foreach (var door in room.Elements("door"))
            {
                var target = ((string)door.Attribute("target")!).Split(':');
                Assert.True(rooms.TryGetValue(target[0], out var targetRoom), $"{key}: target {target[0]} missing");
                if (target.Length == 2)
                    Assert.Contains(target[1], targetRoom!.Elements("door").Select(d => (string?)d.Attribute("id")));
            }
            foreach (var element in room.Elements().Where(e => e.Attribute("requires") != null))
            {
                foreach (var atom in ((string)element.Attribute("requires")!).Split(' '))
                {
                    var value = atom[(atom.IndexOf('(') + 1)..^1];
                    if (atom.StartsWith("item(", StringComparison.Ordinal))
                        Assert.Contains(value, itemIds);
                    else if (atom.StartsWith("flag(", StringComparison.Ordinal))
                        Assert.Contains(value, flags);
                    else
                        Assert.Contains(value, rooms.Keys);
                }
            }
        }
    }

    [Fact]
    public void Export_ResolvesFarDoorsByPairingDoorsBetweenTheSameRooms()
    {
        var doors = RoomElement("01-08").Elements("door").Where(d => ((string)d.Attribute("target")!).StartsWith("01-09", StringComparison.Ordinal));
        Assert.Equal(["01-09:0", "01-09:2"], doors.Select(d => (string)d.Attribute("target")!));
        Assert.Equal("01-0B:1", (string?)RoomElement("01-0C/WEST").Elements("door").Single(d => (int?)d.Attribute("id") == 0).Attribute("target"));
        // ch06 door 5 ('blocked') leads back into ch06 and has no other self-loop door to pair with, so its target is bare.
        var selfLoop = RoomElement("04-06").Elements("door").Single(d => (int?)d.Attribute("id") == 5);
        Assert.Equal("04-06", (string?)selfLoop.Attribute("target"));
    }

    [Fact]
    public void Export_NeverPairsADoorWithItself()
    {
        Assert.All(Bundle.Value.Files.Where(f => f.Path.StartsWith(ArklayExporter.RoomRoot, StringComparison.Ordinal)),
            f => Assert.All(XDocument.Parse(f.Content).Root!.Elements("room"), room =>
                Assert.All(room.Elements("door"), d =>
                    Assert.NotEqual((string)room.Attribute("key")! + ":" + (string?)d.Attribute("id"), (string?)d.Attribute("target")))));
    }

    [Fact]
    public void Export_PairsTwoSelfLoopDoorsWithEachOther()
    {
        var map = Map.LoadEmbedded();
        var room = map.Rooms["ch06"];
        var first = room.Doors.Single(d => d.Id == 5);
        var second = new MapDoor { Id = 9, Target = room.Key, Kind = "blocked" };
        room.Doors = [.. room.Doors, second];
        var bundle = ArklayExporter.Generate(map, RoomsDirectory());
        var doors = XDocument.Parse(bundle.GetFile(ArklayExporter.RoomFile("04-06"))).Root!.Elements("room")
            .Single(r => (string)r.Attribute("key")! == "04-06").Elements("door").ToArray();
        Assert.Equal("04-06:" + second.Id, (string?)doors.Single(d => (int?)d.Attribute("id") == first.Id).Attribute("target"));
        Assert.Equal("04-06:" + first.Id, (string?)doors.Single(d => (int?)d.Attribute("id") == second.Id).Attribute("target"));
    }

    [Fact]
    public void Export_RejectsCatalogueAmountThatDoesNotFitInAByte()
    {
        var map = Map.LoadEmbedded();
        map.Items[map.Items.Keys.Min()].Amount = 256;
        var ex = Assert.Throws<InvalidDataException>(() => ArklayExporter.Generate(map, RoomsDirectory()));
        Assert.Contains("amount", ex.Message);
    }

    [Fact]
    public void Export_RejectsCatalogueMaxThatDoesNotFitIn16Bits()
    {
        var map = Map.LoadEmbedded();
        map.Items[map.Items.Keys.Min()].Max = 65536;
        var ex = Assert.Throws<InvalidDataException>(() => ArklayExporter.Generate(map, RoomsDirectory()));
        Assert.Contains("max", ex.Message);
    }

    [Fact]
    public void Sidecar_PreservesCharactersSplitsAndVariants()
    {
        var keys = new ArklayRoomKeys(RealMap);
        using var doc = JsonDocument.Parse(Bundle.Value.GetFile(ArklayExporter.SidecarFile));
        var root = doc.RootElement;
        Assert.Equal(ArklayExporter.SidecarFormat, root.GetProperty("format").GetInt32());
        Assert.Equal("jill", root.GetProperty("players").GetProperty("rebecca").GetString());
        Assert.Equal("chris", root.GetProperty("players").GetProperty("billy").GetString());

        var characters = root.GetProperty("characters").EnumerateArray().ToDictionary(c => c.GetProperty("name").GetString()!);
        Assert.Equal(RealMap.Characters.Keys.Order(), characters.Keys.Order());
        foreach (var (name, character) in RealMap.Characters)
            Assert.Equal(keys.ToArklay(character.Join!), characters[name].GetProperty("join").GetString());

        var splits = root.GetProperty("splits").EnumerateArray().ToDictionary(s => s.GetProperty("name").GetString()!);
        foreach (var (name, split) in RealMap.Splits)
        {
            Assert.Equal(keys.ToArklay(split.From), splits[name].GetProperty("from").GetString());
            var sides = splits[name].GetProperty("sides").EnumerateArray().ToDictionary(s => s.GetProperty("character").GetString()!);
            foreach (var (character, side) in split.Sides)
            {
                Assert.Equal(ArklayIds.PlayerOf(character), sides[character].GetProperty("player").GetString());
                Assert.Equal(keys.ToArklay(side.Begin), sides[character].GetProperty("begin").GetString());
                Assert.Equal(keys.ToArklay(side.End), sides[character].GetProperty("end").GetString());
            }
        }

        var sidecar = SidecarRooms();
        Assert.Equal(RealMap.Rooms.Count, sidecar.Count);
        foreach (var room in RealMap.Rooms.Values)
        {
            var entry = sidecar[keys.ToArklay(room.Key)];
            Assert.Equal(room.Key, entry.GetProperty("mapKey").GetString());
            Assert.Equal(room.GameId, entry.GetProperty("scene").GetString());
            Assert.Equal(room.Character, OptionalString(entry, "character"));
            Assert.Equal(room.Split, OptionalString(entry, "split"));
            Assert.Equal(room.DoorRandoDisabled, OptionalString(entry, "doorRandoDisabled"));
        }

        var index = RoomDataJson.DeserializeIndex(File.ReadAllText(Path.Combine(RoomsDirectory(), "index.json")));
        var scenes = root.GetProperty("scenes").EnumerateArray().ToDictionary(s => s.GetProperty("scene").GetString()!);
        Assert.Equal(RealMap.Rooms.Values.Select(r => r.GameId).Distinct().Order(StringComparer.Ordinal), scenes.Keys.Order(StringComparer.Ordinal));
        foreach (var (scene, entry) in scenes)
        {
            var expected = index.Rooms.Where(r => r.IsVariant && r.Base == scene).Select(r => r.Id).Order(StringComparer.Ordinal);
            var actual = entry.TryGetProperty("variants", out var variants)
                ? variants.EnumerateArray().Select(v => v.GetProperty("scene").GetString()!).Order(StringComparer.Ordinal).ToArray()
                : [];
            Assert.Equal(expected, actual);
        }
    }

    [Fact]
    public void Sidecar_KeepsEveryDroppedRequirement()
    {
        var dropped = RealMap.Rooms.Values
            .SelectMany(r => r.AllEdges)
            .SelectMany(e => e.Requires)
            .Count(r => MapRequirement.Parse(r).Kind is MapRequirementKind.Character or MapRequirementKind.Together);
        var kept = SidecarRooms().Values
            .SelectMany(r => new[] { "doors", "items", "flags" }.SelectMany(p => r.TryGetProperty(p, out var list) ? list.EnumerateArray() : []))
            .Sum(e => e.TryGetProperty("dropped", out var list) ? list.GetArrayLength() : 0);
        Assert.True(dropped > 0);
        Assert.Equal(dropped, kept);
    }

    private static void AssertAttributeValues(string path, XElement element)
    {
        foreach (var attribute in element.Attributes())
        {
            var value = attribute.Value;
            switch (attribute.Name.LocalName)
            {
                case "id" or "type" or "amount":
                    Assert.True(byte.TryParse(value, out _), $"{path}: {attribute.Name} '{value}' is not a byte");
                    break;
                case "requires":
                    Assert.All(value.Split(' '), atom => Assert.Matches(ArklayAtom(), atom));
                    break;
                case "player":
                    Assert.Contains(value, new[] { "chris", "jill" });
                    break;
                case "randomize":
                    Assert.Equal("false", value);
                    break;
                case "optional":
                    Assert.Equal("true", value);
                    break;
                case "kind" when element.Name.LocalName == "door":
                    Assert.True(DoorKinds.IsKnown(value), $"{path}: door kind '{value}'");
                    break;
                case "key" or "start" or "end":
                    Assert.Matches(ArklayRoomKey(), value);
                    break;
                case "target":
                    Assert.Matches(ArklayRoomKey(), value.Split(':')[0]);
                    break;
            }
        }
    }

    private static void AssertRequires(ArklayRoomKeys keys, string[] requires, XElement element, string[] dropped)
    {
        var expectedKept = new List<string>();
        var expectedDropped = new List<string>();
        foreach (var requirement in requires.Select(MapRequirement.Parse))
        {
            switch (requirement.Kind)
            {
                case MapRequirementKind.Room:
                    expectedKept.Add($"room({keys.ToArklay(requirement.Value)})");
                    break;
                case MapRequirementKind.Character or MapRequirementKind.Together:
                    expectedDropped.Add(requirement.ToString());
                    break;
                default:
                    expectedKept.Add(requirement.ToString());
                    break;
            }
        }
        Assert.Equal(expectedKept, ((string?)element.Attribute("requires"))?.Split(' ') ?? []);
        Assert.Equal(expectedDropped, dropped);
    }

    private static XElement RoomElement(string arklayKey) =>
        XDocument.Parse(Bundle.Value.GetFile(ArklayExporter.RoomFile(ArklayIds.DirectoryOf(arklayKey))))
            .Root!.Elements("room").Single(r => (string?)r.Attribute("key") == arklayKey);

    private static Dictionary<string, JsonElement> SidecarRooms()
    {
        using var doc = JsonDocument.Parse(Bundle.Value.GetFile(ArklayExporter.SidecarFile));
        return doc.RootElement.GetProperty("rooms").EnumerateArray()
            .Select(r => r.Clone())
            .ToDictionary(r => r.GetProperty("key").GetString()!);
    }

    private static JsonElement? SidecarEntry(JsonElement room, string list, string idProperty, object id)
    {
        if (!room.TryGetProperty(list, out var entries))
            return null;
        foreach (var entry in entries.EnumerateArray())
        {
            var value = entry.GetProperty(idProperty);
            var matches = value.ValueKind == JsonValueKind.Number ? value.GetInt32().Equals(id) : value.GetString()!.Equals(id);
            if (matches)
                return entry;
        }
        return null;
    }

    private static string[] SidecarDropped(JsonElement room, string list, string idProperty, object id) =>
        SidecarEntry(room, list, idProperty, id) is JsonElement entry && entry.TryGetProperty("dropped", out var dropped)
            ? dropped.EnumerateArray().Select(x => x.GetString()!).ToArray()
            : [];

    private static string? OptionalString(JsonElement element, string property) =>
        element.TryGetProperty(property, out var value) ? value.GetString() : null;

    private static string RoomsDirectory()
    {
        foreach (var start in new[] { AppContext.BaseDirectory, Directory.GetCurrentDirectory() })
        {
            for (var dir = new DirectoryInfo(start); dir != null; dir = dir.Parent)
            {
                if (File.Exists(Path.Combine(dir.FullName, "biorand-re0.slnx")))
                    return Path.Combine(dir.FullName, "data", "rooms");
            }
        }
        throw new DirectoryNotFoundException("Repository root (biorand-re0.slnx) not found.");
    }
}
