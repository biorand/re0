#:project ../../src/BioRand.RE0/BioRand.RE0.csproj
#:property PublishAot=false
#:property Nullable=enable

using System.Numerics;
using System.Text.Json;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;
using IntelOrca.Biohazard.Mt.Arc;
using IntelOrca.Biohazard.Mt.Arrange;
using RoomCollision = IntelOrca.Biohazard.Mt.Collision.RoomCollision;
using WalkGrid = IntelOrca.Biohazard.Mt.Collision.WalkGrid;

string? gamePath = null;
string? outputPath = null;
string? roomsPath = null;
for (var i = 0; i < args.Length - 1; i++)
{
    if (args[i] == "--game")
        gamePath = args[++i];
    else if (args[i] == "--out")
        outputPath = args[++i];
    else if (args[i] == "--rooms")
        roomsPath = args[++i];
}
gamePath ??= Environment.GetEnvironmentVariable("RE0_GAME_DIR");
if (string.IsNullOrEmpty(gamePath))
{
    Console.Error.WriteLine("Usage: dotnet run tools/enemies/generate-spawns.cs -- --game <RE0 install folder> [--rooms <data/rooms>] [--out <path>]");
    return 1;
}
var repositoryRoot = FindRepositoryRoot();
outputPath ??= Path.Combine(repositoryRoot, "src", "BioRand.RE0", "data", EnemySpawnTable.FileName);
roomsPath ??= Path.Combine(repositoryRoot, "data", "rooms");

var arcPath = Path.Combine(gamePath, "nativePC", LocTbl.ArcPath.Replace('\\', Path.DirectorySeparatorChar));
if (!File.Exists(arcPath))
{
    Console.Error.WriteLine($"Not found: {arcPath}");
    return 1;
}
var arc = new ArcFile(File.ReadAllBytes(arcPath));
var normal = new ArrangeFile(arc.GetFileData(LocTbl.WithExtension(LocTbl.Normal)));
var obstacles = new ArrangeFile(arc.GetFileData(LocTbl.WithExtension(LocTbl.Obstacles)));

// Save, safe and item box rooms never get enemies (EnemyCountRandomizer.IsEligible), so they get no points.
var noEnemyRooms = Map.LoadEmbedded().Rooms.Values
    .Where(x => x.HasTag(MapTags.Save) || x.HasTag(MapTags.Safe) || x.HasTag(MapTags.Box))
    .Select(x => x.GameId)
    .ToHashSet();

var rooms = new List<EnemySpawnRoom>();
foreach (var block in normal.Rooms.OrderBy(x => x.RoomId))
{
    if (block.RoomId >= RoomIds.GameplayRoomCount)
        continue;
    var code = RoomIds.GetCode(block.RoomId);
    if (noEnemyRooms.Contains(code))
        continue;
    var roomJsonPath = Path.Combine(roomsPath, $"{code}.json");
    if (!File.Exists(roomJsonPath))
        continue;

    using var roomJson = JsonDocument.Parse(File.ReadAllText(roomJsonPath));
    var scenes = new List<string> { code };
    foreach (var variant in roomJson.RootElement.GetProperty("variants").EnumerateArray())
    {
        if (variant.GetProperty("hasSceneArc").GetBoolean() && !variant.GetProperty("self").GetBoolean())
            scenes.Add(variant.GetProperty("scene").GetString()!);
    }

    var collisions = scenes
        .Select(scene => LoadCollision(gamePath, scene))
        .Where(x => x != null)
        .Select(x => x!)
        .ToList();
    if (collisions.Count == 0)
        continue;

    var avoid = new List<(Vector2 Point, float Radius)>();
    var zones = new List<(Vector2 Min, Vector2 Max)>();
    foreach (var scene in scenes)
    {
        var path = Path.Combine(roomsPath, $"{scene}.json");
        if (!File.Exists(path))
            continue;
        using var doc = JsonDocument.Parse(File.ReadAllText(path));
        CollectAvoidance(doc.RootElement, avoid, zones);
    }
    foreach (var entry in block.Entries)
    {
        if (entry.EntityType == 0)
            continue;
        var radius = ArrangeEntityType.IsEnemy(entry.EntityType) ? EnemySpawnRules.EnemySpacing : EnemySpawnRules.ObjectDistance;
        avoid.Add((new Vector2(entry.Position.X, entry.Position.Z), radius));
    }
    IReadOnlyList<ArrangeEntry> fixedEntries = obstacles.IndexOfRoom(block.RoomId) == -1 ? [] : obstacles.GetEntries(block.RoomId);
    foreach (var entry in fixedEntries)
        avoid.Add((new Vector2(entry.Position.X, entry.Position.Z), EnemySpawnRules.ObjectDistance));

    var points = FindPoints(collisions, avoid, zones);
    if (points.Count == 0)
        continue;
    rooms.Add(new EnemySpawnRoom(code, block.Entries.Count, fixedEntries.Count, [.. points]));
}

var table = new EnemySpawnTable(normal.Rooms.Where(x => x.RoomId < RoomIds.GameplayRoomCount).Sum(x => x.Entries.Count), rooms);
File.WriteAllText(outputPath, table.ToJson(LocTbl.Normal));
Console.WriteLine($"Wrote {rooms.Sum(x => x.Points.Length)} spawn points in {rooms.Count} rooms to {outputPath}");
return 0;

static List<EnemySpawnPoint> FindPoints(
    List<RoomCollision> collisions,
    List<(Vector2 Point, float Radius)> avoid,
    List<(Vector2 Min, Vector2 Max)> zones)
{
    var grids = collisions.Select(x => x.BuildWalkGrid(
        RoomCollision.DefaultCellSize,
        RoomCollision.DefaultPlayerRadius,
        RoomCollision.PrimaryWallMask,
        RoomCollision.DefaultFloorMask,
        RoomCollision.DefaultLevelHeightTolerance)).ToList();
    var grid = grids[0];
    var level = grid.Levels
        .Where(x => Math.Abs(x.Y) <= EnemyTypes.RaisedHeight)
        .OrderByDescending(x => x.WalkableCellCount)
        .FirstOrDefault();
    if (level == null)
        return [];

    var candidates = new List<EnemySpawnPoint>();
    for (var z = 0; z < grid.Depth; z++)
    {
        for (var x = 0; x < grid.Width; x++)
        {
            if (!level.TryGetHeight(x, z, out var y) || Math.Abs(y - level.Y) > EnemySpawnRules.MaxFloorSlope)
                continue;
            var center = grid.GetCellCenter(x, z, y);
            var flat = new Vector2(center.X, center.Z);
            if (avoid.Any(a => Vector2.Distance(a.Point, flat) < a.Radius))
                continue;
            if (zones.Any(r => flat.X >= r.Min.X && flat.X <= r.Max.X && flat.Y >= r.Min.Y && flat.Y <= r.Max.Y))
                continue;
            var clearance = collisions.Min(c => c.MeasureClearance(center));
            if (clearance < EnemySpawnRules.MinClearance)
                continue;
            var position = new Vector3(MathF.Round(center.X), MathF.Round(y), MathF.Round(center.Z));
            if (!grids.All(g => HasFloor(g, position)))
                continue;
            candidates.Add(new EnemySpawnPoint(position, MathF.Round(clearance, 1)));
        }
    }

    var chosen = new List<EnemySpawnPoint>();
    foreach (var c in candidates.OrderByDescending(x => x.Clearance).ThenBy(x => x.Position.Z).ThenBy(x => x.Position.X))
    {
        if (chosen.Count == EnemySpawnRules.MaxPointsPerRoom)
            break;
        if (chosen.All(p => Vector2.Distance(Flat(p.Position), Flat(c.Position)) >= EnemySpawnRules.PointSpacing))
            chosen.Add(c);
    }
    return [.. chosen.OrderBy(x => x.Position.Z).ThenBy(x => x.Position.X)];
}

static Vector2 Flat(Vector3 v) => new(v.X, v.Z);

static bool HasFloor(WalkGrid grid, Vector3 position) =>
    grid.TryWorldToCell(position.X, position.Z, out var x, out var z) &&
    grid.Levels.Any(l => l.TryGetHeight(x, z, out var y) && Math.Abs(y - position.Y) <= EnemySpawnRules.MaxFloorSlope);

static void CollectAvoidance(JsonElement room, List<(Vector2 Point, float Radius)> avoid, List<(Vector2 Min, Vector2 Max)> zones)
{
    foreach (var entry in room.GetProperty("entries").EnumerateArray())
    {
        foreach (var name in new[] { "pos", "altPos", "partnerPos" })
        {
            if (entry.TryGetProperty(name, out var p) && p.ValueKind == JsonValueKind.Array)
                avoid.Add((ReadFlat(p), EnemySpawnRules.EntryDistance));
        }
    }
    foreach (var name in new[] { "save", "itemBox" })
    {
        if (room.TryGetProperty(name, out var o) && o.ValueKind == JsonValueKind.Object && o.TryGetProperty("pos", out var p))
            avoid.Add((ReadFlat(p), EnemySpawnRules.SaveDistance));
    }
    foreach (var pickup in room.GetProperty("pickups").EnumerateArray())
        avoid.Add((ReadFlat(pickup.GetProperty("pos")), EnemySpawnRules.ObjectDistance));
    foreach (var zone in room.GetProperty("zones").EnumerateArray())
    {
        if (zone.GetProperty("empty").GetBoolean())
            continue;
        var kinds = zone.GetProperty("triggers").EnumerateArray().Select(t => t.GetProperty("kind").GetString()).ToArray();
        float margin;
        if (kinds.Any(k => k is "door" or "enter" or "either-enter"))
            margin = EnemySpawnRules.DoorZoneMargin;
        else if (kinds.Any(k => k is "other" or "use-item" or "pickup"))
            margin = EnemySpawnRules.EventZoneMargin;
        else
            continue;
        var bounds = zone.GetProperty("bounds");
        var min = ReadFlat(bounds.GetProperty("min"));
        var max = ReadFlat(bounds.GetProperty("max"));
        zones.Add((min - new Vector2(margin), max + new Vector2(margin)));
    }
}

static Vector2 ReadFlat(JsonElement p) => new(p[0].GetSingle(), p[2].GetSingle());

static RoomCollision? LoadCollision(string gamePath, string scene)
{
    var path = Path.Combine(gamePath, "nativePC", RoomCollision.GetSceneArcRelativePath(scene));
    if (!File.Exists(path))
        return null;
    var sceneArc = new ArcFile(File.ReadAllBytes(path));
    return sceneArc.IndexOf(RoomCollision.GetCollisionEntryPath(scene)) == -1 ? null : RoomCollision.FromSceneArc(sceneArc, scene);
}

static string FindRepositoryRoot()
{
    var dir = new DirectoryInfo(Directory.GetCurrentDirectory());
    while (dir != null && !File.Exists(Path.Combine(dir.FullName, "biorand-re0.slnx")))
        dir = dir.Parent;
    return dir?.FullName ?? throw new InvalidOperationException("Run from inside the repository.");
}
