using System.Numerics;
using IntelOrca.Biohazard.BioRand.RE0.Rooms;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>
/// The <c>Box</c> item boxes (biorand/re0#132) are solid: each placement must leave the room as usable as
/// it was. Checked on the committed room data (<c>data/rooms</c>), so it runs without the game.
/// </summary>
/// <remarks>
/// A walk model: the characters' centres move on a <see cref="Step"/> grid, at least <see cref="Radius"/>
/// from every wall segment of the box's floor level and from the box's footprint, flooding out from the
/// room's entries. A zone (door, typewriter, examine) can be used from a centre within
/// <see cref="Radius"/> + <see cref="Probe"/> of it: the examine probe (<c>0x50A880</c>) reaches the
/// character's radius plus 35 ahead. The model gives the numbers the review of #143 measured in <c>dm03</c>.
/// </remarks>
public class ItemBoxReachabilityTests
{
    private const float Radius = 26;
    private const float Probe = 35;
    private const float Step = 5;

    /// <summary>A box's spot: room-local position of the model's origin, turned = the long side along z.</summary>
    private sealed record ItemBoxPlacement(string Room, Vector3 Position, bool Turned)
    {
        public const float HalfLength = 35, HalfDepth = 25;

        public (Vector2 Min, Vector2 Max) Footprint
        {
            get
            {
                var half = Turned ? new Vector2(HalfDepth, HalfLength) : new Vector2(HalfLength, HalfDepth);
                var centre = new Vector2(Position.X, Position.Z);
                return (centre - half, centre + half);
            }
        }
    }

    /// <summary>The half-size boxes' spots, as the generator placed them.</summary>
    private static readonly ItemBoxPlacement[] Placements =
    [
        new("bt04", new Vector3(265, 0, 220), true),
        new("ch05", new Vector3(640, 0, 130), false),
        new("ch0d", new Vector3(220, 0, 305), false),
        new("ch0f", new Vector3(190, 0, 100), false),
        new("dm03", new Vector3(140, 0, 210), true),
        new("dm05", new Vector3(220, 0, 50), false),
        new("pl01", new Vector3(440, 475, 165), true),
        new("pl07", new Vector3(480, 0, 360), false),
        new("pl20", new Vector3(50, 0, 450), true),
        new("sh00", new Vector3(690, 0, 1200), true),
        new("sh0b", new Vector3(230, 0, 1200), false),
        new("tr04", new Vector3(165, 0, 180), true),
    ];

    public static TheoryData<string> Rooms() => [.. Placements.Select(x => x.Room)];

    [Theory]
    [MemberData(nameof(Rooms))]
    public void CommittedRoomData_TheBoxKeepsEveryZoneItemAndEntryUsable(string room)
    {
        var placement = Placements.Single(x => x.Room == room);
        var doc = RoomDataJson.DeserializeRoom(File.ReadAllText(Path.Combine(FindRepositoryRoot(), "data", "rooms", $"{room}.json")));
        var level = doc.Floor.Levels.MinBy(x => MathF.Abs(x.Y - placement.Position.Y))!;
        var (min, max) = placement.Footprint;

        var before = Measure(doc, level, null);
        var after = Measure(doc, level, (min, max));
        // Something to measure: the flood found the room.
        Assert.Contains(before.Values, x => x < float.MaxValue);
        var problems = new List<string>();
        // No wall runs through the box (touching one is fine: dm05 stands on its wall line).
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
        foreach (var (name, distance) in before)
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
        Assert.True(problems.Count == 0, $"{room} box at {placement.Position}: {string.Join("; ", problems)}");
    }

    [Fact]
    public void CommittedRoomData_TheOldDm03BoxCutOffTheTypewriter()
    {
        // The model sees what the review found: the first dm03 spot blocked the typewriter.
        var doc = RoomDataJson.DeserializeRoom(File.ReadAllText(Path.Combine(FindRepositoryRoot(), "data", "rooms", "dm03.json")));
        var level = doc.Floor.Levels[0];
        var old = new ItemBoxPlacement("dm03", new Vector3(340, 0, 100), true).Footprint;
        var save = $"zone{doc.Save!.Zone}";
        Assert.True(Measure(doc, level, null)[save] <= Radius + Probe);
        Assert.True(Measure(doc, level, old)[save] > Radius + Probe);
    }

    /// <summary>
    /// The distance from the reachable centres to each zone and pickup of the level, keyed
    /// <c>zone&lt;index&gt;</c> and <c>pickup&lt;id&gt;</c>.
    /// </summary>
    private static Dictionary<string, float> Measure(RoomDataDocument doc, RoomFloorLevel level, (Vector2 Min, Vector2 Max)? box)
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
        return result;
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
