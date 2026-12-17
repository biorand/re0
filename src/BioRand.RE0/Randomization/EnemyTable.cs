using System.Collections.Immutable;
using System.Globalization;
using System.Numerics;
using System.Text;
using System.Text.Json;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.Mt.Arrange;
using IntelOrca.Biohazard.Mt.Collision;

namespace IntelOrca.Biohazard.BioRand.RE0.Randomization;

/// <summary>
/// One vanilla enemy record of a <c>.loc2</c> table. <see cref="EntryIndex"/> is the index within the
/// room record (all entity types counted), so edits keep every record in place.
/// Field meanings are on the Enemy Spawn Format wiki page.
/// </summary>
public sealed record EnemyRecord(
    string Room,
    int EntryIndex,
    byte Type,
    byte EnemyFlag,
    byte ActFlag,
    byte DisplayFlag,
    byte State,
    ushort Param,
    Vector3 Position,
    float? Clearance = null)
{
    public int RoomId => RoomIds.GetIndex(Room);

    public override string ToString() => $"{Room}/{EntryIndex} {EnemyTypes.GetName(Type)}";
}

/// <summary>
/// The vanilla enemy records of a <c>.loc2</c> table, by room. The randomizer reads the embedded copy
/// of <c>arrange\loctbl0100</c> (Normal), <c>data/enemies.json</c>, so it needs no game files.
/// Easy and Hard hold the same enemy records at the same entry indices.
/// </summary>
public sealed class EnemyTable
{
    private static EnemyTable? _embedded;

    public ImmutableArray<EnemyRecord> Records { get; }

    public EnemyTable(IEnumerable<EnemyRecord> records)
    {
        Records = [.. records.OrderBy(x => x.RoomId).ThenBy(x => x.EntryIndex)];
    }

    public IEnumerable<IGrouping<string, EnemyRecord>> Rooms => Records.GroupBy(x => x.Room);

    public static EnemyTable LoadEmbedded() => _embedded ??= FromJson(EmbeddedData.GetText("enemies.json"));

    public static EnemyTable FromArrangeFile(
        ArrangeFile file,
        Func<string, RoomCollision?>? getRoomCollision = null)
    {
        var records = new List<EnemyRecord>();
        foreach (var room in file.Rooms)
        {
            if (room.RoomId >= RoomIds.GameplayRoomCount)
                continue;
            var roomCode = RoomIds.GetCode(room.RoomId);
            RoomCollision? collision = null;
            var collisionLoaded = false;
            for (var i = 0; i < room.Entries.Count; i++)
            {
                var entry = room.Entries[i];
                if (!entry.IsEnemy)
                    continue;
                if (!collisionLoaded && getRoomCollision != null)
                {
                    collision = getRoomCollision(roomCode);
                    collisionLoaded = true;
                }
                records.Add(new EnemyRecord(
                    roomCode,
                    i,
                    entry.EntityType,
                    entry.EnemyFlag,
                    entry.ActFlag,
                    entry.DisplayFlag,
                    entry.EnemyState,
                    entry.EnemyParam,
                    entry.Position,
                    collision?.MeasureClearance(entry.Position)));
            }
        }
        return new EnemyTable(records);
    }

    public static EnemyTable FromJson(string json)
    {
        using var doc = JsonDocument.Parse(json);
        var records = new List<EnemyRecord>();
        foreach (var room in doc.RootElement.GetProperty("rooms").EnumerateObject())
        {
            foreach (var r in room.Value.EnumerateArray())
            {
                var pos = r.GetProperty("pos");
                float? clearance = r.TryGetProperty("clearance", out var c) && c.ValueKind == JsonValueKind.Number
                    ? c.GetSingle()
                    : null;
                records.Add(new EnemyRecord(
                    room.Name,
                    r.GetProperty("entry").GetInt32(),
                    ParseByte(r.GetProperty("type")),
                    r.GetProperty("enemyFlag").GetByte(),
                    r.GetProperty("actFlag").GetByte(),
                    r.GetProperty("displayFlag").GetByte(),
                    ParseByte(r.GetProperty("state")),
                    r.GetProperty("param").GetUInt16(),
                    new Vector3(pos[0].GetSingle(), pos[1].GetSingle(), pos[2].GetSingle()),
                    clearance));
            }
        }
        return new EnemyTable(records);

        static byte ParseByte(JsonElement e) => e.ValueKind == JsonValueKind.String
            ? byte.Parse(e.GetString()!.Replace("0x", ""), NumberStyles.HexNumber, CultureInfo.InvariantCulture)
            : e.GetByte();
    }

    /// <summary>
    /// One record per line, so diffs of the generated file stay readable.
    /// </summary>
    public string ToJson(string source)
    {
        var sb = new StringBuilder();
        sb.Append("{\n");
        sb.Append($"  \"source\": {JsonSerializer.Serialize(source)},\n");
        sb.Append("  \"rooms\": {\n");
        var rooms = Rooms.ToArray();
        for (var i = 0; i < rooms.Length; i++)
        {
            sb.Append($"    \"{rooms[i].Key}\": [\n");
            var records = rooms[i].ToArray();
            for (var j = 0; j < records.Length; j++)
            {
                var r = records[j];
                var clearanceJson = r.Clearance is float clearance
                    ? $", \"clearance\": {Format(clearance)}"
                    : "";
                sb.Append(CultureInfo.InvariantCulture,
                    $"      {{\"entry\": {r.EntryIndex}, \"type\": \"0x{r.Type:x2}\", \"enemyFlag\": {r.EnemyFlag}, \"actFlag\": {r.ActFlag}, \"displayFlag\": {r.DisplayFlag}, \"state\": \"0x{r.State:x2}\", \"param\": {r.Param}, \"pos\": [{Format(r.Position.X)}, {Format(r.Position.Y)}, {Format(r.Position.Z)}]{clearanceJson}}}");
                sb.Append(j == records.Length - 1 ? "\n" : ",\n");
            }
            sb.Append(i == rooms.Length - 1 ? "    ]\n" : "    ],\n");
        }
        sb.Append("  }\n}\n");
        return sb.ToString();

        // Positions are only used to tell floor spawns from raised ones.
        static string Format(float f)
        {
            var value = Math.Round(f, 1);
            return (value == 0 ? 0 : value).ToString("0.#", CultureInfo.InvariantCulture);
        }
    }
}
