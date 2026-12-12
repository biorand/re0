using System.Numerics;
using IntelOrca.Biohazard.BioRand.RE0.Bot;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests.Bot;

public sealed class RouteProviderTests
{
    private const int Width = 10;
    private const int Depth = 4;

    /// <summary>
    /// A 10x4 room of 25-unit cells: the ground (level 0, y 0) is rows 0 and 1, a balcony (level 1,
    /// y 100) is row 3, and stairs (level 2, y 0..100) at x 9 lead from the ground's (9,1) up to the
    /// balcony's (9,3). Row 2 is a drop: only the stairs cross it.
    /// </summary>
    internal static RoomFloor BalconyFloor() => new()
    {
        CellSize = 25,
        Origin = [0, 0],
        Width = Width,
        Depth = Depth,
        Levels =
        [
            Level(0, 0, 0, 0, Cells(Enumerable.Range(0, Width).SelectMany(x => new[] { (x, 0), (x, 1) })), (2, [(9, 1)])),
            Level(1, 100, 100, 100, Cells(Enumerable.Range(0, Width).Select(x => (x, 3))), (2, [(9, 3)])),
            Level(2, 50, 0, 100, Cells([(9, 1), (9, 2), (9, 3)]), (0, [(9, 1)]), (1, [(9, 3)])),
        ],
    };

    private static RoomFloorLevel Level(int level, float y, float minY, float maxY, string walkable, params (int Level, (int, int)[] Cells)[] joins) =>
        new()
        {
            Level = level, Y = y, MinY = minY, MaxY = maxY, HasStairs = level == 2, Walkable = walkable,
            Joins = [.. joins.Select(j => new RoomFloorJoin { Level = j.Level, Cells = Cells(j.Cells) })],
        };

    internal static string Cells(IEnumerable<(int X, int Z)> cells)
    {
        var bytes = new byte[(Width * Depth + 7) / 8];
        foreach (var (x, z) in cells)
        {
            int i = z * Width + x;
            bytes[i >> 3] |= (byte)(1 << (i & 7));
        }
        return Convert.ToBase64String(bytes);
    }

    /// <summary>
    /// A player on the balcony stands 50 units in XZ from the ground cell below. The route starts on the
    /// balcony and goes down the stairs at x 9; it does not snap the player onto the ground below them.
    /// </summary>
    [Fact]
    public void PlayerOnABalcony_GoesByTheStairs()
    {
        var grid = new WalkGrid(BalconyFloor());
        var goal = new NavGoal(0, new HashSet<Cell> { new(0, 0) }, new HashSet<Cell>(), "ground");
        var balcony = new Vector2(12.5f, 87.5f);
        var request = new RouteRequest(new RouteKey("test", 0, "ground"), new RoomMap(), grid, goal, balcony, FromY: 100);

        var route = GridRouteProvider.Instance.Plan(request);

        Assert.NotNull(route);
        Assert.Contains(route.Waypoints, p => p.X > 200);
        Assert.Equal(new Vector2(12.5f, 12.5f), route.Waypoints[^1]);
        Assert.True(route.GridLength > 400);
        Assert.True(PathPlanner.CanReach(grid, new Vector3(balcony.X, 100, balcony.Y), goal));

        // On the ground the same goal is a straight walk.
        var ground = GridRouteProvider.Instance.Plan(request with { From = new Vector2(12.5f, 37.5f), FromY = 0 });
        Assert.NotNull(ground);
        Assert.DoesNotContain(ground.Waypoints, p => p.X > 50);
    }
}
