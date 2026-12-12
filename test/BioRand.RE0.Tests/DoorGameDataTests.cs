using System.IO.Compression;
using System.Text.Json.Nodes;
using IntelOrca.Biohazard.BioRand.RE0.Doors;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Mod;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;
using IntelOrca.Biohazard.Mt.Arc;
using IntelOrca.Biohazard.Mt.EventScript;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>
/// Door randomizer tests on the real game data (<c>RE0_GAME_DIR</c>): the door table against the
/// shipped room scripts, and the patched scene archives.
/// </summary>
public sealed class DoorGameDataTests
{
    private static readonly Map RealMap = Map.LoadEmbedded();
    private static readonly DoorTable Table = DoorTable.LoadEmbedded();

    /// <summary>
    /// Opcodes that, run before a door, could leave the screen, controls or partner in a state the
    /// new room does not expect (cutscenes, pauses, partner checks and moves).
    /// </summary>
    private static readonly HashSet<EventScriptOpcode> PreludeOpcodes =
    [
        EventScriptOpcode.scene_disp_off, EventScriptOpcode.PlayerPause, EventScriptOpcode.PlayerPause2,
        EventScriptOpcode.CharPause, EventScriptOpcode.ControlPause, EventScriptOpcode.BgSePause,
        EventScriptOpcode.FadeOut_Wait, EventScriptOpcode.anim_stop, EventScriptOpcode.anim_stop2,
        EventScriptOpcode.TraceOff, EventScriptOpcode.TraceOn, EventScriptOpcode.SubAreaCheck,
        EventScriptOpcode.CharChange2, EventScriptOpcode.SubDelete, EventScriptOpcode.SubMove,
        EventScriptOpcode.InRoomCheck, EventScriptOpcode.PlayerCheck, EventScriptOpcode.TimeAttack,
        EventScriptOpcode.PlayMovie, EventScriptOpcode.Demo_Start,
    ];

    private static string SceneDirectory => ModBuilder.GetNativePath(GameData.RequiredDirectory, DoorScriptPatcher.SceneArcDirectory);

    private static ArcFile ReadArc(string name) => new(File.ReadAllBytes(Path.Combine(SceneDirectory, name + ".arc")));

    private static RandomizerConfiguration DoorConfig(double rooms) =>
        TestMaps.DefaultConfig(RealMap) + RandomizerConfiguration.FromJson($$"""{"doors/randomize": true, "doors/rooms-percent": {{rooms * 100}}}""");

    [GameDataFact]
    public void DoorTable_MatchesScripts()
    {
        // Which archives hold each room script, from one pass over every scene archive.
        var holders = new Dictionary<string, List<string>>();
        foreach (var path in Directory.GetFiles(SceneDirectory, "*.arc").Order(StringComparer.OrdinalIgnoreCase))
        {
            var arc = new ArcFile(File.ReadAllBytes(path));
            foreach (var room in Table.Rooms)
            {
                if (!EventScriptSceneArc.ContainsScript(arc, room.Code))
                    continue;
                if (!holders.TryGetValue(room.Code, out var list))
                    holders[room.Code] = list = [];
                list.Add(Path.GetFileNameWithoutExtension(path));
            }
        }

        foreach (var room in Table.Rooms)
        {
            Assert.Equal(room.SceneArcs.Order(StringComparer.Ordinal), holders[room.Code].Order(StringComparer.Ordinal));

            var script = EventScriptSceneArc.ReadScript(ReadArc(room.Code), room.Code);
            foreach (var door in room.Doors)
            {
                foreach (var offset in door.Offsets)
                {
                    Assert.True(script.TryGetInstructionAtOffset(offset, out var instruction), $"{door}: no instruction at 0x{offset:X}");
                    Assert.Equal(door.Opcode, instruction.Opcode.ToString());
                    Assert.Equal(new EventScriptDoorTarget((ushort)door.TargetRoomId, (byte)door.TargetEntry), instruction.DoorTarget);
                    Assert.Equal(door.DoorModel, instruction.DoorModelId);
                    Assert.Equal(door.DoorDirection, instruction.DoorDirection);
                }
            }
        }
    }

    /// <summary>
    /// Every randomizable door can be retargeted and sealed on its own: one examine trigger runs it,
    /// and no other door.
    /// </summary>
    [GameDataFact]
    public void Slots_CanBeRetargetedAndSealed()
    {
        foreach (var slot in new DoorRandomizer().GetPool(RealMap).Slots.Values)
        {
            var script = EventScriptSceneArc.ReadScript(ReadArc(slot.Room.GameId), slot.Room.GameId);
            var s = slot.Script;
            var retarget = new DoorChange(slot.Room.Key, slot.DoorId, slot.Door.Target, "sh16", s.TargetRoomId, s.TargetEntry, RoomIds.GetIndex("sh16"), 0, s.Offsets);
            var seal = new DoorChange(slot.Room.Key, slot.DoorId, slot.Door.Target, null, s.TargetRoomId, s.TargetEntry, -1, -1, s.Offsets);
            DoorScriptPatcher.Patch(script, [retarget]);
            var sealedScript = DoorScriptPatcher.Patch(script, [seal]);
            Assert.Equal(sealedScript.Data.ToArray(), sealedScript.ToBuilder().ToEventScriptFile().Data.ToArray());
        }
    }

    [GameDataFact]
    public void ShuffledDoors_HaveNoCutsceneOrPartnerOpcodes()
    {
        foreach (var slot in new DoorRandomizer().GetPool(RealMap).Slots.Values)
        {
            {
                var builder = EventScriptSceneArc.ReadScript(ReadArc(slot.Room.GameId), slot.Room.GameId).ToBuilder();
                var offsets = builder.ComputeInstructionOffsets();
                var door = offsets.Single(x => x.Value == slot.Script.Offsets.Single()).Key;
                var triggers = Enumerable.Range(0, builder.Triggers.Count)
                    .Where(t => builder.FindDoorsReachableFromTrigger(t).Contains(door))
                    .ToArray();
                Assert.NotEmpty(triggers);
                foreach (var t in triggers)
                {
                    Assert.Equal((uint)DoorTableDoor.ExamineTrigger, builder.Triggers[t].ConditionType);
                    var opcodes = GetReachableOpcodes(builder, builder.Triggers[t].Target!);
                    var prelude = opcodes.Where(PreludeOpcodes.Contains).ToArray();
                    Assert.True(prelude.Length == 0, $"{slot} (T{t}) runs {string.Join(", ", prelude)}");
                }
            }
        }
    }

    [GameDataFact]
    public void PatchedSceneArcs_OnlyChangeDoorTargets()
    {
        foreach (var (seed, rooms) in new[] { (35825, 0.0), (7, 1.0) })
        {
            var generation = Re0Generator.Generate(RealMap, DoorConfig(rooms), seed);
            Assert.NotEmpty(generation.Doors);
            var arcs = DoorScriptPatcher.BuildSceneArcs(GameData.RequiredDirectory, generation.Doors, Table);

            // Every archive holding a changed script is written, variants included.
            var changedRooms = generation.Doors.Select(x => x.Room).Distinct().ToArray();
            Assert.Equal(changedRooms.SelectMany(x => Table.GetRoom(x)!.SceneArcs).Order(StringComparer.Ordinal), arcs.Keys);
            Assert.Contains(generation.Doors, x => x.IsSealed);

            foreach (var (name, data) in arcs)
            {
                var vanillaArc = ReadArc(name);
                var patchedArc = new ArcFile(data);
                var room = changedRooms.Single(x => Table.GetRoom(x)!.SceneArcs.Contains(name));
                var changes = generation.Doors.Where(x => x.Room == room).ToArray();

                // Other entries are untouched.
                Assert.Equal(vanillaArc.Count, patchedArc.Count);
                var scriptIndex = vanillaArc.IndexOf(EventScriptSceneArc.GetArchiveEntryPath(room), EventScriptSceneArc.EventScriptTypeHash);
                for (var i = 0; i < vanillaArc.Count; i++)
                {
                    Assert.Equal(vanillaArc[i].Path, patchedArc[i].Path);
                    if (i != scriptIndex)
                        Assert.True(vanillaArc.GetFileData(i).Span.SequenceEqual(patchedArc.GetFileData(i).Span), $"{name}: {vanillaArc[i].Path} changed");
                }

                // The script round-trips, and only the target operands of the retargeted doors and
                // the code offsets of the sealed doors' triggers differ. Sealed doors add
                // "mes_common; exit" at the end.
                var vanillaScript = EventScriptSceneArc.ReadScript(vanillaArc, room);
                var vanilla = vanillaScript.Data.ToArray();
                var patched = EventScriptSceneArc.ReadScript(patchedArc, room);
                Assert.Equal(patched.Data.ToArray(), patched.ToBuilder().ToEventScriptFile().Data.ToArray());
                var hasSealed = changes.Any(x => x.IsSealed);
                if (hasSealed)
                {
                    Assert.True(patched.Data.Length > vanilla.Length);
                    Assert.Equal(EventScriptOpcode.mes_common, patched.Instructions[^2].Opcode);
                    Assert.Equal(EventScriptOpcode.exit, patched.Instructions[^1].Opcode);
                }
                else
                {
                    Assert.Equal(vanilla.Length, patched.Data.Length);
                }
                var allowed = changes.Where(x => !x.IsSealed).SelectMany(x => x.Offsets).SelectMany(o => new[] { o + 2, o + 3, o + 4 }).ToHashSet();
                var triggerOffsets = Enumerable.Range(0, patched.Triggers.Count)
                    .Where(t => patched.Triggers[t].CodeOffset != vanillaScript.Triggers[t].CodeOffset)
                    .ToArray();
                foreach (var t in triggerOffsets)
                {
                    Assert.Equal((uint)patched.Instructions[^2].Offset, patched.Triggers[t].CodeOffset);
                    Assert.Equal((uint)DoorTableDoor.ExamineTrigger, patched.Triggers[t].ConditionType);
                }
                Assert.Equal(hasSealed, triggerOffsets.Length != 0);
                // A trigger's code offset is 4 bytes at offset 4 of the trigger.
                var triggerBytes = triggerOffsets.SelectMany(t => Enumerable.Range(EventScriptFile.HeaderSize + t * EventScriptFile.TriggerSize + 4, 4)).ToHashSet();
                var bytes = patched.Data.ToArray();
                for (var i = 0; i < vanilla.Length; i++)
                {
                    if (vanilla[i] != bytes[i])
                        Assert.True(allowed.Contains(i) || triggerBytes.Contains(i), $"{name}: byte 0x{i:X} changed outside a door target or a sealed trigger");
                }
                foreach (var change in changes.Where(x => !x.IsSealed))
                {
                    foreach (var offset in change.Offsets)
                    {
                        Assert.True(patched.TryGetInstructionAtOffset(offset, out var instruction));
                        Assert.Equal(EventScriptOpcode.door, instruction.Opcode);
                        Assert.Equal(new EventScriptDoorTarget((ushort)change.NewTargetRoomId, (byte)change.NewTargetEntry), instruction.DoorTarget);
                        Assert.InRange(change.NewTargetEntry, 0, Table.GetRoom(RoomIds.GetCode(change.NewTargetRoomId))!.EntryCount - 1);
                    }
                }
            }
        }
    }

    [GameDataFact]
    public void ModBuilder_DoorsAndItemBoxes_PatchTheSameScriptsTogether()
    {
        var generation = Re0Generator.Generate(RealMap, DoorConfig(1.0), 7);
        var doorsOnly = DoorScriptPatcher.BuildSceneArcs(GameData.RequiredDirectory, generation.Doors, Table);
        var mod = new ModBuilder(GameData.RequiredDirectory);
        mod.DoorChanges.AddRange(generation.Doors);
        mod.ItemBoxes.AddRange(ItemBoxRooms.Placements);
        var arcs = mod.BuildSceneArcs();

        // The seed changes doors in some of the box rooms: those scripts get both changes.
        var boxArcs = ItemBoxRooms.Placements.SelectMany(p => ItemBoxRooms.GetSceneArcs(p, Table).Select(name => (p.Room, name))).ToArray();
        Assert.Contains(boxArcs, x => doorsOnly.ContainsKey(x.name));
        Assert.Equal(doorsOnly.Keys.Union(boxArcs.Select(x => x.name)).Order(StringComparer.Ordinal), arcs.Keys);

        // Arcs without a box are the door patcher's.
        foreach (var (name, data) in doorsOnly.Where(x => !boxArcs.Any(b => b.name == x.Key)))
            Assert.Equal(data, arcs[name]);

        foreach (var (room, name) in boxArcs)
        {
            // The box is added to the script the doors were patched in (or the vanilla one): its code
            // and triggers are kept, and the box's trigger follows them.
            var before = EventScriptSceneArc.ReadScript(doorsOnly.TryGetValue(name, out var d) ? new ArcFile(d) : ReadArc(name), room);
            var after = EventScriptSceneArc.ReadScript(new ArcFile(arcs[name]), room);
            // (Branch and trigger offsets move with the longer trigger table: compare what they point at.)
            var (beforeCode, beforeTriggers) = Shape(before);
            var (afterCode, afterTriggers) = Shape(after);
            Assert.Equal(beforeCode, afterCode.Take(beforeCode.Length));
            Assert.Equal(beforeTriggers, afterTriggers.Take(beforeTriggers.Length));
            Assert.Equal(before.Triggers.Count + 1, after.Triggers.Count);
            Assert.Equal(ItemBoxRooms.ExamineZoneCondition, after.Triggers[^1].ConditionType);
            Assert.Contains(after.Instructions.Skip(before.Instructions.Count), x => x.Opcode == EventScriptOpcode.save_point);
        }
    }

    [GameDataFact]
    public void ModBuilder_ItemBoxesWithoutDoorChanges_PatchOnlyTheBoxRooms()
    {
        var mod = new ModBuilder(GameData.RequiredDirectory);
        mod.ItemBoxes.AddRange(ItemBoxRooms.Placements);
        var arcs = mod.BuildSceneArcs();

        var boxArcs = ItemBoxRooms.Placements.SelectMany(p => ItemBoxRooms.GetSceneArcs(p, Table).Select(name => (p.Room, name))).ToArray();
        Assert.Equal(boxArcs.Select(x => x.name).Distinct().Order(StringComparer.Ordinal), arcs.Keys.Order(StringComparer.Ordinal));
        foreach (var (room, name) in boxArcs)
        {
            var before = EventScriptSceneArc.ReadScript(ReadArc(name), room);
            var after = EventScriptSceneArc.ReadScript(new ArcFile(arcs[name]), room);
            var (beforeCode, beforeTriggers) = Shape(before);
            var (afterCode, afterTriggers) = Shape(after);
            Assert.Equal(beforeCode, afterCode.Take(beforeCode.Length));
            Assert.Equal(beforeTriggers, afterTriggers.Take(beforeTriggers.Length));
            Assert.Equal(before.Triggers.Count + 1, after.Triggers.Count);
            Assert.Equal(ItemBoxRooms.ExamineZoneCondition, after.Triggers[^1].ConditionType);
        }
    }

    /// <summary>
    /// A script's instructions (bytes, or opcode and target index for branches) and triggers (condition,
    /// params and target index), independent of where the code is.
    /// </summary>
    private static (string[] Code, string[] Triggers) Shape(EventScriptFile script)
    {
        var builder = script.ToBuilder();
        var index = builder.Instructions.Select((x, i) => (x, i)).ToDictionary(x => x.x, x => x.i);
        var code = builder.Instructions
            .Select(x => x.HasBranchTarget ? $"{x.Opcode} -> {(x.BranchTarget is { } t ? index[t] : -1)}" : Convert.ToHexString(x.Data))
            .ToArray();
        var triggers = builder.Triggers
            .Select(x => $"{x.ConditionType} {x.Param1} {x.Param2} -> {(x.Target is { } t ? index[t] : -1)}")
            .ToArray();
        return (code, triggers);
    }

    [GameDataFact]
    public void Randomize_WritesSceneArcsIntoTheMod()
    {
        var randomizer = new Re0Randomizer();
        var input = new RandomizerInput { Seed = 35825, Configuration = RandomizerConfiguration.FromJson("""{"doors/randomize": true}""") };
        var generation = randomizer.Generate(input);
        var mod = new ModBuilder(GameData.RequiredDirectory);
        mod.DoorChanges.AddRange(generation.Doors);
        var files = mod.BuildFiles();
        var expected = DoorScriptPatcher.GetSceneArcs(generation.Doors, Table).Select(x => $"nativePC/arc/scene/{x}.arc");
        Assert.Equal(expected.Order(StringComparer.Ordinal), files.Keys.Where(x => x.StartsWith("nativePC/arc/scene/", StringComparison.Ordinal)));

        // Without door randomization no scene archive is written.
        var off = new ModBuilder(GameData.RequiredDirectory);
        Assert.DoesNotContain(off.BuildFiles().Keys, x => x.Contains("/scene/", StringComparison.Ordinal));
    }

    [GameDataFact]
    public void SpoilerJson_DoorsMatchPatchedSceneArcs()
    {
        foreach (var (seed, rooms) in new[] { (35825, 0.0), (7, 1.0) })
        {
            var randomizer = new Re0Randomizer();
            var input = new RandomizerInput
            {
                Seed = seed,
                Configuration = RandomizerConfiguration.FromJson($$"""{"doors/randomize": true, "doors/rooms-percent": {{rooms * 100}}}"""),
            };
            var output = randomizer.Randomize(input, new Re0RandomizerOptions { GameInputPath = GameData.RequiredDirectory });
            var generation = randomizer.Generate(input);
            var json = JsonNode.Parse(SpoilerJson.Create(RealMap, seed, generation, "test"))!;
            var doors = json["doors"]!.AsArray();
            Assert.NotEmpty(doors);

            var zipBytes = output.Assets.Single(x => x.FileName.EndsWith(".zip")).Data;
            var mod = SeedZip.ReadMod(zipBytes);
            var sceneEntries = mod
                .Where(x => x.Key.StartsWith("nativePC/arc/scene/", StringComparison.Ordinal))
                .ToDictionary(x => Path.GetFileNameWithoutExtension(x.Key), x => new ArcFile(x.Value), StringComparer.Ordinal);

            var expectedArcs = doors
                .Select(x => (string)x!["room"]!)
                .Distinct(StringComparer.Ordinal)
                .SelectMany(r => Table.GetRoom(r)!.SceneArcs)
                .Order(StringComparer.Ordinal)
                .ToArray();
            Assert.Equal(expectedArcs, sceneEntries.Keys.Order(StringComparer.Ordinal));

            // The start room is in the mod's mod.ini.
            Assert.NotNull(json["start"]);
            Assert.Contains("\nstart=", System.Text.Encoding.ASCII.GetString(mod[Re0Randomizer.ModIniFileName]));

            foreach (var entry in doors)
            {
                var room = (string)entry!["room"]!;
                var oldTarget = (string)entry["oldTarget"]!;
                var oldTargetEntry = (int)entry["oldTargetEntry"]!;
                if ((bool)entry["sealed"]!)
                {
                    Assert.Null(entry["newTarget"]);
                    continue;
                }
                var newTarget = (string)entry["newTarget"]!;
                var newTargetEntry = (int)entry["newTargetEntry"]!;
                var offsets = entry["offsets"]!.AsArray().Select(x => (int)x!).ToArray();
                Assert.NotEmpty(offsets);

                var expectedOld = new EventScriptDoorTarget((ushort)RoomIds.GetIndex(oldTarget), (byte)oldTargetEntry);
                var expectedNew = new EventScriptDoorTarget((ushort)RoomIds.GetIndex(newTarget), (byte)newTargetEntry);

                foreach (var arcName in Table.GetRoom(room)!.SceneArcs)
                {
                    var vanillaScript = EventScriptSceneArc.ReadScript(ReadArc(arcName), room);
                    var patchedScript = EventScriptSceneArc.ReadScript(sceneEntries[arcName], room);
                    foreach (var offset in offsets)
                    {
                        Assert.True(vanillaScript.TryGetInstructionAtOffset(offset, out var vanillaInstruction));
                        Assert.Equal(expectedOld, vanillaInstruction.DoorTarget);
                        Assert.True(patchedScript.TryGetInstructionAtOffset(offset, out var patchedInstruction));
                        Assert.Equal(EventScriptOpcode.door, patchedInstruction.Opcode);
                        Assert.Equal(expectedNew, patchedInstruction.DoorTarget);
                    }
                }
            }
        }
    }

    private static HashSet<EventScriptOpcode> GetReachableOpcodes(EventScriptFile.Builder builder, EventScriptBuilderInstruction start)
    {
        var index = builder.Instructions.Select((x, i) => (x, i)).ToDictionary(x => x.x, x => x.i);
        var result = new HashSet<EventScriptOpcode>();
        var visited = new HashSet<int>();
        var stack = new Stack<int>([index[start]]);
        while (stack.TryPop(out var i))
        {
            if (i >= builder.Instructions.Count || !visited.Add(i))
                continue;
            var instruction = builder.Instructions[i];
            result.Add(instruction.Opcode);
            if (instruction.BranchTarget != null)
                stack.Push(index[instruction.BranchTarget]);
            if (!EventScriptOpcodes.IsTerminatorOpcode(instruction.Opcode))
                stack.Push(i + 1);
        }
        return result;
    }
}
