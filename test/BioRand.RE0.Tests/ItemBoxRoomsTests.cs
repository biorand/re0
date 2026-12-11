using System.Numerics;
using System.Text;
using IntelOrca.Biohazard.BioRand.RE0.Doors;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Mod;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;
using IntelOrca.Biohazard.Mt.Arc;
using IntelOrca.Biohazard.Mt.Arrange;
using IntelOrca.Biohazard.Mt.EventCollision;
using IntelOrca.Biohazard.Mt.EventScript;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>
/// The <c>Box</c> item box mode (biorand/re0#132): box placements, the examine zones and triggers, and
/// the loader's <c>box=</c> lines.
/// </summary>
public class ItemBoxRoomsTests
{
    private static readonly DoorTable Table = DoorTable.LoadEmbedded();

    [Fact]
    public void Placement_Footprint_TurnedSwapsTheSides()
    {
        var straight = new ItemBoxPlacement("tr04", new Vector3(100, 0, 200), false);
        Assert.Equal((new Vector2(65, 175), new Vector2(135, 225)), straight.Footprint);
        Assert.Equal(0, straight.Yaw);

        var turned = straight with { Turned = true };
        Assert.Equal((new Vector2(75, 165), new Vector2(125, 235)), turned.Footprint);
        Assert.Equal(MathF.PI / 2, turned.Yaw);
    }

    [Fact]
    public void Placements_OnePerRoom_InKnownBaseRooms()
    {
        Assert.Equal(ItemBoxRooms.Placements.Length, ItemBoxRooms.Placements.Select(x => x.Room).Distinct().Count());
        Assert.All(ItemBoxRooms.Placements, x => Assert.NotNull(Table.GetRoom(x.Room)));
        // Variants are boxed through their base room.
        var variants = Table.Rooms.SelectMany(x => x.Variants).ToHashSet();
        Assert.All(ItemBoxRooms.Placements, x => Assert.DoesNotContain(x.Room, variants));
    }

    [Fact]
    public void CreateBox_HasTwoTrianglesPerFace_OnTheCorners()
    {
        var min = new Vector3(1, 2, 3);
        var max = new Vector3(4, 5, 6);
        var triangles = ItemBoxRooms.CreateBox(min, max);
        Assert.Equal(12, triangles.Length);
        var corners = triangles.SelectMany(t => new[] { t.A, t.B, t.C }).ToHashSet();
        Assert.Equal(8, corners.Count);
        Assert.All(corners, v =>
        {
            Assert.Contains(v.X, new[] { min.X, max.X });
            Assert.Contains(v.Y, new[] { min.Y, max.Y });
            Assert.Contains(v.Z, new[] { min.Z, max.Z });
        });
        // No degenerate triangle.
        Assert.All(triangles, t => Assert.NotEqual(Vector3.Zero, Vector3.Cross(t.B - t.A, t.C - t.A)));
    }

    [Fact]
    public void Options_BoxHasLoaderName()
    {
        Assert.Equal("box", ItemBoxOptions.GetLoaderName(ItemBoxMode.Box));
        Assert.Contains("item_box=box\n", new ItemBoxOptions { Mode = ItemBoxMode.Box }.ToSeedIni());
    }

    private static ArcFile ReadSceneArc(string name) =>
        new(File.ReadAllBytes(ModBuilder.GetNativePath(GameData.RequiredDirectory, DoorScriptPatcher.GetSceneArcPath(name))));

    /// <summary>The rooms whose script has a typewriter (<c>save_point</c>), by base room.</summary>
    private static IEnumerable<string> TypewriterRooms()
    {
        foreach (var room in Table.Rooms)
        {
            var path = ModBuilder.GetNativePath(GameData.RequiredDirectory, DoorScriptPatcher.GetSceneArcPath(room.Code));
            if (!File.Exists(path))
                continue;
            if (EventScriptSceneArc.TryReadScript(new ArcFile(File.ReadAllBytes(path)), room.Code, out var script) &&
                script!.Instructions.Any(x => x.Opcode == EventScriptOpcode.save_point))
            {
                yield return room.Code;
            }
        }
    }

    [GameDataFact]
    public void GameData_EveryTypewriterRoomHasABox()
    {
        Assert.Equal(TypewriterRooms().Order(StringComparer.Ordinal), ItemBoxRooms.Placements.Select(x => x.Room).Order(StringComparer.Ordinal));
    }

    [GameDataFact]
    public void GameData_WriteEventCollision_RoundTripsEveryShippedFile()
    {
        var count = 0;
        foreach (var path in Directory.GetFiles(Path.GetDirectoryName(ModBuilder.GetNativePath(GameData.RequiredDirectory, DoorScriptPatcher.GetSceneArcPath("tr04")))!, "*.arc"))
        {
            var arc = new ArcFile(File.ReadAllBytes(path));
            for (var i = 0; i < arc.Count; i++)
            {
                if (arc[i].TypeHash != EventCollisionFile.ResourceTypeHash)
                    continue;
                var data = arc.GetFileData(i).ToArray();
                var file = new EventCollisionFile(data);
                Assert.Equal(data, ItemBoxRooms.WriteEventCollision(file, file.Zones.Select(z => z.Triangles).ToList()));
                count++;
            }
        }
        Assert.True(count > 100, $"Only {count} event collision files found.");
    }

    [GameDataFact]
    public void GameData_PatchSceneArcs_AddsTheZoneAndTriggerToEveryVariant()
    {
        foreach (var placement in ItemBoxRooms.Placements)
        {
            var names = ItemBoxRooms.GetSceneArcs(placement, Table);
            var vanilla = names.ToDictionary(x => x, ReadSceneArc);
            var arcs = new Dictionary<string, ArcFile>(vanilla);
            ItemBoxRooms.PatchSceneArcs(placement, Table, arcs);

            var zoneIndex = names.Max(x => EventCollisionFile.FromSceneArc(vanilla[x], x, EventCollisionLayer.Event).Zones.Count);
            var before = EventScriptSceneArc.ReadScript(vanilla[placement.Room], placement.Room);
            var savePoint = (byte)before.Instructions.First(x => x.Opcode == EventScriptOpcode.save_point).GetOperandValue(0);
            foreach (var name in names)
            {
                var evcBefore = EventCollisionFile.FromSceneArc(vanilla[name], name, EventCollisionLayer.Event);
                var evc = EventCollisionFile.FromSceneArc(arcs[name], name, EventCollisionLayer.Event);
                Assert.Equal(zoneIndex + 1, evc.Zones.Count);
                for (var z = 0; z < evcBefore.Zones.Count; z++)
                    Assert.Equal(evcBefore.Zones[z].Triangles, evc.Zones[z].Triangles);
                Assert.All(evc.Zones.Skip(evcBefore.Zones.Count).Take(zoneIndex - evcBefore.Zones.Count), z => Assert.True(z.IsEmpty));

                // The zone covers the footprint plus the margin, around the box's floor.
                var (min, max) = placement.Footprint;
                var bounds = evc.Zones[zoneIndex].Bounds;
                Assert.Equal(new Vector3(min.X - ItemBoxRooms.ExamineMargin, placement.Position.Y - 10, min.Y - ItemBoxRooms.ExamineMargin), bounds.Min);
                Assert.Equal(new Vector3(max.X + ItemBoxRooms.ExamineMargin, placement.Position.Y + 10, max.Y + ItemBoxRooms.ExamineMargin), bounds.Max);

                // One more trigger: examine the zone, then save_point with the flag, then exit.
                var script = EventScriptSceneArc.ReadScript(arcs[name], placement.Room);
                Assert.Equal(before.Triggers.Count + 1, script.Triggers.Count);
                var trigger = script.Triggers[^1];
                Assert.Equal(ItemBoxRooms.ExamineZoneCondition, trigger.ConditionType);
                Assert.Equal((uint)zoneIndex, trigger.Param1);
                var open = script.Instructions[script.IndexOfInstructionAtOffset((int)trigger.CodeOffset)];
                Assert.Equal(EventScriptOpcode.save_point, open.Opcode);
                Assert.Equal((byte)(savePoint | ItemBoxRooms.BoxSavePointFlag), (byte)open.GetOperandValue(0));
                Assert.Equal(EventScriptOpcode.exit, script.Instructions[^1].Opcode);
            }
        }
    }

    [GameDataFact]
    public void GameData_ToSeedIni_OneLinePerRoomAndVariant_InWorldCoordinates()
    {
        var tr04 = ItemBoxRooms.Placements.Single(x => x.Room == "tr04");
        var ini = ItemBoxRooms.ToSeedIni([tr04], Table, ReadSceneArc);
        // tr04 and its variant tr1c share the scene translation (2365, 0, -35).
        var lines = ini.Split('\n', StringSplitOptions.RemoveEmptyEntries);
        Assert.Equal(Table.GetRoom("tr04")!.SceneArcs.Select(x => $"box={RoomIds.GetIndex(x)},2530,145,2580,215,-20,60"), lines);
    }

    [GameDataFact]
    public void GameData_ModBuilder_AddsObstaclesToLocfix()
    {
        var mod = new ModBuilder(GameData.RequiredDirectory);
        mod.ItemBoxes.AddRange(ItemBoxRooms.Placements);
        var vanilla = mod.ReadVanillaTable(LocTbl.Obstacles);
        var locfix = new ArrangeFile(new ArcFile(mod.BuildLocTbl()).GetFileData(LocTbl.WithExtension(LocTbl.Obstacles)));
        foreach (var placement in ItemBoxRooms.Placements)
        {
            foreach (var name in ItemBoxRooms.GetSceneArcs(placement, Table))
            {
                var roomId = RoomIds.GetIndex(name);
                var before = vanilla.IndexOfRoom(roomId) >= 0 ? vanilla.GetEntries(roomId) : [];
                var after = locfix.GetEntries(roomId);
                Assert.Equal(before.Count + 1, after.Count);
                var box = after[^1];
                Assert.Equal(ItemBoxRooms.ObstacleEntityType, box.EntityType);
                Assert.Equal(ItemBoxModel.ObstacleSubType, box.SubType);
                Assert.Equal(ItemBoxRooms.ObstacleParam5, box.Param5);
                Assert.Equal(placement.Position, box.Position);
                Assert.Equal(new Vector3(0, placement.Yaw, 0), box.Rotation);
            }
        }
    }

    [GameDataFact]
    public void Mod_Box_WithoutRe1hd_IsAUserError()
    {
        var ex = Assert.Throws<RandomizerUserException>(() => new Re0Randomizer().Randomize(
            new RandomizerInput { Seed = 132, Configuration = RandomizerConfiguration.FromJson($$"""{"{{ItemBoxOptions.ModeKey}}": "Box"}""") },
            new Re0RandomizerOptions { GameInputPath = GameData.RequiredDirectory, Re1hdGamePath = null }));
        Assert.Contains(Re0RandomizerOptions.Re1hdGameDirVariable, ex.Message);
    }

    [Re1hdFact]
    public void Mod_Box_HasModelObstaclesZonesAndBoxLines()
    {
        var files = SeedZip.ReadMod(new Re0Randomizer().Randomize(
            new RandomizerInput { Seed = 132, Configuration = RandomizerConfiguration.FromJson($$"""{"{{ItemBoxOptions.ModeKey}}": "Box"}""") },
            new Re0RandomizerOptions { GameInputPath = GameData.RequiredDirectory, Re1hdGamePath = Re1hdGameData.RequiredDirectory }).Assets[0].Data);

        var ini = Encoding.ASCII.GetString(files[ItemBoxOptions.SeedIniFileName]);
        Assert.Contains("item_box=box\n", ini);
        var arcCount = ItemBoxRooms.Placements.Sum(x => ItemBoxRooms.GetSceneArcs(x, Table).Count);
        Assert.Equal(arcCount, ini.Split('\n').Count(x => x.StartsWith("box=", StringComparison.Ordinal)));

        Assert.Contains(ModBuilder.GetModPath(ItemBoxModel.ArcPath), files.Keys);
        Assert.Contains(ModBuilder.GetModPath(LocTbl.ArcPath), files.Keys);
        foreach (var placement in ItemBoxRooms.Placements)
        {
            foreach (var name in ItemBoxRooms.GetSceneArcs(placement, Table))
                Assert.Contains(ModBuilder.GetModPath(DoorScriptPatcher.GetSceneArcPath(name)), files.Keys);
        }
        // The typewriter keeps its own messages.
        Assert.DoesNotContain(files.Keys, x => x.StartsWith("nativePC/arc/message/", StringComparison.Ordinal));
    }
}
