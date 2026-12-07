using IntelOrca.Biohazard.BioRand.RE0.Doors;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Mod;
using IntelOrca.Biohazard.BioRand.RE0.Rooms;
using IntelOrca.Biohazard.Mt.Arc;
using IntelOrca.Biohazard.Mt.EventScript;
using IntelOrca.Biohazard.Mt.Scene;
using EnemyTable = IntelOrca.Biohazard.BioRand.RE0.Randomization.EnemyTable;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>
/// Real game-data validation checks (<c>RE0_GAME_DIR</c>) for <c>tools/rooms</c> and <c>data/rooms/</c>.
/// </summary>
[Trait("Category", "GameData")]
public sealed class RoomDataGameDataTests
{
    private static readonly Map RealMap = Map.LoadEmbedded();
    private static readonly DoorTable Table = DoorTable.LoadEmbedded();
    private static readonly EnemyTable Enemies = EnemyTable.LoadEmbedded();

    [GameDataFact]
    public void Generator_IsDeterministic_AndMatchesCommittedRoomData()
    {
        var repoRoot = FindRepositoryRoot();
        var roomsDir = Path.Combine(repoRoot, "data", "rooms");
        var overrides = RoomDataOverrides.LoadIfExists(Path.Combine(roomsDir, "overrides.json"));
        var generator = new RoomDataGenerator(RealMap, Table);

        var runA = generator.Generate(GameData.RequiredDirectory, overrides);
        var runB = generator.Generate(GameData.RequiredDirectory, overrides);

        Assert.Empty(runA.Errors);
        Assert.Empty(runB.Errors);
        Assert.Equal(159, runA.Index.RoomCount);
        Assert.Equal(109, runA.Index.CanonicalCount);
        Assert.Equal(50, runA.Index.VariantCount);

        Assert.Equal(RoomDataJson.SerializeIndex(runA.Index), RoomDataJson.SerializeIndex(runB.Index));
        Assert.Equal(runA.Rooms.Count, runB.Rooms.Count);
        for (var i = 0; i < runA.Rooms.Count; i++)
        {
            Assert.Equal(runA.Rooms[i].Id, runB.Rooms[i].Id);
            Assert.Equal(RoomDataJson.SerializeRoom(runA.Rooms[i]), RoomDataJson.SerializeRoom(runB.Rooms[i]));
        }

        Assert.Empty(RoomDataGenerator.CheckOutput(runA, roomsDir));
    }

    [GameDataFact]
    public void CampaignRoomEntries_LandOnOrSnapCleanlyToWalkableFloor()
    {
        var bundle = GenerateWithoutOverrides();
        var byId = bundle.Rooms.ToDictionary(r => r.Id, StringComparer.Ordinal);

        var nonDemoCanonical = bundle.Rooms
            .Where(r => r.Base == null)
            .SelectMany(r => r.Entries.Where(e => !e.DemoOnly).Select(e => (Room: r, Entry: e)))
            .ToArray();
        Assert.NotEmpty(nonDemoCanonical);

        foreach (var (room, entry) in nonDemoCanonical)
        {
            Assert.True(entry.HasPrimary, $"{room.Id}:{entry.Index} missing primary position");
            Assert.NotNull(entry.FloorLevel);
            Assert.NotNull(entry.SnappedCell);
            Assert.NotNull(entry.SnappedPos);
            Assert.NotNull(entry.SnapDistance);

            // ch0d:1 is a non-door cutscene/balcony placeholder outside the room bounds (Z=1084 vs Z=910 walls).
            if (room.Id == "ch0d" && entry.Index == 1)
                Assert.True(entry.SnapDistance <= 280f);
            // tr0c:3 sits behind pre-collapse leech-egg walls (removed in bgchange variant tr18:3 where snapDistance == 0).
            else if (room.Id == "tr0c" && entry.Index == 3)
                Assert.True(entry.SnapDistance <= 115f);
            // ch00:3 spawns behind the church double-door barrier at Z=345..360.
            else if (room.Id == "ch00" && entry.Index == 3)
                Assert.True(entry.SnapDistance <= 90f);
            else
                Assert.True(entry.SnapDistance <= 25f, $"{room.Id}:{entry.Index} snap distance {entry.SnapDistance} > 25");
        }

        // tr18:3 clears the pre-collapse barrier present on tr0c:3.
        var tr18Entry3 = byId["tr18"].Entries.Single(e => e.Index == 3);
        Assert.True(tr18Entry3.Walkable);
        Assert.Equal(0f, tr18Entry3.SnapDistance);

        // Every door-arrival entry in the 109 canonical rooms resolves and snaps to walkable floor.
        var directDoorArrivals = 0;
        var closeDoorArrivals = 0;
        foreach (var room in bundle.Rooms.Where(r => r.Base == null))
        {
            foreach (var door in room.Doors)
            {
                var targetRoom = byId[door.Target];
                var arrival = targetRoom.Entries.Single(e => e.Index == door.TargetEntry);
                Assert.False(arrival.DemoOnly, $"{room.Id} door {door.DoorId} lands on demo-only {door.Target}:{door.TargetEntry}");
                Assert.NotNull(arrival.SnappedCell);
                if (arrival.Walkable)
                    directDoorArrivals++;
                if (arrival.SnapDistance <= 25f)
                    closeDoorArrivals++;
            }
        }

        Assert.Equal(233, directDoorArrivals);
        Assert.Equal(243, closeDoorArrivals); // 243/245 <= 25; the remaining 2 are tr0e->tr0c:3 and ch02->ch00:3
    }

    [GameDataFact]
    public void DoorGraphLinks_ResolveToValidTargetEntries_AndMatchDoorTableAndMap()
    {
        var bundle = GenerateWithoutOverrides();
        var canonical = bundle.Rooms.Where(r => r.Base == null).ToDictionary(r => r.Id, StringComparer.Ordinal);
        var sceneDir = ModBuilder.GetNativePath(GameData.RequiredDirectory, DoorScriptPatcher.SceneArcDirectory);

        var totalDoors = 0;
        var totalOpcodes = 0;
        var multiOpcodeDoors = new List<string>();
        var hookshotDoors = new List<string>();
        var entryAutoDoors = new List<string>();

        var targetSceneCache = new Dictionary<string, SceneFile>(StringComparer.Ordinal);
        SceneFile GetTargetScene(string code)
        {
            if (targetSceneCache.TryGetValue(code, out var cached))
                return cached;
            var targetScenePath = Path.Combine(sceneDir, $"{code}.arc");
            var targetArc = new ArcFile(File.ReadAllBytes(targetScenePath));
            var bscnIndex = targetArc.IndexOf($"scene\\{code}", RoomTriggerJoin.SceneResourceTypeHash);
            Assert.True(bscnIndex >= 0, $"Missing scene\\{code}.bscn in {targetScenePath}");
            return targetSceneCache[code] = new SceneFile(targetArc.GetFileData(bscnIndex));
        }

        foreach (var (roomCode, room) in canonical.OrderBy(kv => kv.Key, StringComparer.Ordinal))
        {
            Assert.DoesNotContain(room.Notes, n => n.StartsWith("unreachable door", StringComparison.Ordinal));

            var tableRoom = Table.GetRoom(roomCode);
            Assert.NotNull(tableRoom);
            Assert.Equal(tableRoom.Doors.Length, room.Doors.Count);

            foreach (var door in room.Doors)
            {
                totalDoors++;
                totalOpcodes += door.Offsets.Count;

                var tableDoor = tableRoom.Doors.Single(d => d.Id == door.DoorId);
                Assert.Equal(tableDoor.TargetRoomId, door.TargetRoomId);
                Assert.Equal(tableDoor.TargetRoom, door.Target);
                Assert.Equal(tableDoor.TargetEntry, door.TargetEntry);
                Assert.Equal(tableDoor.Opcode, door.Opcode);
                Assert.Equal(tableDoor.DoorModel, door.Model);
                Assert.Equal(tableDoor.DoorDirection, door.Dir);
                Assert.Equal(tableDoor.Camera, door.Camera);
                Assert.Equal(tableDoor.Offsets.Select(o => $"0x{o:x4}").Order(StringComparer.Ordinal), door.Offsets.Order(StringComparer.Ordinal));

                var targetScene = GetTargetScene(door.Target);
                Assert.InRange(door.TargetEntry, 0, targetScene.Entries.Count - 1);
                Assert.False(targetScene.Entries[door.TargetEntry].IsDemoOnly);

                Assert.NotEmpty(door.Bindings);
                if (door.Offsets.Count > 1)
                    multiOpcodeDoors.Add($"{roomCode}->{door.Target}:{door.TargetEntry}");
                if (door.Bindings.Any(b => b.Cond == EventScriptConditionType.DirectUseItem))
                    hookshotDoors.Add($"{roomCode}->{door.Target}:{door.TargetEntry}");
                if (door.Bindings.Any(b => b.Cond == EventScriptConditionType.RoomEntry))
                    entryAutoDoors.Add($"{roomCode}->{door.Target}:{door.TargetEntry}");

                // Cross-check against Map.json nodes for this canonical room.
                var mapDoorNodes = RealMap.Rooms.Values
                    .Where(mr => mr.GameId == roomCode)
                    .SelectMany(mr => mr.Doors.Where(md => md.Id == door.DoorId).Select(md => (mr, md)))
                    .ToArray();
                Assert.Equal(mapDoorNodes.Length, door.MapNodes.Count);
                foreach (var (mr, md) in mapDoorNodes)
                {
                    Assert.Equal(door.Target, RealMap.GetRoom(md.Target)!.GameId);
                    Assert.Contains(door.MapNodes, mn => mn.Node == mr.Key && mn.Target == md.Target && mn.Kind == md.Kind);
                }
            }
        }

        Assert.Equal(245, totalDoors);
        Assert.Equal(249, totalOpcodes);
        Assert.Equal(
            ["ch00->ch20:0", "ch04->ch20:0", "pl0b->pl11:0", "tr0f->tr11:0"],
            multiOpcodeDoors.Order(StringComparer.Ordinal));
        Assert.Equal(
            ["ch01->ch02:1", "ch03->ch05:2", "ch0d->ch0b:1"],
            hookshotDoors.Order(StringComparer.Ordinal));
        Assert.Equal(
            ["ch20->ch00:2", "ch20->ch04:0"],
            entryAutoDoors.Order(StringComparer.Ordinal));
    }

    [GameDataFact]
    public void PickupsSavesEnemiesAndItemBoxes_AlignWithMapAndGameData()
    {
        var bundle = GenerateWithoutOverrides();
        var canonical = bundle.Rooms.Where(r => r.Base == null).ToArray();
        var mapLocArc = MapLocateFile.OpenArc(GameData.RequiredDirectory);

        var pickupsByKey = new Dictionary<(string Room, int Id), RoomPickupData>();
        var enemies = new List<(string Room, RoomEnemyData Enemy)>();
        var noDropRooms = new List<string>();
        var saveRooms = new List<string>();

        foreach (var room in bundle.Rooms)
        {
            var mloc = MapLocateFile.FromArc(mapLocArc, room.Id);
            Assert.Equal(mloc.FloorIds.Count, room.Cameras.Count);
            for (var i = 0; i < room.Cameras.Count; i++)
                Assert.Equal(mloc.FloorIds[i], room.Cameras[i].FloorId);

            Assert.Null(room.ItemBox);
        }

        foreach (var room in canonical)
        {
            foreach (var p in room.Pickups)
            {
                pickupsByKey[(room.Id, p.Id)] = p;
                if (room.Id == "bt02" && p.Id == 5)
                {
                    Assert.True(p.Placeholder);
                    Assert.False(p.OnFloor);
                }
                else
                {
                    Assert.False(p.Placeholder);
                    Assert.True(p.OnFloor, $"{room.Id}/{p.Id} ({p.ItemName}) snapDistance={p.SnapDistance}");
                    Assert.NotNull(p.SnappedCell);
                    Assert.True(p.SnapDistance <= 100f);
                }
            }

            foreach (var e in room.Enemies)
                enemies.Add((room.Id, e));

            if (room.NoDropZones.Count > 0)
            {
                noDropRooms.Add(room.Id);
                Assert.Single(room.NoDropZones);
            }

            if (room.Save != null)
            {
                saveRooms.Add(room.Id);
                Assert.NotNull(room.Save.Pos);
                Assert.NotNull(room.Save.SnappedCell);
                Assert.True(room.Save.SnapDistance <= 90f, $"{room.Id} save snap={room.Save.SnapDistance}");
            }
        }

        // 220 loctbl0100 pickups match map.json 1-to-1.
        var mapLocPickups = RealMap.AllItemLocations.Where(x => x.Location.Id < 100).ToArray();
        Assert.Equal(220, mapLocPickups.Length);
        Assert.Equal(220, pickupsByKey.Count);
        foreach (var (mapRoom, loc) in mapLocPickups)
        {
            Assert.True(pickupsByKey.TryGetValue((mapRoom.GameId, loc.Id), out var p), $"Missing pickup {mapRoom.GameId}/{loc.Id}");
            Assert.Equal(loc.Item, p.Item);
            Assert.Equal(loc.Count ?? 1, p.Amount);
            Assert.Equal(mapRoom.Key, p.MapNode);
            Assert.Equal(loc.Fixed, p.Fixed);
            Assert.Equal(loc.Optional, p.Optional);
        }

        // Enemies match EnemyTable.LoadEmbedded().
        Assert.Equal(Enemies.Records.Length, enemies.Count);
        for (var i = 0; i < Enemies.Records.Length; i++)
        {
            var expected = Enemies.Records[i];
            var actual = enemies[i];
            Assert.Equal(expected.Room, actual.Room);
            Assert.Equal(expected.EntryIndex, actual.Enemy.Id);
            Assert.Equal((int)expected.Type, actual.Enemy.Type);
            Assert.Equal(expected.EnemyFlag, actual.Enemy.EnemyFlag);
            Assert.Equal(expected.ActFlag, actual.Enemy.ActFlag);
            Assert.Equal(expected.DisplayFlag, actual.Enemy.DisplayFlag);
            Assert.Equal(expected.State, actual.Enemy.State);
            Assert.Equal(expected.Param, actual.Enemy.Param);
        }

        // 12 save rooms match map.json "save" tag, and 43 canonical rooms have *f.evc2 no-drop zones.
        Assert.Equal(
            RealMap.Rooms.Values.Where(r => r.HasTag(MapTags.Save)).Select(r => r.GameId).Order(StringComparer.Ordinal),
            saveRooms.Order(StringComparer.Ordinal));
        Assert.Equal(43, noDropRooms.Count);
    }

    [GameDataFact]
    public void OverridesOverlay_AppliesAndPreservesOverridesFileAcrossRegeneration()
    {
        var tempDir = Path.Combine(Path.GetTempPath(), $"re0-room-gd-ov-{Guid.NewGuid():N}");
        Directory.CreateDirectory(tempDir);
        try
        {
            const string overridesContent = """
            {
              // Manual annotations preserved across regenerations
              "format": 1,
              "rooms": {
                "tr05": {
                  "notes": ["checked against vanilla train cabin"],
                  "entries": { "0": { "label": "Cabin door", "character": "rebecca" } },
                  "pickups": { "0": { "label": "Corner weapon" } }
                }
              }
            }
            """;
            var overridesPath = Path.Combine(tempDir, "overrides.json");
            File.WriteAllText(overridesPath, overridesContent);

            var generator = new RoomDataGenerator(RealMap, Table);
            var overrides = RoomDataOverrides.LoadIfExists(overridesPath);
            var bundle1 = generator.Generate(GameData.RequiredDirectory, overrides, ["tr05"]);
            Assert.Empty(bundle1.Errors);
            RoomDataGenerator.WriteOutput(bundle1, tempDir, writeIndex: false);

            var bundle2 = generator.Generate(GameData.RequiredDirectory, RoomDataOverrides.LoadIfExists(overridesPath), ["tr05"]);
            Assert.Empty(bundle2.Errors);
            RoomDataGenerator.WriteOutput(bundle2, tempDir, writeIndex: false);

            Assert.Equal(overridesContent, File.ReadAllText(overridesPath));
            var tr05 = RoomDataJson.DeserializeRoom(File.ReadAllText(Path.Combine(tempDir, "tr05.json")));
            Assert.Contains("checked against vanilla train cabin", tr05.Notes);
            Assert.Equal("Cabin door", tr05.Entries[0].Label);
            Assert.Equal("rebecca", tr05.Entries[0].Character);
            Assert.Equal("Corner weapon", tr05.Pickups.Single(p => p.Id == 0).Label);
        }
        finally
        {
            Directory.Delete(tempDir, recursive: true);
        }
    }

    private static RoomDataBundle GenerateWithoutOverrides()
    {
        var bundle = new RoomDataGenerator(RealMap, Table).Generate(GameData.RequiredDirectory);
        Assert.Empty(bundle.Errors);
        return bundle;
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
