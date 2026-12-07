using System.Buffers.Binary;
using System.Numerics;
using System.Text;
using System.Text.Json;
using IntelOrca.Biohazard.BioRand.RE0.Doors;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Rooms;
using IntelOrca.Biohazard.Mt.Collision;
using EnemyTable = IntelOrca.Biohazard.BioRand.RE0.Randomization.EnemyTable;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

public sealed class RoomDataTests
{
    private static readonly Map RealMap = Map.LoadEmbedded();
    private static readonly DoorTable Table = DoorTable.LoadEmbedded();
    private static readonly EnemyTable Enemies = EnemyTable.LoadEmbedded();

    [Fact]
    public void BgChangeTable_ParsesNormalSelfAndEmptyRules()
    {
        var bytes = BuildBct2([
            (baseId: 2, [(flag: 64, variantId: 27), (flag: 65, variantId: 16)]), // tr02 -> tr1b, tr10
            (baseId: 134, [(flag: 282, variantId: 134), (flag: 242, variantId: 138)]), // bt02 self + bt06
            (baseId: 101, []), // ch02 empty
        ]);

        var table = BgChangeTable.Parse(bytes);
        Assert.Equal(3, table.Rooms.Count);

        Assert.True(table.TryGetVariant("tr1b", out var baseCode, out var flagId));
        Assert.Equal("tr02", baseCode);
        Assert.Equal((ushort)64, flagId);

        Assert.True(table.TryGetVariant("bt06", out baseCode, out flagId));
        Assert.Equal("bt02", baseCode);
        Assert.Equal((ushort)242, flagId);

        // Self-rules do not register bt02 as a variant of itself.
        Assert.False(table.TryGetVariant("bt02", out _, out _));
        Assert.Equal(2, table.GetRulesForBase("bt02").Count);
        Assert.True(table.GetRulesForBase("bt02")[0].IsSelfRule);
        Assert.Empty(table.GetRulesForBase("ch02"));
    }

    [Fact]
    public void BgChangeTable_RejectsMalformedInputs()
    {
        Assert.Throws<InvalidDataException>(() => BgChangeTable.Parse("bad!"u8));
        Assert.Throws<InvalidDataException>(() => BgChangeTable.Parse(new byte[4]));

        var valid = BuildBct2([(baseId: 2, [(flag: 64, variantId: 27)])]);
        Assert.Throws<InvalidDataException>(() => BgChangeTable.Parse([.. valid, 0x00]));
        Assert.Throws<InvalidDataException>(() => BgChangeTable.Parse(valid.AsSpan(0, valid.Length - 2)));
    }

    [Fact]
    public void MapLocateFile_ParsesFloorIdsAndRejectsInvalidLength()
    {
        byte[] valid = [.. "mloc"u8, 1, 0, 0, 0, 3, 9, 10, 0xFF];
        var mloc = MapLocateFile.Parse(valid);
        Assert.Equal([9, 10, -1], mloc.FloorIds);
        Assert.Equal("1F", MapLocateFile.GetFloorLabel(9));
        Assert.Equal("2F", MapLocateFile.GetFloorLabel(10));
        Assert.Equal("off-map", MapLocateFile.GetFloorLabel(-1));

        Assert.Throws<InvalidDataException>(() => MapLocateFile.Parse("bad!"u8));
        byte[] badLen = [.. "mloc"u8, 1, 0, 0, 0, 3, 9, 10];
        Assert.Throws<InvalidDataException>(() => MapLocateFile.Parse(badLen));
    }

    [Fact]
    public void WalkGridSnap_SnapsEntriesPickupsMultiFloorAndSlopedStairs()
    {
        // 4x4 grid (origin 0,0, cellSize 25).
        // Level 0 (Y=0): cells (0,0), (1,0), and sloped stair cell (3,3) with height 92.5.
        // Level 1 (Y=300): cell (2,2).
        var lvl0 = CreateGridLevel(0, 0f, 4, 4, [
            (0, 0, 0f),
            (1, 0, 0f),
            (3, 3, 92.5f),
        ]);
        var lvl1 = CreateGridLevel(1, 300f, 4, 4, [
            (2, 2, 300f),
        ]);
        var grid = new WalkGrid(25f, 30f, 1u, 0f, 0f, 4, 4, [lvl0, lvl1]);

        // Direct hit on cell (0,0) center (12.5, 0, 12.5)
        var direct = WalkGridSnap.SnapPoint(grid, new Vector3(14f, 0f, 10f), preferFloorAtOrBelow: false);
        Assert.True(direct.HasWalkableFloor);
        Assert.True(direct.DirectWalkable);
        Assert.Equal(0, direct.FloorLevel);
        Assert.Equal([0, 0], direct.SnappedCell!);
        Assert.Equal(0f, direct.SnapDistance);

        // Eroded entry near (1,0) -> snaps to (1,0)
        var near = WalkGridSnap.SnapPoint(grid, new Vector3(38f, 0f, 30f), preferFloorAtOrBelow: false);
        Assert.False(near.DirectWalkable);
        Assert.Equal(0, near.FloorLevel);
        Assert.Equal([1, 0], near.SnappedCell!);

        // Upper-floor pickup near (2,2) at Y=390 -> stays on level 1 (Y=300) rather than level 0
        var upper = WalkGridSnap.SnapPoint(grid, new Vector3(60f, 390f, 60f), preferFloorAtOrBelow: true);
        Assert.True(upper.HasWalkableFloor);
        Assert.Equal(1, upper.FloorLevel);
        Assert.Equal([2, 2], upper.SnappedCell!);

        // High wall pickup above Y=0 (like pl14/2 at Y=247) -> snaps to nearby Y=0 cell (0,0),
        // NOT across the room to sloped stair cell (3,3) at Y=92.5.
        var highPickup = WalkGridSnap.SnapPoint(grid, new Vector3(12f, 247f, 12f), preferFloorAtOrBelow: true);
        Assert.True(highPickup.HasWalkableFloor);
        Assert.Equal(0, highPickup.FloorLevel);
        Assert.Equal([0, 0], highPickup.SnappedCell!);
        Assert.True(highPickup.SnapDistance < 25f);
    }

    [Fact]
    public void RoomDataOverrides_AppliesAndPreservesOverridesFileAcrossWrite()
    {
        var grid = new WalkGrid(25f, 30f, 1u, 0f, 0f, 4, 4, [
            CreateGridLevel(0, 0f, 4, 4, [(0, 0, 0f), (2, 3, 0f)]),
        ]);
        var doc = new RoomDataDocument
        {
            Id = "tr05",
            RoomId = 5,
            Name = "Passenger Cabin 102",
            Entries =
            [
                new RoomEntryData { Index = 0, Pos = [10f, 0f, 10f], HasPrimary = true, Walkable = true, FloorLevel = 0, SnappedCell = [0, 0], SnappedPos = [12.5f, 0f, 12.5f], SnapDistance = 0f },
            ],
            Zones = [new RoomZoneData { Index = 0, Center = [70f, 0f, 250f] }],
            Doors = [new RoomDoorData { DoorId = 0, Target = "tr02", TargetRoomId = 2, TargetEntry = 4 }],
            Pickups = [new RoomPickupData { Id = 4, Item = 43, Pos = [50f, 0f, 50f], RawPos = [50f, 0f, 50f], OnFloor = true, SnapDistance = 20f }],
            Save = new RoomSaveData { Id = 1, Trigger = 2 },
        };

        var overrides = RoomDataOverrides.FromJson("""
        {
          // JSONC comment preserved outside generated files
          "format": 1,
          "rooms": {
            "tr05": {
              "name": "Custom Cabin",
              "tags": ["train", "train"],
              "notes": ["manual note"],
              "entries": { "0": { "label": "From hall", "character": "rebecca", "snapOverride": [2, 3] } },
              "zones": { "0": { "label": "Door out", "approach": [70, 0, 220] } },
              "doors": { "0": { "label": "Corridor door", "note": "checked" } },
              "pickups": { "4": { "label": "Table herb", "placeholder": true, "approach": [40, 0, 40] } },
              "save": { "label": "Desk typewriter" }
            }
          }
        }
        """);

        var errors = overrides.Apply(
            new Dictionary<string, RoomDataDocument>(StringComparer.Ordinal) { ["tr05"] = doc },
            new Dictionary<string, WalkGrid>(StringComparer.Ordinal) { ["tr05"] = grid });
        Assert.Empty(errors);

        Assert.Equal("Custom Cabin", doc.Name);
        Assert.Equal(["train"], doc.Tags);
        Assert.Equal(["manual note"], doc.Notes);
        Assert.Equal("From hall", doc.Entries[0].Label);
        Assert.Equal("rebecca", doc.Entries[0].Character);
        Assert.Equal([2, 3], doc.Entries[0].SnappedCell!);
        Assert.Equal([62.5f, 0f, 87.5f], doc.Entries[0].SnappedPos!);
        Assert.Equal("Door out", doc.Zones[0].Label);
        Assert.Equal([70f, 0f, 220f], doc.Zones[0].Approach!);
        Assert.Equal("Corridor door", doc.Doors[0].Label);
        Assert.Equal("checked", doc.Doors[0].Note);
        Assert.True(doc.Pickups[0].Placeholder);
        Assert.False(doc.Pickups[0].OnFloor);
        Assert.Equal([40f, 0f, 40f], doc.Pickups[0].Approach!);
        Assert.Equal("Desk typewriter", doc.Save!.Label);

        var tempDir = Path.Combine(Path.GetTempPath(), $"re0-room-ov-{Guid.NewGuid():N}");
        Directory.CreateDirectory(tempDir);
        try
        {
            var ovPath = Path.Combine(tempDir, "overrides.json");
            const string originalOverrides = "// preserve me\n{\"format\":1,\"rooms\":{}}\n";
            File.WriteAllText(ovPath, originalOverrides);

            var bundle = new RoomDataBundle
            {
                Index = new RoomDataIndex { RoomCount = 1, CanonicalCount = 1, Rooms = [new RoomIndexEntry { Id = "tr05", RoomId = 5, File = "tr05.json" }] },
                Rooms = [doc],
                Warnings = [],
                Errors = [],
            };
            RoomDataGenerator.WriteOutput(bundle, tempDir);

            Assert.Equal(originalOverrides, File.ReadAllText(ovPath));
            var roundTripped = RoomDataJson.DeserializeRoom(File.ReadAllText(Path.Combine(tempDir, "tr05.json")));
            Assert.Equal("Custom Cabin", roundTripped.Name);
            Assert.Equal([2, 3], roundTripped.Entries[0].SnappedCell!);
            Assert.Null(roundTripped.ItemBox);
        }
        finally
        {
            Directory.Delete(tempDir, recursive: true);
        }
    }

    [Fact]
    public void RoomDataOverrides_ReportsUnknownTargets()
    {
        var doc = new RoomDataDocument { Id = "tr05", RoomId = 5 };
        var overrides = RoomDataOverrides.FromJson("""
        {
          "format": 1,
          "rooms": {
            "tr05": {
              "entries": { "9": { "label": "Missing" } },
              "zones": { "9": { "label": "Missing" } },
              "doors": { "9": { "label": "Missing" } },
              "pickups": { "9": { "label": "Missing" } },
              "save": { "label": "Missing" }
            },
            "zz99": { "name": "Missing" }
          }
        }
        """);

        var errors = overrides.Apply(
            new Dictionary<string, RoomDataDocument>(StringComparer.Ordinal) { ["tr05"] = doc },
            new Dictionary<string, WalkGrid>(StringComparer.Ordinal));
        Assert.Equal(6, errors.Count);
    }

    [Fact]
    public void CommittedRoomData_IndexFilesWalkGridsDoorsPickupsAndEnemiesAreValid()
    {
        var roomsDir = Path.Combine(FindRepositoryRoot(), "data", "rooms");
        var indexPath = Path.Combine(roomsDir, "index.json");
        Assert.True(File.Exists(indexPath), $"Missing committed room index: {indexPath}");

        var index = RoomDataJson.DeserializeIndex(File.ReadAllText(indexPath));
        Assert.Equal(RoomDataGenerator.FormatVersion, index.Format);
        Assert.Equal(159, index.RoomCount);
        Assert.Equal(109, index.CanonicalCount);
        Assert.Equal(50, index.VariantCount);
        Assert.Equal(159, index.Rooms.Count);
        Assert.Equal(25f, index.CellSize);
        Assert.Equal(30f, index.PlayerRadius);

        var loadedRooms = new Dictionary<string, RoomDataDocument>(StringComparer.Ordinal);
        foreach (var entry in index.Rooms)
        {
            var filePath = Path.Combine(roomsDir, entry.File);
            Assert.True(File.Exists(filePath), $"Missing room file: {filePath}");

            var json = File.ReadAllText(filePath);
            using (var rawDoc = JsonDocument.Parse(json))
                AssertNoRawMeshProperties(rawDoc.RootElement, entry.Id);

            var doc = RoomDataJson.DeserializeRoom(json);
            Assert.Equal(RoomDataGenerator.FormatVersion, doc.Format);
            Assert.Equal(entry.Id, doc.Id);
            Assert.Equal(entry.RoomId, doc.RoomId);
            Assert.Equal(entry.Name, doc.Name);
            Assert.Equal(entry.Base, doc.Base);
            Assert.Equal(entry.IsVariant, doc.Base != null);
            Assert.Equal(entry.VariantFlag, doc.VariantFlag);
            Assert.Equal(entry.Entries, doc.Entries.Count);
            Assert.Equal(entry.UsableEntries, doc.Entries.Count(e => !e.DemoOnly));
            Assert.Equal(entry.Cameras, doc.Cameras.Count);
            Assert.Equal(entry.Zones, doc.Zones.Count);
            Assert.Equal(entry.Doors, doc.Doors.Count);
            Assert.Equal(entry.Pickups, doc.Pickups.Count);
            Assert.Equal(entry.Enemies, doc.Enemies.Count);
            Assert.Equal(entry.HasSave, doc.Save != null);
            Assert.False(entry.HasItemBox);
            Assert.Null(doc.ItemBox);

            // Walk grid bitmap lengths and popcounts match metadata.
            Assert.NotEmpty(doc.Floor.Levels);
            var expectedBytes = (doc.Floor.Width * doc.Floor.Depth + 7) >> 3;
            var totalWalkable = 0;
            foreach (var level in doc.Floor.Levels)
            {
                var bitmap = WalkGridLevel.DecodeBitmap(level.Walkable);
                Assert.Equal(expectedBytes, bitmap.Length);
                var pop = 0;
                for (var z = 0; z < doc.Floor.Depth; z++)
                {
                    for (var x = 0; x < doc.Floor.Width; x++)
                    {
                        if (WalkGridLevel.ReadBit(bitmap, doc.Floor.Width, x, z))
                            pop++;
                    }
                }
                Assert.Equal(level.WalkableCount, pop);
                totalWalkable += pop;
            }
            Assert.True(totalWalkable > 0, $"{doc.Id}: expected walkable floor cells");
            Assert.Equal(entry.WalkableCells, totalWalkable);

            foreach (var wall in doc.Walls)
            {
                Assert.True(wall.FaceCount > 0, $"{doc.Id}: wall group {wall.Mask} has non-positive faceCount");
                Assert.False(string.IsNullOrEmpty(wall.Name), $"{doc.Id}: wall group {wall.Mask} missing name");
                AssertOrderedBounds(wall.Bounds, $"{doc.Id} wall {wall.Name}");
            }

            AssertZonesValid(doc.Zones.Select(z => (z.Index, z.Empty, z.Center, z.Bounds)), $"{doc.Id} zones");
            AssertZonesValid(doc.CameraZones.Select(z => (z.Index, z.Empty, z.Center, z.Bounds)), $"{doc.Id} cameraZones");
            AssertZonesValid(doc.FootstepZones.Select(z => (z.Index, z.Empty, z.Center, z.Bounds)), $"{doc.Id} footstepZones");
            AssertZonesValid(doc.NoDropZones.Select(z => (z.Index, z.Empty, z.Center, z.Bounds)), $"{doc.Id} noDropZones");

            loadedRooms[doc.Id] = doc;
        }

        // Cross-check canonical doors against DoorTable and target room entries.
        var canonicalRooms = loadedRooms.Values.Where(r => r.Base == null).ToArray();
        Assert.Equal(109, canonicalRooms.Length);

        var totalDoors = 0;
        var totalPickups = 0;
        var totalEnemies = 0;
        var saveRooms = new List<string>();
        var scriptPickupsInMap = new HashSet<(string Room, int LocationId, int ItemId)>();

        foreach (var room in canonicalRooms)
        {
            var tableRoom = Table.GetRoom(room.Id);
            Assert.NotNull(tableRoom);
            Assert.Equal(tableRoom.Doors.Length, room.Doors.Count);

            foreach (var door in room.Doors)
            {
                totalDoors++;
                Assert.True(door.TargetEntryResolved, $"{room.Id} door {door.DoorId}: unresolved target");
                Assert.False(door.TargetEntryOutOfRange, $"{room.Id} door {door.DoorId}: out-of-range target entry");
                Assert.False(door.TargetEntryDemoOnly, $"{room.Id} door {door.DoorId}: demo-only target entry");

                Assert.True(loadedRooms.TryGetValue(door.Target, out var targetRoom), $"{room.Id} door {door.DoorId}: unknown target {door.Target}");
                var targetEntry = targetRoom.Entries.Single(e => e.Index == door.TargetEntry);
                Assert.True(targetEntry.HasPrimary);
                Assert.False(targetEntry.DemoOnly);
                Assert.NotNull(targetEntry.FloorLevel);
                Assert.NotNull(targetEntry.SnappedCell);
            }

            foreach (var pickup in room.Pickups)
            {
                totalPickups++;
                if (pickup.Placeholder)
                {
                    Assert.False(pickup.OnFloor);
                    Assert.Equal("bt02", room.Id);
                    Assert.Equal(5, pickup.Id);
                }
                else
                {
                    Assert.True(pickup.OnFloor, $"{room.Id}/{pickup.Id} ({pickup.ItemName}) is not on floor (snap={pickup.SnapDistance})");
                    Assert.NotNull(pickup.SnappedCell);
                    Assert.True(pickup.SnapDistance <= 100f, $"{room.Id}/{pickup.Id} snap distance {pickup.SnapDistance} exceeds 100");
                }
            }

            foreach (var sp in room.ScriptPickups.Where(s => s.InMap))
                scriptPickupsInMap.Add((room.Id, sp.MapLocationId, sp.Item));

            totalEnemies += room.Enemies.Count;
            if (room.Save != null)
            {
                saveRooms.Add(room.Id);
                Assert.NotNull(room.Save.SnappedCell);
            }
        }

        Assert.Equal(245, totalDoors);
        Assert.Equal(220, totalPickups);
        Assert.Equal(Enemies.Records.Length, totalEnemies);
        Assert.Equal(
            RealMap.Rooms.Values.Where(r => r.HasTag(MapTags.Save)).Select(r => r.GameId).Order(StringComparer.Ordinal),
            saveRooms.Order(StringComparer.Ordinal));

        var expectedMapScriptItems = RealMap.AllItemLocations
            .Where(x => x.Location.Id >= 100)
            .Select(x => (x.Room.GameId, x.Location.Id, x.Location.Item!.Value))
            .OrderBy(x => x)
            .ToArray();
        Assert.Equal(expectedMapScriptItems, scriptPickupsInMap.OrderBy(x => x).ToArray());
    }

    private static void AssertNoRawMeshProperties(JsonElement element, string roomId)
    {
        switch (element.ValueKind)
        {
            case JsonValueKind.Object:
                foreach (var prop in element.EnumerateObject())
                {
                    Assert.False(
                        string.Equals(prop.Name, "triangles", StringComparison.OrdinalIgnoreCase)
                        || string.Equals(prop.Name, "stairTriangles", StringComparison.OrdinalIgnoreCase),
                        $"{roomId}: raw mesh property '{prop.Name}' must not appear in room JSON.");
                    AssertNoRawMeshProperties(prop.Value, roomId);
                }
                break;
            case JsonValueKind.Array:
                foreach (var item in element.EnumerateArray())
                    AssertNoRawMeshProperties(item, roomId);
                break;
        }
    }

    private static void AssertZonesValid(
        IEnumerable<(int Index, bool Empty, float[]? Center, RoomBoundsDto? Bounds)> zones,
        string context)
    {
        foreach (var (index, empty, center, bounds) in zones)
        {
            var zoneContext = $"{context}[{index}]";
            if (empty)
            {
                Assert.Null(center);
                Assert.Null(bounds);
            }
            else
            {
                Assert.NotNull(center);
                Assert.Equal(3, center.Length);
                Assert.All(center, v => Assert.True(float.IsFinite(v), $"{zoneContext}: non-finite center"));
                Assert.NotNull(bounds);
                AssertOrderedBounds(bounds, zoneContext);
            }
        }
    }

    private static void AssertOrderedBounds(RoomBoundsDto bounds, string context)
    {
        Assert.Equal(3, bounds.Min.Length);
        Assert.Equal(3, bounds.Max.Length);
        for (var i = 0; i < 3; i++)
        {
            Assert.True(float.IsFinite(bounds.Min[i]), $"{context}: non-finite bounds.Min[{i}]");
            Assert.True(float.IsFinite(bounds.Max[i]), $"{context}: non-finite bounds.Max[{i}]");
            Assert.True(bounds.Min[i] <= bounds.Max[i], $"{context}: bounds.Min[{i}] ({bounds.Min[i]}) > Max[{i}] ({bounds.Max[i]})");
        }
    }

    private static WalkGridLevel CreateGridLevel(int level, float y, int width, int depth, (int X, int Z, float Y)[] cells)
    {
        var bitmap = new byte[(width * depth + 7) >> 3];
        var heights = new float[width * depth];
        Array.Fill(heights, float.NaN);

        foreach (var (x, z, cellY) in cells)
        {
            var bitIndex = z * width + x;
            bitmap[bitIndex >> 3] |= (byte)(1 << (bitIndex & 7));
            heights[bitIndex] = cellY;
        }

        return new WalkGridLevel(level, y, width, depth, cells.Length, bitmap, heights);
    }

    private static byte[] BuildBct2((ushort baseId, (ushort flag, ushort variantId)[] rules)[] entries)
    {
        using var ms = new MemoryStream();
        using var bw = new BinaryWriter(ms, Encoding.ASCII);
        bw.Write("bct2"u8);
        bw.Write((uint)1);
        bw.Write((uint)entries.Length);
        foreach (var (baseId, rules) in entries)
        {
            bw.Write(baseId);
            bw.Write((ushort)rules.Length);
            foreach (var (flag, variantId) in rules)
            {
                bw.Write(flag);
                bw.Write(variantId);
            }
        }
        return ms.ToArray();
    }

    private static string FindRepositoryRoot()
    {
        foreach (var start in new[] { AppContext.BaseDirectory, Directory.GetCurrentDirectory() })
        {
            var dir = new DirectoryInfo(start);
            while (dir != null)
            {
                if (File.Exists(Path.Combine(dir.FullName, "biorand-re0.slnx")))
                    return dir.FullName;
                dir = dir.Parent;
            }
        }
        throw new DirectoryNotFoundException("Could not locate repository root containing biorand-re0.slnx.");
    }
}
