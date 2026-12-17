using System.Globalization;
using System.Numerics;
using System.Text.RegularExpressions;
using IntelOrca.Biohazard.BioRand.RE0.Doors;
using IntelOrca.Biohazard.BioRand.RE0.Mod;
using IntelOrca.Biohazard.BioRand.RE0.Rooms;
using IntelOrca.Biohazard.Mt.Arc;
using IntelOrca.Biohazard.Mt.EventScript;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>
/// The loader's item boxes (Box mode, biorand/re0#132) are solid, full size (RE1HD's model: x -70..70, z -50..41):
/// each placement in <c>src/loader/src/enhanced/itembox_places.h</c> must leave its room as usable as it was, and the
/// box must be examinable. Checked on the committed room data (<c>data/rooms</c>), so it runs without the game; the
/// typewriter save points are checked against the game's scripts with game data.
/// </summary>
/// <remarks>
/// A walk model: the characters' centres move on a <see cref="Step"/> grid, at least <see cref="Radius"/>
/// from every wall segment of the box's floor level and from the box's footprint, flooding out from the
/// room's entries. A zone (door, typewriter, examine) can be used from a centre within
/// <see cref="Radius"/> + <see cref="Probe"/> of it: the examine probe (<c>0x50A880</c>) reaches the
/// character's radius plus 35 ahead. The model gives the numbers the review of #143 measured in <c>dm03</c>.
/// The footprint keeps the characters out to <see cref="HalfDepth"/> on both sides of the box's depth (the model
/// reaches 50 on one side, 41 on the other, and which one is which in a turned box doesn't matter then), and the box
/// is examinable from a centre within reach of the nearer one, <see cref="ExamineHalfDepth"/>.
/// </remarks>
public class ItemBoxReachabilityTests
{
    private const float Radius = 26;
    private const float Probe = 35;
    private const float Step = 5;

    /// <summary>Half the box's length (model x, -70..70).</summary>
    public const float HalfLength = 70;

    /// <summary>How far the box reaches along model z on its longer side (-50..41).</summary>
    public const float HalfDepth = 50;

    /// <summary>How far the box reaches along model z on its shorter side.</summary>
    public const float ExamineHalfDepth = 41;

    /// <summary>The placements file, relative to the repository root.</summary>
    public const string PlacesPath = "src/loader/src/enhanced/itembox_places.h";

    /// <summary>
    /// A record of <c>kPlaces</c>: room-local position of the box's origin (the model's centre at floor level);
    /// turned = yaw pi/2, the long side along z.
    /// </summary>
    public sealed record Place(string Room, Vector3 Position, bool Turned, int SavePoint)
    {
        public (Vector2 Min, Vector2 Max) Footprint => GetFootprint(Position, Turned, HalfDepth);
    }

    internal static (Vector2 Min, Vector2 Max) GetFootprint(Vector3 position, bool turned, float halfDepth, float halfLength = HalfLength)
    {
        var half = turned ? new Vector2(halfDepth, halfLength) : new Vector2(halfLength, halfDepth);
        var centre = new Vector2(position.X, position.Z);
        return (centre - half, centre + half);
    }

    private static readonly Lazy<IReadOnlyList<Place>> LazyPlaces = new(() => ParsePlaces(File.ReadAllText(Path.Combine(FindRepositoryRoot(), PlacesPath))));

    /// <summary>The placements, from the initialiser list of <c>kPlaces</c> in <see cref="PlacesPath"/>.</summary>
    public static IReadOnlyList<Place> Places => LazyPlaces.Value;

    /// <summary>
    /// The records of <c>kPlaces[] = { ... };</c>: <c>{"room", x, y, z, turned, savePoint},</c>, comments skipped.
    /// Throws if the list is not there or a line in it is neither a record nor a comment.
    /// </summary>
    internal static IReadOnlyList<Place> ParsePlaces(string source)
    {
        var start = source.IndexOf("kPlaces[] = {", StringComparison.Ordinal);
        if (start < 0)
            throw new InvalidDataException("No kPlaces[] = { in the placements file.");
        var end = source.IndexOf("};", start, StringComparison.Ordinal);
        if (end < 0)
            throw new InvalidDataException("kPlaces is not closed.");
        var record = new Regex(
            @"^\{""([a-z0-9]{4})"",\s*(-?\d+(?:\.\d+)?)f,\s*(-?\d+(?:\.\d+)?)f,\s*(-?\d+(?:\.\d+)?)f,\s*(true|false),\s*(\d+)\},?\s*(//.*)?$");
        var result = new List<Place>();
        foreach (var raw in source[(start + "kPlaces[] = {".Length)..end].Split('\n'))
        {
            var line = raw.Trim();
            if (line.Length == 0 || line.StartsWith("//", StringComparison.Ordinal))
                continue;
            var m = record.Match(line);
            if (!m.Success)
                throw new InvalidDataException($"Not a placement: {line}");
            float F(int i) => float.Parse(m.Groups[i].Value, CultureInfo.InvariantCulture);
            result.Add(new Place(m.Groups[1].Value, new Vector3(F(2), F(3), F(4)), m.Groups[5].Value == "true", int.Parse(m.Groups[6].Value, CultureInfo.InvariantCulture)));
        }
        return result;
    }

    [Fact]
    public void ParsePlaces_ReadsRecordsAndSkipsComments()
    {
        var places = ParsePlaces("""
            constexpr Place kPlaces[] = {
                // a comment
                {"bt04", 265.0f, 0.0f, 220.5f, true, 8},
                {"pl01", -1.0f, 475.0f, 3.0f, false, 9}, // moved
            };
            """);
        Assert.Equal([new Place("bt04", new Vector3(265, 0, 220.5f), true, 8), new Place("pl01", new Vector3(-1, 475, 3), false, 9)], places);
        Assert.Throws<InvalidDataException>(() => ParsePlaces("constexpr Place kPlaces[] = {\n{\"bt04\", 1.0f, 0.0f},\n};"));
    }

    private static RoomDataDocument ReadRoom(string room) =>
        RoomDataJson.DeserializeRoom(File.ReadAllText(Path.Combine(FindRepositoryRoot(), "data", "rooms", $"{room}.json")));

    /// <summary>
    /// One box per typewriter room of the room data, by its base room, but <c>tr04</c> (the full-size box doesn't fit
    /// there: <see cref="CommittedRoomData_Tr04HasNoSpotForTheBox"/>) and <c>dm03</c> (every spot that passes stands
    /// free in the middle of the room, across the way from the corridor to the typewriter), and the save point is the
    /// typewriter's.
    /// </summary>
    [Fact]
    public void Places_OnePerTypewriterBaseRoom_WithItsSavePoint()
    {
        Assert.NotEmpty(Places);
        Assert.Equal(Places.Count, Places.Select(x => x.Room).Distinct().Count());
        var typewriterRooms = Directory.GetFiles(Path.Combine(FindRepositoryRoot(), "data", "rooms"), "????.json")
            .Select(x => RoomDataJson.DeserializeRoom(File.ReadAllText(x)))
            .Where(x => x.Base == null && x.Save != null)
            .ToDictionary(x => x.Id, x => x.Save!.Id);
        Assert.Contains("tr04", typewriterRooms.Keys);
        Assert.DoesNotContain(Places, x => x.Room == "tr04");
        // A room left out must be named here (and in the file's comment).
        string[] leftOut = ["dm03", "tr04"];
        Assert.Equal(typewriterRooms.Keys.Except(leftOut).Order(StringComparer.Ordinal), Places.Select(x => x.Room).Order(StringComparer.Ordinal));
        Assert.All(Places, x => Assert.Equal(typewriterRooms[x.Room], x.SavePoint));
    }

    /// <summary>The room of each placement and its variants (the base room's record spawns in them too).</summary>
    public static TheoryData<string, string> Rooms()
    {
        var data = new TheoryData<string, string>();
        foreach (var place in Places)
        {
            data.Add(place.Room, place.Room);
            foreach (var variant in ReadRoom(place.Room).Variants.Where(x => !x.Self).Select(x => x.Scene).Order(StringComparer.Ordinal))
            {
                if (File.Exists(Path.Combine(FindRepositoryRoot(), "data", "rooms", $"{variant}.json")))
                    data.Add(place.Room, variant);
            }
        }
        return data;
    }

    [Theory]
    [MemberData(nameof(Rooms))]
    public void CommittedRoomData_TheBoxKeepsEveryZoneItemAndEntryUsable_AndCanBeExamined(string room, string scene)
    {
        var place = Places.Single(x => x.Room == room);
        var problems = Check(ReadRoom(scene), place.Position, place.Turned);
        Assert.True(problems.Count == 0, $"{room} box at {place.Position} in {scene}: {string.Join("; ", problems)}");
    }

    /// <summary>
    /// tr04 (the first save room, on the train) has no spot for the full-size box: no position on a 5-unit grid, either
    /// way round, passes <see cref="Check"/>.
    /// </summary>
    [Fact]
    public void CommittedRoomData_Tr04HasNoSpotForTheBox()
    {
        var doc = ReadRoom("tr04");
        var level = doc.Floor.Levels.MinBy(x => MathF.Abs(x.Y))!;
        var before = Measure(doc, level, null);
        var passing = new List<string>();
        for (var x = doc.Bounds.Min[0]; x <= doc.Bounds.Max[0]; x += Step)
        {
            for (var z = doc.Bounds.Min[2]; z <= doc.Bounds.Max[2]; z += Step)
            {
                foreach (var turned in new[] { false, true })
                {
                    if (Check(doc, new Vector3(x, 0, z), turned, before).Count == 0)
                        passing.Add($"({x}, {z}){(turned ? " turned" : "")}");
                }
            }
        }
        Assert.Empty(passing);
    }

    /// <summary>The model still sees what the review found at half size: the first dm03 spot blocked the typewriter.</summary>
    [Fact]
    public void CommittedRoomData_TheOldHalfSizeDm03BoxCutOffTheTypewriter()
    {
        var doc = ReadRoom("dm03");
        var level = doc.Floor.Levels[0];
        var old = GetFootprint(new Vector3(340, 0, 100), true, 25, 35);
        var save = $"zone{doc.Save!.Zone}";
        Assert.True(Measure(doc, level, null).Distances[save] <= Radius + Probe);
        Assert.True(Measure(doc, level, old).Distances[save] > Radius + Probe);
        Assert.Equal(82, Measure(doc, level, old).Distances["pickup1"], 0.5f); // the Ink Ribbon, 27 before
    }

    /// <summary>
    /// The save point of each room's typewriter is the one <c>save_point</c> operand of its script (and its variants'
    /// copies), and every typewriter room of the game is placed or left out on purpose.
    /// </summary>
    [GameDataFact]
    public void GameData_SavePointIsTheScriptsTypewriter()
    {
        var table = DoorTable.LoadEmbedded();
        var typewriterRooms = new List<string>();
        foreach (var room in table.Rooms)
        {
            var points = new HashSet<int>();
            foreach (var name in room.SceneArcs)
            {
                var path = ModBuilder.GetNativePath(GameData.RequiredDirectory, DoorScriptPatcher.GetSceneArcPath(name));
                if (!File.Exists(path) || !EventScriptSceneArc.TryReadScript(new ArcFile(File.ReadAllBytes(path)), room.Code, out var script) || script == null)
                    continue;
                points.UnionWith(script.Instructions.Where(x => x.Opcode == EventScriptOpcode.save_point).Select(x => (int)Convert.ToByte(x.GetOperandValue(0))));
            }
            if (points.Count == 0)
                continue;
            typewriterRooms.Add(room.Code);
            Assert.Single(points);
            if (Places.SingleOrDefault(x => x.Room == room.Code) is { } place)
                Assert.Equal(points.Single(), place.SavePoint);
        }
        Assert.Equal(typewriterRooms.Except(["dm03", "tr04"]).Order(StringComparer.Ordinal), Places.Select(x => x.Room).Order(StringComparer.Ordinal));
    }

    /// <summary>What a full-size box at <paramref name="position"/> breaks in a room: nothing, if the list is empty.</summary>
    internal static List<string> Check(RoomDataDocument doc, Vector3 position, bool turned,
        (Dictionary<string, float> Distances, List<Vector2> Points)? before = null)
    {
        var level = doc.Floor.Levels.MinBy(x => MathF.Abs(x.Y - position.Y))!;
        var (min, max) = GetFootprint(position, turned, HalfDepth);
        var near = GetFootprint(position, turned, ExamineHalfDepth);
        var problems = new List<string>();
        // No wall runs through the box (touching one is fine).
        foreach (var s in level.WallSegments)
        {
            for (var k = 0; k <= 100; k++)
            {
                float x = s[0] + (s[2] - s[0]) * k / 100, z = s[1] + (s[3] - s[1]) * k / 100;
                if (x > min.X + 1 && x < max.X - 1 && z > min.Y + 1 && z < max.Y - 1)
                {
                    problems.Add($"wall ({s[0]:0},{s[1]:0})-({s[2]:0},{s[3]:0}) runs through the box");
                    break;
                }
            }
        }
        if (problems.Count != 0)
            return problems;
        var (beforeDistances, beforePoints) = before ?? Measure(doc, level, null);
        // Something to measure: the flood found the room.
        if (!beforeDistances.Values.Any(x => x < float.MaxValue))
            return ["the flood found no spot in the room"];
        // The box stands on the room's floor: its corners and centre are by spots the characters reached before (a
        // corner in a room's corner is about 37 from the nearest one, up to 44 on the grid).
        foreach (var corner in new[] { min, max, new Vector2(min.X, max.Y), new Vector2(max.X, min.Y), (min + max) / 2 })
        {
            if (!beforePoints.Any(p => Vector2.Distance(p, corner) <= Radius + 20))
            {
                problems.Add($"the box is not on the room's floor at ({corner.X:0}, {corner.Y:0})");
                return problems;
            }
        }
        var (after, points) = Measure(doc, level, (min, max));
        foreach (var (name, distance) in beforeDistances)
        {
            var now = after[name];
            if (name.StartsWith("zone", StringComparison.Ordinal))
            {
                if (distance <= Radius + Probe && now > Radius + Probe)
                    problems.Add($"{name} can no longer be used ({distance:0} -> {now:0})");
            }
            else if (now > MathF.Max(distance, Radius + Probe) + 1)
            {
                problems.Add($"{name} is farther from the nearest spot ({distance:0} -> {now:0})");
            }
        }
        foreach (var entry in doc.Entries.Where(x => !x.DemoOnly))
        {
            foreach (var (name, p) in new[] { ("pos", entry.Pos), ("altPos", entry.AltPos), ("partnerPos", entry.PartnerPos) })
            {
                if (p != null && MathF.Abs(p[1] - level.Y) < 60 && RectDistance(p[0], p[2], min, max) < Radius)
                    problems.Add($"entry {entry.Index} {name} is in the box");
            }
        }
        foreach (var enemy in doc.Enemies)
        {
            if (MathF.Abs(enemy.Pos[1] - level.Y) < 60 && RectDistance(enemy.Pos[0], enemy.Pos[2], min, max) < Radius)
                problems.Add($"enemy {enemy.Id} ({enemy.TypeName}) is in the box");
        }
        // The box itself can be examined: some centre the characters reach is within reach of its nearer side. (A
        // reachable centre is never closer than the radius, so that side is not against a wall.)
        var examine = points.Count == 0 ? float.MaxValue : points.Min(p => RectDistance(p.X, p.Y, near.Min, near.Max));
        if (examine > Radius + Probe)
            problems.Add($"the box can't be examined (the nearest spot is {examine:0} away)");
        return problems;
    }

    /// <summary>
    /// The distance from the reachable centres to each zone and pickup of the level, keyed
    /// <c>zone&lt;index&gt;</c> and <c>pickup&lt;id&gt;</c>, and the reachable centres.
    /// </summary>
    private static (Dictionary<string, float> Distances, List<Vector2> Points) Measure(RoomDataDocument doc, RoomFloorLevel level, (Vector2 Min, Vector2 Max)? box)
    {
        var segments = level.WallSegments;
        float x0 = doc.Bounds.Min[0], z0 = doc.Bounds.Min[2];
        var nx = (int)((doc.Bounds.Max[0] - x0) / Step) + 1;
        var nz = (int)((doc.Bounds.Max[2] - z0) / Step) + 1;
        var free = new sbyte[nx * nz];
        bool IsFree(int i, int j)
        {
            ref var f = ref free[j * nx + i];
            if (f == 0)
            {
                float px = x0 + i * Step, pz = z0 + j * Step;
                var ok = segments.All(s => SegmentDistance(px, pz, s) >= Radius);
                if (ok && box is { } b)
                    ok = RectDistance(px, pz, b.Min, b.Max) >= Radius;
                f = ok ? (sbyte)1 : (sbyte)-1;
            }
            return f > 0;
        }

        var seen = new bool[nx * nz];
        var stack = new Stack<(int, int)>();
        foreach (var entry in doc.Entries.Where(x => !x.DemoOnly && x.Pos != null && MathF.Abs(x.Pos[1] - level.Y) <= 60))
        {
            foreach (var p in new[] { entry.Pos, entry.AltPos, entry.PartnerPos })
            {
                if (p == null)
                    continue;
                // The nearest free point within 20.
                (float D, int I, int J)? best = null;
                int ci = (int)((p[0] - x0) / Step), cj = (int)((p[2] - z0) / Step);
                for (var i = ci - 4; i <= ci + 4; i++)
                {
                    for (var j = cj - 4; j <= cj + 4; j++)
                    {
                        if (i < 0 || j < 0 || i >= nx || j >= nz || !IsFree(i, j))
                            continue;
                        var d = MathF.Sqrt(Sq(x0 + i * Step - p[0]) + Sq(z0 + j * Step - p[2]));
                        if (best == null || d < best.Value.D)
                            best = (d, i, j);
                    }
                }
                if (best is { D: <= 20 } s && !seen[s.J * nx + s.I])
                {
                    seen[s.J * nx + s.I] = true;
                    stack.Push((s.I, s.J));
                }
            }
        }
        var points = new List<Vector2>();
        while (stack.Count != 0)
        {
            var (i, j) = stack.Pop();
            points.Add(new Vector2(x0 + i * Step, z0 + j * Step));
            foreach (var (di, dj) in new[] { (1, 0), (-1, 0), (0, 1), (0, -1) })
            {
                int a = i + di, b = j + dj;
                if (a < 0 || b < 0 || a >= nx || b >= nz || seen[b * nx + a] || !IsFree(a, b))
                    continue;
                seen[b * nx + a] = true;
                stack.Push((a, b));
            }
        }

        var result = new Dictionary<string, float>();
        foreach (var zone in doc.Zones.Where(x => !x.Empty && x.Bounds != null))
        {
            var zb = zone.Bounds!;
            if (zb.Min[1] > level.Y + 60 || zb.Max[1] < level.Y - 20)
                continue;
            var zmin = new Vector2(zb.Min[0], zb.Min[2]);
            var zmax = new Vector2(zb.Max[0], zb.Max[2]);
            result[$"zone{zone.Index}"] = points.Count == 0 ? float.MaxValue : points.Min(p => RectDistance(p.X, p.Y, zmin, zmax));
        }
        foreach (var pickup in doc.Pickups.Where(x => MathF.Abs(x.Pos[1] - level.Y) <= 200))
        {
            var q = new Vector2(pickup.Pos[0], pickup.Pos[2]);
            result[$"pickup{pickup.Id}"] = points.Count == 0 ? float.MaxValue : points.Min(p => Vector2.Distance(p, q));
        }
        return (result, points);
    }

    private static float Sq(float x) => x * x;

    private static float SegmentDistance(float px, float pz, float[] s)
    {
        float ax = s[0], az = s[1], dx = s[2] - ax, dz = s[3] - az;
        var l = dx * dx + dz * dz;
        var t = l == 0 ? 0 : Math.Clamp(((px - ax) * dx + (pz - az) * dz) / l, 0, 1);
        return MathF.Sqrt(Sq(px - ax - t * dx) + Sq(pz - az - t * dz));
    }

    private static float RectDistance(float px, float pz, Vector2 min, Vector2 max)
    {
        var dx = MathF.Max(MathF.Max(min.X - px, 0), px - max.X);
        var dz = MathF.Max(MathF.Max(min.Y - pz, 0), pz - max.Y);
        return MathF.Sqrt(dx * dx + dz * dz);
    }

    private static string FindRepositoryRoot()
    {
        foreach (var start in new[] { AppContext.BaseDirectory, Directory.GetCurrentDirectory() })
        {
            for (var dir = new DirectoryInfo(start); dir != null; dir = dir.Parent)
            {
                if (File.Exists(Path.Combine(dir.FullName, "biorand-re0.slnx")))
                    return dir.FullName;
            }
        }
        throw new DirectoryNotFoundException("Could not locate repository root containing biorand-re0.slnx.");
    }
}
