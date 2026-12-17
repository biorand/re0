using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.Mt.Arrange;

namespace IntelOrca.Biohazard.BioRand.RE0.Mod;

public sealed record ArrangeAddition(int RoomId, int Index, ArrangeBuilderEntry Entry)
{
    public string Table { get; init; } = LocTbl.Normal;

    public string? Description { get; init; }

    public override string ToString() =>
        $"{Table} room {RoomIds.GetCode(RoomId)} ({RoomId}) new record {Index}" + (Description is null ? "" : $" ({Description})");

    public static ArrangeFile ApplyAll(ArrangeFile table, IEnumerable<ArrangeAddition> additions)
    {
        var builder = table.ToBuilder();
        foreach (var addition in additions.OrderBy(x => x.RoomId).ThenBy(x => x.Index))
        {
            var room = builder.FindRoom(addition.RoomId)
                ?? throw new InvalidOperationException($"{addition}: the room is not in the table.");
            if (addition.Index != room.Entries.Count)
                throw new InvalidOperationException($"{addition}: the room has {room.Entries.Count} records, so the next one is {room.Entries.Count}.");
            room.Entries.Add(addition.Entry.Clone());
        }
        return builder.ToArrangeFile();
    }
}
