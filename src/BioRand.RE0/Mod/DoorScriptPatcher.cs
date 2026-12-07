using IntelOrca.Biohazard.BioRand.RE0.Doors;
using IntelOrca.Biohazard.Mt.Arc;
using IntelOrca.Biohazard.Mt.EventScript;

namespace IntelOrca.Biohazard.BioRand.RE0.Mod;

/// <summary>
/// Writes door changes into the room scripts (<c>.bes2</c>). The game only loads a room script from
/// its scene archive, <c>nativePC/arc/scene/&lt;room&gt;.arc</c>, and variant rooms
/// (<c>bgchange.bct2</c>) pack their own copy of the base room's script, so a changed script is
/// written into every archive that holds it. See the Door Target Patching wiki page.
/// </summary>
public static class DoorScriptPatcher
{
    /// <summary>
    /// The scene archives, relative to <c>nativePC</c>.
    /// </summary>
    public const string SceneArcDirectory = "arc/scene";

    public static string GetSceneArcPath(string name) => $"{SceneArcDirectory}/{name}.arc";

    /// <summary>
    /// Common message (<c>message_commonmsg</c>) "It is locked.", shown by a sealed door.
    /// </summary>
    public const byte LockedMessage = 14;

    /// <summary>
    /// Changes the target room and entry of every opcode of the given doors, and seals the sealed
    /// ones. The opcodes are found by their offsets in the vanilla script, all before anything is
    /// patched (converting a <c>door_camera</c> to a <c>door</c> moves every later instruction), and
    /// each must still lead to the door's vanilla target. Only the target operands change, except
    /// that a <c>door_camera</c> becomes a plain <c>door</c>: its camera cut belongs to its vanilla
    /// target room, which the new room may not have.
    /// </summary>
    /// <remarks>
    /// A sealed door keeps its opcode, but the trigger that runs it (the door the player examines) is
    /// pointed at a block added at the end of the script, <c>mes_common 14, 0; exit</c>: the common
    /// "It is locked." message. Nothing else in the trigger runs (key checks, flags). Instructions
    /// are only added at the end, so every other offset stays the same.
    /// </remarks>
    public static EventScriptFile Patch(EventScriptFile script, IEnumerable<DoorChange> changes)
    {
        var builder = script.ToBuilder();
        var byOffset = builder.ComputeInstructionOffsets().ToDictionary(x => x.Value, x => x.Key);
        var resolved = new List<(EventScriptBuilderInstruction Instruction, DoorChange Change)>();
        foreach (var change in changes)
        {
            var oldTarget = new EventScriptDoorTarget((ushort)change.OldTargetRoomId, (byte)change.OldTargetEntry);
            foreach (var offset in change.Offsets)
            {
                if (!byOffset.TryGetValue(offset, out var instruction) || !instruction.IsDoor)
                    throw new InvalidOperationException($"{change.Room}: no door opcode at 0x{offset:X4}.");
                if (instruction.DoorTarget != oldTarget)
                    throw new InvalidOperationException($"{change.Room}: the door at 0x{offset:X4} leads to {instruction.DoorTarget}, expected {oldTarget}.");
                resolved.Add((instruction, change));
            }
        }

        // The triggers of sealed doors, before any trigger or door is changed.
        var sealedTriggers = new List<EventScriptBuilderTrigger>();
        foreach (var group in resolved.Where(x => x.Change.IsSealed).GroupBy(x => x.Change))
        {
            var doors = group.Select(x => x.Instruction).ToHashSet();
            var triggers = Enumerable.Range(0, builder.Triggers.Count)
                .Where(t => builder.FindDoorsReachableFromTrigger(t).Any(doors.Contains))
                .ToArray();
            if (triggers.Length == 0)
                throw new InvalidOperationException($"{group.Key.Room}: no trigger runs door {group.Key.DoorId}.");
            foreach (var t in triggers)
            {
                var trigger = builder.Triggers[t];
                if (trigger.ConditionType != DoorTableDoor.ExamineTrigger)
                    throw new InvalidOperationException($"{group.Key.Room}: door {group.Key.DoorId} is run by trigger {t}, which is not a door the player examines.");
                if (!builder.FindDoorsReachableFromTrigger(t).All(doors.Contains))
                    throw new InvalidOperationException($"{group.Key.Room}: trigger {t} of door {group.Key.DoorId} also runs another door.");
                sealedTriggers.Add(trigger);
            }
        }

        foreach (var (instruction, change) in resolved)
        {
            if (change.IsSealed)
                continue;
            var newTarget = new EventScriptDoorTarget((ushort)change.NewTargetRoomId, (byte)change.NewTargetEntry);
            builder.PatchDoor(instruction, newTarget, clearCameraCut: instruction.Opcode == EventScriptOpcode.door_camera);
        }

        if (sealedTriggers.Count != 0)
        {
            var message = EventScriptBuilderInstruction.Create(EventScriptOpcode.mes_common, LockedMessage, (byte)0);
            builder.Instructions.Add(message);
            builder.Instructions.Add(new EventScriptBuilderInstruction(EventScriptOpcode.exit));
            foreach (var trigger in sealedTriggers)
                trigger.Target = message;
        }
        return builder.ToEventScriptFile();
    }

    /// <summary>
    /// Gets the scene archives that the changes need, by name (<c>sh00</c>, its variants, ...).
    /// </summary>
    public static IReadOnlyList<string> GetSceneArcs(IEnumerable<DoorChange> changes, DoorTable table) =>
        [.. changes
            .Select(x => x.ScriptRoom)
            .Distinct()
            .SelectMany(x => (table.GetRoom(x) ?? throw new InvalidOperationException($"Unknown room {x}.")).SceneArcs)
            .Order(StringComparer.Ordinal)];

    /// <summary>
    /// Builds the changed scene archives from the vanilla ones in the game folder, by archive name.
    /// Each room script is patched once and the result is written into every archive holding it;
    /// all vanilla copies must be identical. Other archive entries keep their compressed data.
    /// </summary>
    public static SortedDictionary<string, byte[]> BuildSceneArcs(string gamePath, IEnumerable<DoorChange> changes, DoorTable table)
    {
        var changeList = changes.ToArray();
        var missing = GetSceneArcs(changeList, table)
            .Where(x => !File.Exists(ModBuilder.GetNativePath(gamePath, GetSceneArcPath(x))))
            .ToArray();
        if (missing.Length != 0)
        {
            throw new RandomizerUserException(
                "Door randomization needs the game's scene archives, but these are missing: " +
                string.Join(", ", missing.Select(x => $"nativePC/{GetSceneArcPath(x)}")) + ".");
        }

        var result = new SortedDictionary<string, byte[]>(StringComparer.Ordinal);
        foreach (var room in changeList.GroupBy(x => x.ScriptRoom).OrderBy(x => x.Key, StringComparer.Ordinal))
        {
            var tableRoom = table.GetRoom(room.Key)!;
            var baseArc = ReadSceneArc(gamePath, tableRoom.Code);
            var vanilla = EventScriptSceneArc.ReadScript(baseArc, room.Key);
            var patched = Patch(vanilla, room);
            foreach (var name in tableRoom.SceneArcs)
            {
                var arc = name == tableRoom.Code ? baseArc : ReadSceneArc(gamePath, name);
                if (!EventScriptSceneArc.TryReadScript(arc, room.Key, out var copy) || copy == null)
                    throw new InvalidOperationException($"{GetSceneArcPath(name)} does not contain the {room.Key} script.");
                if (!copy.Data.Span.SequenceEqual(vanilla.Data.Span))
                    throw new InvalidOperationException($"The {room.Key} script in {GetSceneArcPath(name)} differs from the one in {GetSceneArcPath(tableRoom.Code)}.");
                result[name] = EventScriptSceneArc.ReplaceScript(arc, room.Key, patched).Data.ToArray();
            }
        }
        return result;
    }

    private static ArcFile ReadSceneArc(string gamePath, string name) =>
        new(File.ReadAllBytes(ModBuilder.GetNativePath(gamePath, GetSceneArcPath(name))));
}
