using IntelOrca.Biohazard.BioRand.RE0.Doors;
using IntelOrca.Biohazard.BioRand.RE0.Mod;
using IntelOrca.Biohazard.Mt.EventScript;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>
/// <see cref="DoorScriptPatcher.Patch"/> on a small made-up script.
/// </summary>
public sealed class DoorScriptPatcherTests
{
    /// <summary>
    /// T0: door_camera to room 17:1 (cut 4), then a door to 5:0. T1: a second door to 5:0, after a
    /// branch over it.
    /// </summary>
    private static EventScriptFile CreateScript()
    {
        var builder = new EventScriptFile.Builder();
        var doorCamera = EventScriptBuilderInstruction.CreateDoorCamera(17, 1, 5, 0, 4);
        var door = EventScriptBuilderInstruction.CreateDoor(5, 0, 12, 0);
        var end = new EventScriptBuilderInstruction(EventScriptOpcode.exit);
        var start = EventScriptBuilderInstruction.CreateResFlag(10);
        var skip = EventScriptBuilderInstruction.CreateBranch(EventScriptOpcode.je, end);
        var door2 = EventScriptBuilderInstruction.CreateDoor(5, 0, 12, 0);
        var end2 = new EventScriptBuilderInstruction(EventScriptOpcode.exit);
        builder.Instructions.AddRange([doorCamera, door, end, start, skip, door2, end2]);
        builder.Triggers.Add(new EventScriptBuilderTrigger(EventScriptConditionType.DoorInteract, doorCamera, 0, 0));
        builder.Triggers.Add(new EventScriptBuilderTrigger(EventScriptConditionType.DoorInteract, start, 1, 0));
        return builder.ToEventScriptFile();
    }

    private static DoorChange Change(EventScriptFile script, int roomId, int entry, int newRoomId, int newEntry, params int[] instructionIndices) =>
        new("tr0f", 0, "old", "new", roomId, entry, newRoomId, newEntry, [.. instructionIndices.Select(i => script.Instructions[i].Offset)]);

    [Fact]
    public void Patch_FindsDoorsByVanillaOffset_AfterCameraDoorShrinks()
    {
        var script = CreateScript();
        // The door_camera comes first: converting it to a door moves every later instruction 2
        // bytes back, so the later doors must be found by their vanilla offsets before that.
        var patched = DoorScriptPatcher.Patch(script,
        [
            Change(script, 17, 1, 4, 0, 0),
            Change(script, 5, 0, 36, 2, 1, 5),
        ]);

        Assert.Equal(script.Data.Length - 2, patched.Data.Length);
        Assert.Equal(script.Instructions.Count, patched.Instructions.Count);
        var doors = patched.GetDoors();
        Assert.Equal(3, doors.Count);

        // The camera cut belongs to the vanilla target room, so the door_camera becomes a door.
        Assert.Equal(EventScriptOpcode.door, doors[0].Opcode);
        Assert.Null(doors[0].CameraCut);
        Assert.Equal(new EventScriptDoorTarget(4, 0), doors[0].Target);
        Assert.Equal((5, 0), (doors[0].DoorModelId, doors[0].DoorDirection));

        Assert.All(doors.Skip(1), x => Assert.Equal(new EventScriptDoorTarget(36, 2), x.Target));
        Assert.All(doors.Skip(1), x => Assert.Equal((12, 0), (x.DoorModelId, x.DoorDirection)));

        // Triggers and the branch still point at the same instructions.
        Assert.Equal((uint)patched.Instructions[0].Offset, patched.Triggers[0].CodeOffset);
        Assert.Equal((uint)patched.Instructions[3].Offset, patched.Triggers[1].CodeOffset);
        Assert.Equal(patched.Data.ToArray(), patched.ToBuilder().ToEventScriptFile().Data.ToArray());
    }

    [Fact]
    public void Patch_PlainDoor_OnlyChangesTargetBytes()
    {
        var script = CreateScript();
        var change = Change(script, 5, 0, 99, 3, 1);
        var patched = DoorScriptPatcher.Patch(script, [change]).Data.ToArray();
        var vanilla = script.Data.ToArray();
        Assert.Equal(vanilla.Length, patched.Length);
        var offset = change.Offsets[0];
        var changed = Enumerable.Range(0, vanilla.Length).Where(i => vanilla[i] != patched[i]).ToArray();
        Assert.All(changed, i => Assert.InRange(i, offset + 2, offset + 4));
        Assert.Equal(new EventScriptDoorTarget(5, 0), new EventScriptFile(patched).Instructions[5].DoorTarget);
    }

    private static DoorChange Seal(EventScriptFile script, int roomId, int entry, params int[] instructionIndices) =>
        new("tr0f", 0, "old", null, roomId, entry, -1, -1, [.. instructionIndices.Select(i => script.Instructions[i].Offset)]);

    [Fact]
    public void Patch_SealedDoor_PointsItsTriggerAtTheLockedMessage()
    {
        var script = CreateScript();
        var patched = DoorScriptPatcher.Patch(script, [Seal(script, 5, 0, 5)]);
        var vanilla = script.Data.ToArray();
        var bytes = patched.Data.ToArray();

        // "mes_common 14, 0; exit" is added at the end, and only T1's code offset changes.
        var added = patched.Instructions.Skip(script.Instructions.Count).ToArray();
        Assert.Equal([EventScriptOpcode.mes_common, EventScriptOpcode.exit], added.Select(x => x.Opcode));
        Assert.Equal((byte)DoorScriptPatcher.LockedMessage, Convert.ToByte(added[0].GetOperandValue(0)));
        Assert.Equal((byte)0, Convert.ToByte(added[0].GetOperandValue(1)));
        Assert.Equal(vanilla.Length, added[0].Offset);
        Assert.Equal(vanilla.Length + added.Sum(x => x.Data.Length), bytes.Length);

        var trigger1 = EventScriptFile.HeaderSize + EventScriptFile.TriggerSize + 4;
        var changed = Enumerable.Range(0, vanilla.Length).Where(i => vanilla[i] != bytes[i]).ToArray();
        Assert.All(changed, i => Assert.InRange(i, trigger1, trigger1 + 3));
        Assert.Equal((uint)added[0].Offset, patched.Triggers[1].CodeOffset);
        Assert.Equal(script.Triggers[0].CodeOffset, patched.Triggers[0].CodeOffset);

        // The door itself is left as it was.
        Assert.Equal(new EventScriptDoorTarget(5, 0), patched.Instructions[5].DoorTarget);
        Assert.Equal(patched.Data.ToArray(), patched.ToBuilder().ToEventScriptFile().Data.ToArray());
    }

    [Fact]
    public void Patch_SealedAndRetargetedDoors_InOneScript()
    {
        var script = CreateScript();
        var patched = DoorScriptPatcher.Patch(script, [Change(script, 17, 1, 4, 0, 0), Seal(script, 5, 0, 5)]);
        Assert.Equal(new EventScriptDoorTarget(4, 0), patched.GetDoors()[0].Target);
        var message = patched.Instructions[^2];
        Assert.Equal(EventScriptOpcode.mes_common, message.Opcode);
        Assert.Equal((uint)message.Offset, patched.Triggers[1].CodeOffset);
        Assert.Equal((uint)patched.Instructions[0].Offset, patched.Triggers[0].CodeOffset);
    }

    [Fact]
    public void Patch_SealedDoorSharingItsTrigger_Throws()
    {
        // T0 runs the door_camera and the door after it: sealing one would seal both.
        var script = CreateScript();
        Assert.Throws<InvalidOperationException>(() => DoorScriptPatcher.Patch(script, [Seal(script, 5, 0, 1)]));
    }

    [Fact]
    public void Patch_WrongVanillaTarget_Throws()
    {
        var script = CreateScript();
        Assert.Throws<InvalidOperationException>(() => DoorScriptPatcher.Patch(script, [Change(script, 6, 0, 4, 0, 1)]));
        Assert.Throws<InvalidOperationException>(() => DoorScriptPatcher.Patch(script, [Change(script, 5, 0, 4, 0, 2)]));
    }
}
