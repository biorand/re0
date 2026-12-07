using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;
using IntelOrca.Biohazard.Mt.Arrange;

namespace IntelOrca.Biohazard.BioRand.RE0.Mod;

/// <summary>
/// Turns item placements into edits of the Normal placement table. A map location id is the
/// record's index in its room's block of <c>arrange\loctbl0100</c>, so each placement changes the
/// item id and amount of that <c>0x71</c> record in place.
/// </summary>
public static class ItemArrangeEdits
{
    public static IReadOnlyList<ArrangeEdit> Create(Map map, IEnumerable<ItemPlacement> placements)
    {
        var result = new List<ArrangeEdit>();
        foreach (var placement in placements)
        {
            var room = map.GetRoom(placement.Room)
                ?? throw new InvalidOperationException($"{placement.Location}: unknown room.");
            var location = room.Items.FirstOrDefault(x => x.Id == placement.LocationId)
                ?? throw new InvalidOperationException($"{placement.Location}: unknown location.");

            // Fixed locations keep their vanilla item; this includes the script pickups, which
            // are not in the table at all.
            if (location.Fixed)
            {
                if (placement.ItemId != location.Item)
                    throw new InvalidOperationException($"{placement.Location}: fixed location holds {placement.ItemId}, not its vanilla item {location.Item}.");
                continue;
            }

            var roomId = RoomIds.GetIndex(room.GameId);
            if (location.Item is not int vanillaItem || vanillaItem is < 0 or > byte.MaxValue)
                throw new InvalidOperationException($"{placement.Location}: the location has no vanilla item.");

            var edit = new ArrangeEdit(roomId, location.Id)
            {
                Table = LocTbl.Normal,
                ExpectedEntityType = ArrangeEntityType.Item,
                ExpectedSubType = (byte)vanillaItem,
                Description = placement.Location,
            };
            if (placement.IsEmpty)
            {
                // No item: take the record out the way the game does when it is picked up.
                edit = edit with { EntityType = 0 };
            }
            else
            {
                if (placement.ItemId is < 1 or > byte.MaxValue)
                    throw new InvalidOperationException($"{placement.Location}: item id {placement.ItemId} is out of range.");
                if (placement.Count is < 0 or > ushort.MaxValue)
                    throw new InvalidOperationException($"{placement.Location}: amount {placement.Count} is out of range.");
                edit = edit with { SubType = (byte)placement.ItemId, Amount = (ushort)placement.Count };
            }
            result.Add(edit);
        }
        return result;
    }
}
