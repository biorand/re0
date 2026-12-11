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
/// The <c>Box</c> item box mode (biorand/re0#132): box placements, the obstacle records, and the examine
/// zones and triggers.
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

            var before = EventScriptSceneArc.ReadScript(vanilla[placement.Room], placement.Room);
            var zoneIndex = ItemBoxRooms.GetFreeZoneIndex(before, names.Select(x => EventCollisionFile.FromSceneArc(vanilla[x], x, EventCollisionLayer.Event)));
            // A zone of its own: past every collision's zones, and no vanilla examine trigger names it.
            Assert.All(names, x => Assert.True(zoneIndex >= EventCollisionFile.FromSceneArc(vanilla[x], x, EventCollisionLayer.Event).Zones.Count));
            Assert.DoesNotContain(before.Triggers, t => t.ConditionType == ItemBoxRooms.ExamineZoneCondition && t.Param1 == zoneIndex);
            Assert.True(zoneIndex < 32, $"{placement.Room}: zone {zoneIndex}");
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

                // One more trigger: examine the zone, then the lid and the box (see AddExamineTrigger).
                var script = EventScriptSceneArc.ReadScript(arcs[name], placement.Room);
                Assert.Equal(before.Triggers.Count + 1, script.Triggers.Count);
                var trigger = script.Triggers[^1];
                Assert.Equal(ItemBoxRooms.ExamineZoneCondition, trigger.ConditionType);
                Assert.Equal((uint)zoneIndex, trigger.Param1);
                var start = script.IndexOfInstructionAtOffset((int)trigger.CodeOffset);
                var added = script.Instructions.Skip(start).ToArray();
                AssertBoxTrigger(added, (byte)(savePoint | ItemBoxRooms.BoxSavePointFlag));
            }
        }
    }

    /// <summary>
    /// The instructions of the box trigger: pause, make "close" current, open, wait, continue, the box
    /// (<paramref name="savePoint"/>), close, exit.
    /// </summary>
    private static void AssertBoxTrigger(IReadOnlyList<EventScriptInstruction> added, byte savePoint)
    {
        Assert.Equal(
            [EventScriptOpcode.PlayerPause, EventScriptOpcode.CharPause, EventScriptOpcode.anim_settype2, EventScriptOpcode.anim_settype2,
             EventScriptOpcode.anim_WaitType, EventScriptOpcode.CharContinue, EventScriptOpcode.PlayerContinue, EventScriptOpcode.save_point,
             EventScriptOpcode.anim_settype2, EventScriptOpcode.exit],
            added.Select(x => x.Opcode));

        void AssertMotion(EventScriptInstruction i, ushort motion, float frame)
        {
            Assert.Equal(ItemBoxRooms.ObstacleEntityType, Convert.ToByte(i.GetOperandValue(0)));
            Assert.Equal(ItemBoxModel.ObstacleSubType, Convert.ToByte(i.GetOperandValue(1)));
            Assert.Equal(motion, Convert.ToUInt16(i.GetOperandValue(2)));
            Assert.Equal(frame, Convert.ToSingle(i.GetOperandValue(5)));
        }
        AssertMotion(added[2], ItemBoxModel.CloseMotion, ItemBoxModel.CloseMotionLastFrame);
        AssertMotion(added[3], ItemBoxModel.OpenMotion, 0);
        Assert.Equal(ItemBoxRooms.ObstacleEntityType, Convert.ToUInt32(added[4].GetOperandValue(0)));
        Assert.Equal(ItemBoxModel.ObstacleSubType, Convert.ToByte(added[4].GetOperandValue(1)));
        Assert.Equal(savePoint, Convert.ToByte(added[7].GetOperandValue(0)));
        AssertMotion(added[8], ItemBoxModel.CloseMotion, 0);
    }

    [GameDataFact]
    public void GameData_FreeZoneIndex_SkipsTriggersWithoutAZone()
    {
        // pl07 has zones 0-6 and an examine trigger for zone 7 (the coffee pot message).
        var arc = ReadSceneArc("pl07");
        var script = EventScriptSceneArc.ReadScript(arc, "pl07");
        Assert.Equal(7, EventCollisionFile.FromSceneArc(arc, "pl07", EventCollisionLayer.Event).Zones.Count);
        Assert.Contains(script.Triggers, t => t.ConditionType == ItemBoxRooms.ExamineZoneCondition && t.Param1 == 7);
        Assert.Equal(8, ItemBoxRooms.GetFreeZoneIndex(script, [EventCollisionFile.FromSceneArc(arc, "pl07", EventCollisionLayer.Event)]));
    }

    [GameDataFact]
    public void GameData_FreeZoneIndex_SkipsEveryZoneTrigger_ButNotAnywhere()
    {
        var arc = ReadSceneArc("tr04");
        var evc = EventCollisionFile.FromSceneArc(arc, "tr04", EventCollisionLayer.Event);
        var script = EventScriptSceneArc.ReadScript(arc, "tr04");
        var free = ItemBoxRooms.GetFreeZoneIndex(script, [evc]);

        // A dangling enter-zone or door trigger past the zones moves the box zone past it too.
        foreach (var condition in new[] { EventScriptConditionType.EnterZone, EventScriptConditionType.DoorInteract, EventScriptConditionType.UseItemInZone })
        {
            var builder = script.ToBuilder();
            builder.Triggers.Add(new EventScriptBuilderTrigger { ConditionType = condition, Param1 = (uint)free + 2, Target = builder.Triggers[0].Target });
            Assert.Equal(free + 3, ItemBoxRooms.GetFreeZoneIndex(builder.ToEventScriptFile(), [evc]));
        }

        // "Anywhere" (0xFFFFFFFF) and conditions that don't name a zone change nothing.
        var anywhere = script.ToBuilder();
        anywhere.Triggers.Add(new EventScriptBuilderTrigger { ConditionType = EventScriptConditionType.UseItemInZone, Param1 = uint.MaxValue, Target = anywhere.Triggers[0].Target });
        anywhere.Triggers.Add(new EventScriptBuilderTrigger { ConditionType = EventScriptConditionType.StoryFlagRange, Param1 = 50, Target = anywhere.Triggers[0].Target });
        Assert.Equal(free, ItemBoxRooms.GetFreeZoneIndex(anywhere.ToEventScriptFile(), [evc]));
    }

    [GameDataFact]
    public void GameData_AddExamineTrigger_KeepsTheScriptAndAppends()
    {
        var script = EventScriptSceneArc.ReadScript(ReadSceneArc("tr04"), "tr04");
        var patched = ItemBoxRooms.AddExamineTrigger(script, 7);
        // The original bytecode and triggers are kept; the new instructions follow them.
        Assert.Equal(script.Instructions.Select(x => x.Data.ToArray()), patched.Instructions.Take(script.Instructions.Count).Select(x => x.Data.ToArray()));
        Assert.Equal(script.Triggers.Select(x => (x.ConditionType, x.Param1, x.Param2)), patched.Triggers.Take(script.Triggers.Count).Select(x => (x.ConditionType, x.Param1, x.Param2)));
        var savePoint = (byte)script.Instructions.Single(x => x.Opcode == EventScriptOpcode.save_point).GetOperandValue(0);
        AssertBoxTrigger(patched.Instructions.Skip(script.Instructions.Count).ToArray(), (byte)(savePoint | ItemBoxRooms.BoxSavePointFlag));
    }

    [GameDataFact]
    public void GameData_ModBuilder_AddsOneObstaclePerBaseRoom()
    {
        var mod = new ModBuilder(GameData.RequiredDirectory);
        mod.ItemBoxes.AddRange(ItemBoxRooms.Placements);
        var vanilla = mod.ReadVanillaTable(LocTbl.Obstacles);
        var locfix = new ArrangeFile(new ArcFile(mod.BuildLocTbl()).GetFileData(LocTbl.WithExtension(LocTbl.Obstacles)));
        int Count(ArrangeFile f, int roomId) => f.IndexOfRoom(roomId) >= 0 ? f.GetEntries(roomId).Count : 0;
        foreach (var placement in ItemBoxRooms.Placements)
        {
            var roomId = RoomIds.GetIndex(placement.Room);
            var after = locfix.GetEntries(roomId);
            Assert.Equal(Count(vanilla, roomId) + 1, after.Count);
            var box = after[^1];
            Assert.Equal(ItemBoxRooms.ObstacleEntityType, box.EntityType);
            Assert.Equal(ItemBoxModel.ObstacleSubType, box.SubType);
            Assert.Equal(ItemBoxRooms.ObstacleParam5, box.Param5);
            Assert.Equal(0, box.Param5 & 0x0F); // collision from the table the loader adds the box to
            Assert.Equal(placement.Position, box.Position);
            Assert.Equal(new Vector3(0, placement.Yaw, 0), box.Rotation);

            // The game spawns the base room's records in its variants: they get none (no stacked boxes).
            foreach (var variant in Table.GetRoom(placement.Room)!.Variants)
                Assert.Equal(Count(vanilla, RoomIds.GetIndex(variant)), Count(locfix, RoomIds.GetIndex(variant)));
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
    public void Mod_Box_HasModelObstaclesAndZones()
    {
        var files = SeedZip.ReadMod(new Re0Randomizer().Randomize(
            new RandomizerInput { Seed = 132, Configuration = RandomizerConfiguration.FromJson($$"""{"{{ItemBoxOptions.ModeKey}}": "Box"}""") },
            new Re0RandomizerOptions { GameInputPath = GameData.RequiredDirectory, Re1hdGamePath = Re1hdGameData.RequiredDirectory }).Assets[0].Data);

        var ini = Encoding.ASCII.GetString(files[ItemBoxOptions.SeedIniFileName]);
        Assert.Contains("item_box=box\n", ini);
        // The game's obstacle collision keeps the characters out of the box: no keep-out lines for the loader.
        Assert.DoesNotContain(ini.Split('\n'), x => x.StartsWith("box=", StringComparison.Ordinal));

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
