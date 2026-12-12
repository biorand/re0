using System.Numerics;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.Mt.Arrange;

namespace IntelOrca.Biohazard.BioRand.RE0.Mod;

/// <summary>
/// An in-place change to one record of a placement table (an <c>arrange\loctbl*</c> entry of
/// <c>loctbl.arc</c>). A record is addressed by its room id and its index within that room's
/// block. Only the fields that are set are written; every other byte keeps its vanilla value.
/// </summary>
/// <remarks>
/// Edits never add, remove or reorder records: the game gives every record a save slot by its
/// position in the whole table, so shifting records would break saves made with this table.
/// To take a record out of the game, set <see cref="EntityType"/> to 0, the value the game
/// itself writes when a pickup is taken.
/// </remarks>
public sealed record ArrangeEdit(int RoomId, int Index)
{
    /// <summary>
    /// The table to edit, see <see cref="LocTbl"/>. Item edits only go to Normal; enemy edits go to
    /// Easy, Normal and Hard (<see cref="LocTbl.Campaign"/>).
    /// </summary>
    public string Table { get; init; } = LocTbl.Normal;

    /// <summary>
    /// If set, the record must have this entity type before the edit.
    /// </summary>
    public byte? ExpectedEntityType { get; init; }

    /// <summary>
    /// If set, the record must have this sub type (item id for pickups) before the edit.
    /// </summary>
    public byte? ExpectedSubType { get; init; }

    /// <summary>
    /// If set, the record must have this byte at +0x05 (param 5; enemy state) before the edit.
    /// </summary>
    public byte? ExpectedParam5 { get; init; }

    /// <summary>
    /// If set, the record must have this value at +0x06 (amount; enemy param) before the edit.
    /// </summary>
    public ushort? ExpectedAmount { get; init; }

    public byte? EntityType { get; init; }
    public byte? SubType { get; init; }
    public byte? Flag { get; init; }
    public byte? Param3 { get; init; }
    public byte? Param4 { get; init; }
    public byte? Param5 { get; init; }
    public ushort? Amount { get; init; }
    public Vector3? Position { get; init; }
    public Vector3? Rotation { get; init; }

    /// <summary>
    /// What the edit is for, used in error messages.
    /// </summary>
    public string? Description { get; init; }

    public override string ToString() =>
        $"{Table} room {RoomIds.GetCode(RoomId)} ({RoomId}) record {Index}" + (Description is null ? "" : $" ({Description})");

    /// <summary>
    /// Checks the expected values and writes the set fields to <paramref name="entry"/>.
    /// </summary>
    public void Apply(ArrangeBuilderEntry entry)
    {
        if (ExpectedEntityType is byte expectedType && entry.EntityType != expectedType)
            throw new InvalidOperationException($"{this}: expected entity type 0x{expectedType:X2}, found 0x{entry.EntityType:X2}.");
        if (ExpectedSubType is byte expectedSubType && entry.SubType != expectedSubType)
            throw new InvalidOperationException($"{this}: expected sub type {expectedSubType}, found {entry.SubType}.");
        if (ExpectedParam5 is byte expectedParam5 && entry.Param5 != expectedParam5)
            throw new InvalidOperationException($"{this}: expected param 5 0x{expectedParam5:X2}, found 0x{entry.Param5:X2}.");
        if (ExpectedAmount is ushort expectedAmount && entry.Amount != expectedAmount)
            throw new InvalidOperationException($"{this}: expected amount {expectedAmount}, found {entry.Amount}.");

        if (EntityType is byte entityType)
            entry.EntityType = entityType;
        if (SubType is byte subType)
            entry.SubType = subType;
        if (Flag is byte flag)
            entry.Flag = flag;
        if (Param3 is byte param3)
            entry.Param3 = param3;
        if (Param4 is byte param4)
            entry.Param4 = param4;
        if (Param5 is byte param5)
            entry.Param5 = param5;
        if (Amount is ushort amount)
            entry.Amount = amount;
        if (Position is Vector3 position)
            entry.Position = position;
        if (Rotation is Vector3 rotation)
            entry.Rotation = rotation;
    }

    /// <summary>
    /// Applies edits to a table. Every edit must address an existing record, and a record can
    /// only be edited once.
    /// </summary>
    public static ArrangeFile ApplyAll(ArrangeFile table, IEnumerable<ArrangeEdit> edits)
    {
        var builder = table.ToBuilder();
        var seen = new HashSet<(int, int)>();
        foreach (var edit in edits)
        {
            if (!seen.Add((edit.RoomId, edit.Index)))
                throw new InvalidOperationException($"{edit}: the record is edited more than once.");
            var room = builder.FindRoom(edit.RoomId)
                ?? throw new InvalidOperationException($"{edit}: the room is not in the table.");
            if (edit.Index < 0 || edit.Index >= room.Entries.Count)
                throw new InvalidOperationException($"{edit}: the room has {room.Entries.Count} records.");
            edit.Apply(room.Entries[edit.Index]);
        }
        return builder.ToArrangeFile();
    }
}
