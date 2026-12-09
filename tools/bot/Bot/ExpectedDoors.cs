using System.Text.Json;

namespace IntelOrca.Biohazard.BioRand.RE0.Bot;

public sealed record ExpectedDoor(
    RoomMap Room,
    RoomDoor Door,
    string VanillaTarget,
    int VanillaEntry,
    string? Target,
    int? TargetRoomId,
    int? TargetEntry,
    bool Sealed,
    bool Randomized)
{
    public string Key => $"{Room.Id}/{Door.DoorId}";

    public string ExpectedText => Sealed ? "sealed" : $"{Target}:{TargetEntry}";
}

public sealed record SpoilerDoorChange(string Room, int Door, string? NewTarget, int? NewTargetEntry, bool Sealed);

public static class ExpectedDoors
{
    public static IReadOnlyList<SpoilerDoorChange> ReadSpoilerDoors(string spoilerJson)
    {
        using var doc = JsonDocument.Parse(spoilerJson);
        if (!doc.RootElement.TryGetProperty("doors", out var doors) || doors.ValueKind != JsonValueKind.Array)
            return [];
        var result = new List<SpoilerDoorChange>();
        foreach (var d in doors.EnumerateArray())
        {
            result.Add(new SpoilerDoorChange(
                d.GetProperty("room").GetString() ?? "",
                d.GetProperty("door").GetInt32(),
                d.TryGetProperty("newTarget", out var t) && t.ValueKind == JsonValueKind.String ? t.GetString() : null,
                d.TryGetProperty("newTargetEntry", out var e) && e.ValueKind == JsonValueKind.Number ? e.GetInt32() : null,
                d.TryGetProperty("sealed", out var s) && s.ValueKind == JsonValueKind.True));
        }
        return result;
    }

    public static IReadOnlyList<string> ReadSpoilerRooms(string spoilerJson)
    {
        using var doc = JsonDocument.Parse(spoilerJson);
        if (!doc.RootElement.TryGetProperty("rooms", out var rooms) || rooms.ValueKind != JsonValueKind.Array)
            return [];
        return [.. rooms.EnumerateArray().Select(r => r.GetString()).OfType<string>()];
    }

    public static IReadOnlyList<ExpectedDoor> Build(
        RoomCatalog catalog,
        IEnumerable<string> roomIds,
        IReadOnlyList<SpoilerDoorChange> changes)
    {
        var byKey = changes.ToDictionary(c => $"{c.Room}/{c.Door}", StringComparer.OrdinalIgnoreCase);
        var result = new List<ExpectedDoor>();
        foreach (var id in roomIds.Distinct(StringComparer.OrdinalIgnoreCase))
        {
            var room = catalog.Get(id) ?? throw new ArgumentException($"Unknown room '{id}'.");
            foreach (var door in room.Doors.OrderBy(d => d.DoorId))
            {
                if (!byKey.TryGetValue($"{room.CanonicalId}/{door.DoorId}", out var change))
                    byKey.TryGetValue($"{room.Id}/{door.DoorId}", out change);
                if (change is null)
                {
                    result.Add(new ExpectedDoor(room, door, door.Target, door.TargetEntry,
                        door.Target, door.TargetRoomId, door.TargetEntry, Sealed: false, Randomized: false));
                    continue;
                }
                int? targetRoomId = change.NewTarget is null ? null : catalog.Get(change.NewTarget)?.RoomId;
                result.Add(new ExpectedDoor(room, door, door.Target, door.TargetEntry,
                    change.NewTarget, targetRoomId, change.NewTargetEntry, change.Sealed, Randomized: true));
            }
        }
        return result;
    }
}
