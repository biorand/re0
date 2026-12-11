using System.Collections.Immutable;
using System.Globalization;
using System.Numerics;
using System.Text;
using System.Text.Json;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;

namespace IntelOrca.Biohazard.BioRand.RE0.Randomization;

public static class EnemySpawnRules
{
    public const float MinClearance = 60;
    public const float EntryDistance = 250;
    public const float SaveDistance = 150;
    public const float ObjectDistance = 75;
    public const float EnemySpacing = 100;
    public const float PointSpacing = 100;
    public const float DoorZoneMargin = 100;
    public const float EventZoneMargin = 50;
    public const float MaxFloorSlope = 10;
    public const int MaxPointsPerRoom = 24;
}

public sealed record EnemySpawnPoint(Vector3 Position, float Clearance);

public sealed record EnemySpawnRoom(string Room, int Records, int FixedRecords, ImmutableArray<EnemySpawnPoint> Points)
{
    public int RoomId => RoomIds.GetIndex(Room);
}

public sealed class EnemySpawnTable
{
    public const string FileName = "enemy-spawns.json";

    private static EnemySpawnTable? _embedded;

    public int TableRecords { get; }
    public ImmutableDictionary<string, EnemySpawnRoom> Rooms { get; }

    public EnemySpawnTable(int tableRecords, IEnumerable<EnemySpawnRoom> rooms)
    {
        TableRecords = tableRecords;
        Rooms = rooms.ToImmutableDictionary(x => x.Room, StringComparer.Ordinal);
    }

    public static EnemySpawnTable Empty { get; } = new(0, []);

    public static EnemySpawnTable LoadEmbedded() => _embedded ??= FromJson(EmbeddedData.GetText(FileName));

    public EnemySpawnRoom? GetRoom(string room) => Rooms.TryGetValue(room, out var r) ? r : null;

    public static EnemySpawnTable FromJson(string json)
    {
        using var doc = JsonDocument.Parse(json);
        var rooms = new List<EnemySpawnRoom>();
        foreach (var room in doc.RootElement.GetProperty("rooms").EnumerateObject())
        {
            var points = room.Value.GetProperty("points").EnumerateArray()
                .Select(p => new EnemySpawnPoint(new Vector3(p[0].GetSingle(), p[1].GetSingle(), p[2].GetSingle()), p[3].GetSingle()))
                .ToImmutableArray();
            rooms.Add(new EnemySpawnRoom(
                room.Name,
                room.Value.GetProperty("records").GetInt32(),
                room.Value.GetProperty("fixedRecords").GetInt32(),
                points));
        }
        return new EnemySpawnTable(doc.RootElement.GetProperty("tableRecords").GetInt32(), rooms);
    }

    public string ToJson(string source)
    {
        var sb = new StringBuilder();
        sb.Append("{\n");
        sb.Append(CultureInfo.InvariantCulture, $"  \"source\": {JsonSerializer.Serialize(source)},\n");
        sb.Append(CultureInfo.InvariantCulture, $"  \"tableRecords\": {TableRecords},\n");
        sb.Append("  \"rooms\": {\n");
        var rooms = Rooms.Values.OrderBy(x => x.RoomId).ToArray();
        for (var i = 0; i < rooms.Length; i++)
        {
            var r = rooms[i];
            var points = string.Join(", ", r.Points.Select(p =>
                $"[{Format(p.Position.X)}, {Format(p.Position.Y)}, {Format(p.Position.Z)}, {Format(p.Clearance)}]"));
            sb.Append(CultureInfo.InvariantCulture,
                $"    \"{r.Room}\": {{\"records\": {r.Records}, \"fixedRecords\": {r.FixedRecords}, \"points\": [{points}]}}");
            sb.Append(i == rooms.Length - 1 ? "\n" : ",\n");
        }
        sb.Append("  }\n}\n");
        return sb.ToString();

        static string Format(float f)
        {
            var value = Math.Round(f, 1);
            return (value == 0 ? 0 : value).ToString("0.#", CultureInfo.InvariantCulture);
        }
    }
}
