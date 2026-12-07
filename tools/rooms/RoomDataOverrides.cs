using System.Text.Json;
using System.Text.Json.Serialization;
using IntelOrca.Biohazard.Mt.Collision;

namespace IntelOrca.Biohazard.BioRand.RE0.Rooms;

public sealed class RoomDataOverrides
{
    public const int SupportedFormat = 1;

    private static readonly JsonSerializerOptions JsonOptions = new()
    {
        PropertyNamingPolicy = JsonNamingPolicy.CamelCase,
        PropertyNameCaseInsensitive = true,
        ReadCommentHandling = JsonCommentHandling.Skip,
        AllowTrailingCommas = true,
    };

    public int Format { get; set; } = SupportedFormat;
    public Dictionary<string, RoomOverride> Rooms { get; set; } = new(StringComparer.Ordinal);

    public static RoomDataOverrides Empty { get; } = new();

    public static RoomDataOverrides LoadIfExists(string path)
    {
        if (!File.Exists(path))
            return Empty;
        return FromJson(File.ReadAllText(path));
    }

    public static RoomDataOverrides FromJson(string json)
    {
        var result = JsonSerializer.Deserialize<RoomDataOverrides>(json, JsonOptions)
            ?? throw new InvalidDataException("Room overrides JSON is empty.");
        if (result.Format != SupportedFormat)
            throw new InvalidDataException($"Unsupported room overrides format {result.Format}; expected {SupportedFormat}.");
        result.Rooms ??= new Dictionary<string, RoomOverride>(StringComparer.Ordinal);
        return result;
    }

    public IReadOnlyList<string> Apply(
        IReadOnlyDictionary<string, RoomDataDocument> documents,
        IReadOnlyDictionary<string, WalkGrid> walkGrids)
    {
        var errors = new List<string>();
        foreach (var (roomCode, ov) in Rooms.OrderBy(kv => kv.Key, StringComparer.Ordinal))
        {
            if (!documents.TryGetValue(roomCode, out var doc))
            {
                errors.Add($"Overrides reference unknown room '{roomCode}'.");
                continue;
            }

            if (ov.Name != null)
                doc.Name = ov.Name;

            if (ov.Tags != null)
            {
                foreach (var tag in ov.Tags)
                {
                    if (!string.IsNullOrWhiteSpace(tag) && !doc.Tags.Contains(tag, StringComparer.Ordinal))
                        doc.Tags.Add(tag);
                }
            }

            if (ov.Notes != null)
            {
                foreach (var note in ov.Notes)
                {
                    if (!string.IsNullOrWhiteSpace(note) && !doc.Notes.Contains(note, StringComparer.Ordinal))
                        doc.Notes.Add(note);
                }
            }

            ApplyEntries(roomCode, doc, ov, walkGrids.GetValueOrDefault(roomCode), errors);
            ApplyZones(roomCode, doc, ov, errors);
            ApplyDoors(roomCode, doc, ov, errors);
            ApplyPickups(roomCode, doc, ov, errors);
            ApplySaveAndItemBox(roomCode, doc, ov, errors);
        }

        return errors;
    }

    private static void ApplyEntries(
        string roomCode,
        RoomDataDocument doc,
        RoomOverride ov,
        WalkGrid? walkGrid,
        List<string> errors)
    {
        if (ov.Entries == null)
            return;

        foreach (var (key, entryOv) in ov.Entries.OrderBy(kv => kv.Key, StringComparer.Ordinal))
        {
            if (!int.TryParse(key, out var idx))
            {
                errors.Add($"{roomCode}: invalid entry override key '{key}'.");
                continue;
            }

            var entry = doc.Entries.FirstOrDefault(e => e.Index == idx);
            if (entry == null)
            {
                errors.Add($"{roomCode}: entry override '{key}' does not match any entry.");
                continue;
            }

            if (entryOv.Label != null)
                entry.Label = entryOv.Label;
            if (entryOv.Character != null)
                entry.Character = entryOv.Character;
            if (entryOv.DemoOnly.HasValue)
                entry.DemoOnly = entryOv.DemoOnly.Value;
            if (entryOv.Note != null)
                entry.Note = entryOv.Note;

            if (entryOv.SnapOverride != null)
            {
                if (entryOv.SnapOverride.Length != 2 || walkGrid == null)
                {
                    errors.Add($"{roomCode}: entry {idx} snapOverride must be a 2-element [cellX, cellZ] array.");
                    continue;
                }

                var cx = entryOv.SnapOverride[0];
                var cz = entryOv.SnapOverride[1];
                var matchedLevel = walkGrid.Levels.FirstOrDefault(l => l.IsWalkable(cx, cz));
                if (matchedLevel == null || !matchedLevel.TryGetHeight(cx, cz, out var cellY))
                {
                    errors.Add($"{roomCode}: entry {idx} snapOverride cell [{cx}, {cz}] is not walkable.");
                    continue;
                }

                var center = walkGrid.GetCellCenter(cx, cz, cellY);
                entry.SnappedCell = [cx, cz];
                entry.FloorLevel = matchedLevel.Level;
                entry.SnappedPos = [RoomDataJson.RoundCoord(center.X), RoomDataJson.RoundCoord(center.Y), RoomDataJson.RoundCoord(center.Z)];
                entry.Walkable = entry.Pos != null &&
                    walkGrid.TryWorldToCell(entry.Pos[0], entry.Pos[2], out var px, out var pz) &&
                    px == cx && pz == cz;
                if (entry.Pos != null)
                {
                    var dx = center.X - entry.Pos[0];
                    var dz = center.Z - entry.Pos[2];
                    entry.SnapDistance = RoomDataJson.RoundCoord(MathF.Sqrt(dx * dx + dz * dz));
                }
            }
        }
    }

    private static void ApplyZones(string roomCode, RoomDataDocument doc, RoomOverride ov, List<string> errors)
    {
        if (ov.Zones == null)
            return;

        foreach (var (key, zoneOv) in ov.Zones.OrderBy(kv => kv.Key, StringComparer.Ordinal))
        {
            if (!int.TryParse(key, out var idx))
            {
                errors.Add($"{roomCode}: invalid zone override key '{key}'.");
                continue;
            }

            var zone = doc.Zones.FirstOrDefault(z => z.Index == idx);
            if (zone == null)
            {
                errors.Add($"{roomCode}: zone override '{key}' does not match any zone.");
                continue;
            }

            if (zoneOv.Label != null)
                zone.Label = zoneOv.Label;
            if (zoneOv.Note != null)
                zone.Note = zoneOv.Note;
            if (zoneOv.Approach != null)
            {
                if (zoneOv.Approach.Length != 3)
                {
                    errors.Add($"{roomCode}: zone {idx} approach must have 3 coordinates.");
                    continue;
                }
                zone.Approach = [.. zoneOv.Approach.Select(RoomDataJson.RoundCoord)];
            }
        }
    }

    private static void ApplyDoors(string roomCode, RoomDataDocument doc, RoomOverride ov, List<string> errors)
    {
        if (ov.Doors == null)
            return;

        foreach (var (key, doorOv) in ov.Doors.OrderBy(kv => kv.Key, StringComparer.Ordinal))
        {
            if (!int.TryParse(key, out var doorId))
            {
                errors.Add($"{roomCode}: invalid door override key '{key}'.");
                continue;
            }

            var door = doc.Doors.FirstOrDefault(d => d.DoorId == doorId);
            if (door == null)
            {
                errors.Add($"{roomCode}: door override '{key}' does not match any door.");
                continue;
            }

            if (doorOv.Label != null)
                door.Label = doorOv.Label;
            if (doorOv.Note != null)
                door.Note = doorOv.Note;
        }
    }

    private static void ApplyPickups(string roomCode, RoomDataDocument doc, RoomOverride ov, List<string> errors)
    {
        if (ov.Pickups == null)
            return;

        foreach (var (key, pickupOv) in ov.Pickups.OrderBy(kv => kv.Key, StringComparer.Ordinal))
        {
            if (!int.TryParse(key, out var pickupId))
            {
                errors.Add($"{roomCode}: invalid pickup override key '{key}'.");
                continue;
            }

            var pickup = doc.Pickups.FirstOrDefault(p => p.Id == pickupId);
            if (pickup == null)
            {
                errors.Add($"{roomCode}: pickup override '{key}' does not match any pickup.");
                continue;
            }

            if (pickupOv.Label != null)
                pickup.Label = pickupOv.Label;
            if (pickupOv.Note != null)
                pickup.Note = pickupOv.Note;
            if (pickupOv.Placeholder.HasValue)
            {
                pickup.Placeholder = pickupOv.Placeholder.Value;
                pickup.OnFloor = !pickup.Placeholder &&
                    pickup.SnapDistance is float d &&
                    d <= RoomDataGenerator.PickupFloorReach;
            }
            if (pickupOv.Approach != null)
            {
                if (pickupOv.Approach.Length != 3)
                {
                    errors.Add($"{roomCode}: pickup {pickupId} approach must have 3 coordinates.");
                    continue;
                }
                pickup.Approach = [.. pickupOv.Approach.Select(RoomDataJson.RoundCoord)];
            }
        }
    }

    private static void ApplySaveAndItemBox(string roomCode, RoomDataDocument doc, RoomOverride ov, List<string> errors)
    {
        if (ov.Save != null)
        {
            if (doc.Save == null)
            {
                errors.Add($"{roomCode}: save override specified for a room with no save point.");
            }
            else
            {
                if (ov.Save.Label != null)
                    doc.Save.Label = ov.Save.Label;
                if (ov.Save.Note != null)
                    doc.Save.Note = ov.Save.Note;
                if (ov.Save.Approach != null)
                {
                    if (ov.Save.Approach.Length != 3)
                        errors.Add($"{roomCode}: save approach must have 3 coordinates.");
                    else
                        doc.Save.Approach = [.. ov.Save.Approach.Select(RoomDataJson.RoundCoord)];
                }
            }
        }

        if (ov.ItemBox != null)
        {
            doc.ItemBox = new RoomItemBoxData
            {
                Pos = ov.ItemBox.Pos?.Select(RoomDataJson.RoundCoord).ToArray(),
                Label = ov.ItemBox.Label,
                Note = ov.ItemBox.Note,
            };
        }
    }
}

public sealed class RoomOverride
{
    public string? Name { get; set; }
    public List<string>? Tags { get; set; }
    public List<string>? Notes { get; set; }
    public Dictionary<string, RoomEntryOverride>? Entries { get; set; }
    public Dictionary<string, RoomZoneOverride>? Zones { get; set; }
    public Dictionary<string, RoomDoorOverride>? Doors { get; set; }
    public Dictionary<string, RoomPickupOverride>? Pickups { get; set; }
    public RoomSaveOverride? Save { get; set; }
    public RoomItemBoxData? ItemBox { get; set; }
}

public sealed class RoomEntryOverride
{
    public string? Label { get; set; }
    public string? Character { get; set; }
    public bool? DemoOnly { get; set; }
    public string? Note { get; set; }
    public int[]? SnapOverride { get; set; }
}

public sealed class RoomZoneOverride
{
    public string? Label { get; set; }
    public string? Note { get; set; }
    public float[]? Approach { get; set; }
}

public sealed class RoomDoorOverride
{
    public string? Label { get; set; }
    public string? Note { get; set; }
}

public sealed class RoomPickupOverride
{
    public string? Label { get; set; }
    public bool? Placeholder { get; set; }
    public string? Note { get; set; }
    public float[]? Approach { get; set; }
}

public sealed class RoomSaveOverride
{
    public string? Label { get; set; }
    public string? Note { get; set; }
    public float[]? Approach { get; set; }
}
