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

    /// <summary>
    /// Opcodes that make a door's trigger check something before the door: a flag, a key, the
    /// partner, the scene. A door whose trigger runs none of them opens freely.
    /// </summary>
    private static readonly HashSet<EventScriptOpcode> GateOpcodes =
    [
        EventScriptOpcode.ResFlag, EventScriptOpcode.ResFlagMB, EventScriptOpcode.key_check, EventScriptOpcode.item_check,
        EventScriptOpcode.GetLocalFlag, EventScriptOpcode.PlayerCheck, EventScriptOpcode.SubAreaCheck,
        EventScriptOpcode.InRoomCheck, EventScriptOpcode.TraceCheck, EventScriptOpcode.EnemyDeathTypeAll,
        EventScriptOpcode.SceneCheck, EventScriptOpcode.CheckBgChange,
    ];

    private static string SceneDirectory => ModBuilder.GetNativePath(GameData.RequiredDirectory, DoorScriptPatcher.SceneArcDirectory);

    private static ArcFile ReadArc(string name) => new(File.ReadAllBytes(Path.Combine(SceneDirectory, name + ".arc")));

    private static RandomizerConfiguration DoorConfig(string mode = "coop") =>
        TestMaps.DefaultConfig(RealMap) + RandomizerConfiguration.FromJson($$"""{"doors/randomize": true, "doors/mode": "{{mode}}"}""");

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
    /// Each slot's door is run by one trigger, which the player examines (so it can be sealed by
    /// pointing it elsewhere), runs no other door, and runs no cutscene, pause or partner opcode. Its
    /// trigger checks something before the door exactly when the door table says it is locked, so
    /// the lock moves with the door and a free side opens freely.
    /// </summary>
    [GameDataFact]
    public void Slots_RunByOneExaminedTrigger_LockedAsInTheTable()
    {
        foreach (var slot in DoorRules.GetSlots(RealMap, Table, DoorMode.Coop))
        {
            var builder = EventScriptSceneArc.ReadScript(ReadArc(slot.Room.GameId), slot.Room.GameId).ToBuilder();
            var offsets = builder.ComputeInstructionOffsets();
            var door = offsets.Single(x => x.Value == slot.Script.Offsets.Single()).Key;
            var triggers = Enumerable.Range(0, builder.Triggers.Count)
                .Where(t => builder.FindDoorsReachableFromTrigger(t).Contains(door))
                .ToArray();
            var t = Assert.Single(triggers);
            Assert.Equal((uint)DoorTableDoor.ExamineTrigger, builder.Triggers[t].ConditionType);
            Assert.Single(builder.FindDoorsReachableFromTrigger(t));

            var opcodes = GetReachableOpcodes(builder, builder.Triggers[t].Target!);
            var prelude = opcodes.Where(PreludeOpcodes.Contains).ToArray();
            Assert.True(prelude.Length == 0, $"{slot} (T{t}) runs {string.Join(", ", prelude)}");
            var gates = opcodes.Where(GateOpcodes.Contains).ToArray();
            Assert.True(slot.Script.IsLocked == (gates.Length != 0), $"{slot} (T{t}): locked {slot.Script.IsLocked}, runs {string.Join(", ", opcodes)}");
        }
    }

    /// <summary>
    /// A sealed door shows common message 14, "It is locked.", which no vanilla script uses.
    /// </summary>
    [GameDataFact]
    public void CommonMessage_LockedMessageIsItIsLocked()
    {
        var arc = new ArcFile(File.ReadAllBytes(ModBuilder.GetNativePath(GameData.RequiredDirectory, "arc/message/msg_eng.arc")));
        var index = Enumerable.Range(0, arc.Count).Single(i => arc[i].Path.EndsWith("message_commonmsg_eng", StringComparison.Ordinal));
        var gmd = arc.GetFileData(index).ToArray();
        var count = BitConverter.ToInt32(gmd, 0x14);
        var size = BitConverter.ToInt32(gmd, 0x20);
        var messages = System.Text.Encoding.UTF8.GetString(gmd, gmd.Length - size, size).Split('\0');
        Assert.True(count > DoorScriptPatcher.LockedMessage);
        Assert.Equal("It is locked.", messages[DoorScriptPatcher.LockedMessage].Replace("<CNTR>", "").Trim());
    }

    [GameDataFact]
    public void PatchedSceneArcs_OnlyChangeDoorTargetsAndSealedTriggers()
    {
        var sealedCount = 0;
        foreach (var (seed, mode) in new[] { (35825, "coop"), (7, "solo"), (1, "coop"), (2, "coop"), (3, "solo") })
        {
            var generation = Re0Generator.Generate(RealMap, DoorConfig(mode), seed);
            Assert.NotEmpty(generation.Doors);
            sealedCount += generation.Doors.Count(x => x.IsSealed);
            var arcs = DoorScriptPatcher.BuildSceneArcs(GameData.RequiredDirectory, generation.Doors, Table);

            // Every archive holding a changed script is written, variants included.
            var rooms = generation.Doors.Select(x => x.ScriptRoom).Distinct().ToArray();
            Assert.Equal(rooms.SelectMany(x => Table.GetRoom(x)!.SceneArcs).Order(StringComparer.Ordinal), arcs.Keys);
            Assert.Contains(arcs.Keys, x => !rooms.Contains(x));

            foreach (var (name, data) in arcs)
            {
                var vanillaArc = ReadArc(name);
                var patchedArc = new ArcFile(data);
                var room = rooms.Single(x => Table.GetRoom(x)!.SceneArcs.Contains(name));
                var changes = generation.Doors.Where(x => x.ScriptRoom == room).ToArray();

                // Other entries are untouched.
                Assert.Equal(vanillaArc.Count, patchedArc.Count);
                var scriptIndex = vanillaArc.IndexOf(EventScriptSceneArc.GetArchiveEntryPath(room), EventScriptSceneArc.EventScriptTypeHash);
                for (var i = 0; i < vanillaArc.Count; i++)
                {
                    Assert.Equal(vanillaArc[i].Path, patchedArc[i].Path);
                    if (i != scriptIndex)
                        Assert.True(vanillaArc.GetFileData(i).Span.SequenceEqual(patchedArc.GetFileData(i).Span), $"{name}: {vanillaArc[i].Path} changed");
                }

                // The script round-trips. Only the target operands of the doors that lead somewhere
                // new differ, and the code offset of the triggers of sealed doors, which point at
                // "It is locked." added at the end.
                var vanillaScript = EventScriptSceneArc.ReadScript(vanillaArc, room);
                var vanilla = vanillaScript.Data.ToArray();
                var patched = EventScriptSceneArc.ReadScript(patchedArc, room);
                Assert.Equal(patched.Data.ToArray(), patched.ToBuilder().ToEventScriptFile().Data.ToArray());
                var sealedDoors = changes.Where(x => x.IsSealed).ToArray();
                var sealedTriggers = sealedDoors
                    .Select(x => GetTrigger(vanillaScript, x.Offsets.Single()))
                    .ToHashSet();
                var allowed = changes.Where(x => !x.IsSealed).SelectMany(x => x.Offsets).SelectMany(o => new[] { o + 2, o + 3, o + 4 })
                    .Concat(sealedTriggers.SelectMany(t => Enumerable.Range(EventScriptFile.HeaderSize + (t * EventScriptFile.TriggerSize) + 4, 4)))
                    .ToHashSet();
                var bytes = patched.Data.ToArray();
                for (var i = 0; i < vanilla.Length; i++)
                {
                    if (vanilla[i] != bytes[i])
                        Assert.True(allowed.Contains(i), $"{name}: byte 0x{i:X} changed outside a door target or sealed trigger");
                }
                if (sealedDoors.Length == 0)
                {
                    Assert.Equal(vanilla.Length, bytes.Length);
                }
                else
                {
                    var added = patched.Instructions.Where(x => x.Offset >= vanilla.Length).ToArray();
                    Assert.Equal([EventScriptOpcode.mes_common, EventScriptOpcode.exit], added.Select(x => x.Opcode));
                    Assert.Equal(DoorScriptPatcher.LockedMessage, Convert.ToInt32(added[0].GetOperandValue(0)));
                    Assert.Equal(0, Convert.ToInt32(added[0].GetOperandValue(1)));
                    Assert.Equal(vanilla.Length, added[0].Offset);
                    Assert.Equal(added[1].Offset + added[1].Data.Length, bytes.Length);
                    foreach (var t in sealedTriggers)
                        Assert.Equal((uint)added[0].Offset, patched.Triggers[t].CodeOffset);
                }
                foreach (var change in changes)
                {
                    foreach (var offset in change.Offsets)
                    {
                        Assert.True(patched.TryGetInstructionAtOffset(offset, out var instruction));
                        Assert.Equal(EventScriptOpcode.door, instruction.Opcode);
                        if (change.IsSealed)
                        {
                            Assert.Equal(new EventScriptDoorTarget((ushort)change.OldTargetRoomId, (byte)change.OldTargetEntry), instruction.DoorTarget);
                            continue;
                        }
                        Assert.Equal(new EventScriptDoorTarget((ushort)change.NewTargetRoomId, (byte)change.NewTargetEntry), instruction.DoorTarget);
                        Assert.InRange(change.NewTargetEntry, 0, Table.GetRoom(RoomIds.GetCode(change.NewTargetRoomId))!.EntryCount - 1);
                    }
                }
            }
        }
        Assert.True(sealedCount > 0, "No seed sealed a door.");
    }

    /// <summary>
    /// The one trigger that runs the door at <paramref name="offset"/>.
    /// </summary>
    private static int GetTrigger(EventScriptFile script, int offset)
    {
        var builder = script.ToBuilder();
        var door = builder.ComputeInstructionOffsets().Single(x => x.Value == offset).Key;
        return Enumerable.Range(0, builder.Triggers.Count).Single(t => builder.FindDoorsReachableFromTrigger(t).Contains(door));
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
        var expected = DoorScriptPatcher.GetSceneArcs(generation.Doors, Table).Select(x => $"biorand/arc/scene/{x}.arc");
        Assert.Equal(expected.Order(StringComparer.Ordinal), files.Keys.Where(x => x.StartsWith("biorand/arc/scene/", StringComparison.Ordinal)));

        // Without door randomization no scene archive is written.
        var off = new ModBuilder(GameData.RequiredDirectory);
        Assert.DoesNotContain(off.BuildFiles().Keys, x => x.Contains("/scene/", StringComparison.Ordinal));
    }

    [GameDataFact]
    public void SpoilerJson_DoorsMatchPatchedSceneArcs()
    {
        foreach (var (seed, mode) in new[] { (35825, "coop"), (7, "solo") })
        {
            var randomizer = new Re0Randomizer();
            var input = new RandomizerInput
            {
                Seed = seed,
                Configuration = RandomizerConfiguration.FromJson($$"""{"doors/randomize": true, "doors/mode": "{{mode}}"}"""),
            };
            var output = randomizer.Randomize(input, new Re0RandomizerOptions { GameInputPath = GameData.RequiredDirectory });
            var generation = randomizer.Generate(input);
            var json = JsonNode.Parse(SpoilerJson.Create(RealMap, seed, generation, "test"))!;
            var doors = json["doors"]!.AsArray();
            Assert.NotEmpty(doors);

            var zipBytes = output.Assets.Single(x => x.FileName.EndsWith(".zip")).Data;
            using var archive = new ZipArchive(new MemoryStream(zipBytes), ZipArchiveMode.Read);
            var sceneEntries = archive.Entries
                .Where(x => x.FullName.StartsWith("biorand/arc/scene/", StringComparison.Ordinal))
                .ToDictionary(x => Path.GetFileNameWithoutExtension(x.FullName), x =>
                {
                    using var stream = x.Open();
                    using var ms = new MemoryStream();
                    stream.CopyTo(ms);
                    return new ArcFile(ms.ToArray());
                }, StringComparer.Ordinal);

            var expectedArcs = doors
                .Select(x => (string)x!["room"]!)
                .Distinct(StringComparer.Ordinal)
                .SelectMany(r => Table.GetRoom(r)!.SceneArcs)
                .Order(StringComparer.Ordinal)
                .ToArray();
            Assert.Equal(expectedArcs, sceneEntries.Keys.Order(StringComparer.Ordinal));

            foreach (var entry in doors)
            {
                var room = (string)entry!["room"]!;
                var oldTarget = (string)entry["oldTarget"]!;
                var oldTargetEntry = (int)entry["oldTargetEntry"]!;
                var isSealed = (bool)entry["sealed"]!;
                var offsets = entry["offsets"]!.AsArray().Select(x => (int)x!).ToArray();
                Assert.NotEmpty(offsets);

                var expectedOld = new EventScriptDoorTarget((ushort)RoomIds.GetIndex(oldTarget), (byte)oldTargetEntry);
                if (isSealed)
                {
                    // The door stays, and the trigger that ran it shows "It is locked.".
                    Assert.Null(entry["newTarget"]);
                    foreach (var arcName in Table.GetRoom(room)!.SceneArcs)
                    {
                        var vanillaScript = EventScriptSceneArc.ReadScript(ReadArc(arcName), room);
                        var patchedScript = EventScriptSceneArc.ReadScript(sceneEntries[arcName], room);
                        var trigger = patchedScript.Triggers[GetTrigger(vanillaScript, offsets.Single())];
                        Assert.True(patchedScript.TryGetInstructionAtOffset((int)trigger.CodeOffset, out var message));
                        Assert.Equal(EventScriptOpcode.mes_common, message.Opcode);
                        Assert.Equal(DoorScriptPatcher.LockedMessage, Convert.ToInt32(message.GetOperandValue(0)));
                        Assert.True(patchedScript.TryGetInstructionAtOffset(offsets.Single(), out var door));
                        Assert.Equal(expectedOld, door.DoorTarget);
                    }
                    continue;
                }

                var newTarget = (string)entry["newTarget"]!;
                var newTargetEntry = (int)entry["newTargetEntry"]!;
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
