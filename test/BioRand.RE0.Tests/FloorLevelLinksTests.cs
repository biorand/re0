using IntelOrca.Biohazard.BioRand.RE0.Rooms;
using IntelOrca.Biohazard.Mt.Collision;
using Nav = IntelOrca.Biohazard.BioRand.RE0.Bot;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

public sealed class FloorLevelLinksTests
{
    /// <summary>
    /// A 10x3 grid: level 0 is the floor at y 0 (row 0) with stairs rising along row 1 to y 100 at
    /// x 9; level 1 is a landing at y 100 (row 2, x 5..9) that shares the top stair cell (x 9, row 1);
    /// level 2 is a table top at y 80 (row 2, x 0..3) next to the floor.
    /// </summary>
    private static WalkGrid Grid()
    {
        const int w = 10, d = 3;
        var floor = Heights(w, d);
        for (var x = 0; x < w; x++)
        {
            floor[x] = 0;
            floor[w + x] = x * 100f / 9;
        }
        var landing = Heights(w, d);
        landing[w + 9] = 100;
        for (var x = 5; x < w; x++)
            landing[2 * w + x] = 100;
        var table = Heights(w, d);
        for (var x = 0; x < 4; x++)
            table[2 * w + x] = 80;
        return new WalkGrid(25, 30, 1, 0, 0, w, d, [Level(0, 0, w, d, floor), Level(1, 100, w, d, landing), Level(2, 80, w, d, table)]);
    }

    [Fact]
    public void Joins_AreWhereTouchingCellsShareAHeight()
    {
        var joins = FloorLevelLinks.ComputeJoins(Grid());

        // The stairs' top cells (x 8 and 9 of row 1, within 25 of y 100) join the landing.
        Assert.True(joins[0][1][1 * 10 + 9]);
        Assert.True(joins[0][1][1 * 10 + 8]);
        Assert.False(joins[0][1][1 * 10 + 4]);
        Assert.True(joins[1][0][2 * 10 + 9]);
        // The table is 80 above the floor and 20 below the landing, but nowhere next to the landing.
        Assert.DoesNotContain(true, joins[0][2]);
        Assert.DoesNotContain(true, joins[2][0]);
        Assert.DoesNotContain(true, joins[2][1]);
    }

    [Fact]
    public void Reachable_FollowsJoinsFromTheEntries()
    {
        var grid = Grid();
        var joins = FloorLevelLinks.ComputeJoins(grid);

        var reachable = FloorLevelLinks.ComputeReachable(grid, joins, [(0, 0, 0)]);

        Assert.All(Enumerable.Range(0, 10), x => Assert.True(reachable[0][x]));
        Assert.True(reachable[1][2 * 10 + 5]);
        Assert.DoesNotContain(true, reachable[2]);

        var stand = FloorLevelLinks.OnlyReachable(grid, reachable);
        Assert.Equal(0, stand.Levels[2].WalkableCellCount);
        Assert.Equal(grid.Levels[1].WalkableCellCount, stand.Levels[1].WalkableCellCount);
    }

    [Fact]
    public void Reachable_WithoutEntries_IsEveryCell()
    {
        var grid = Grid();
        var reachable = FloorLevelLinks.ComputeReachable(grid, FloorLevelLinks.ComputeJoins(grid), []);
        Assert.Equal(grid.Levels[2].WalkableCellCount, reachable[2].Count(c => c));
    }

    /// <summary>The committed room data: sh01's table tops are not reachable and Microfilm A's location stands on the floor.</summary>
    [Fact]
    public void CommittedRoomData_TableTopsAreNotReachable()
    {
        var sh01 = Load("sh01");
        Assert.Equal([true, false, false, false], sh01.Floor.Levels.Select(l => l.Reachable));
        Assert.All(sh01.Floor.Levels, l => Assert.Empty(l.Joins));
        var pickup = sh01.Pickups.Single(p => p.Id == 5);
        Assert.Equal(0, pickup.FloorLevel);
        Assert.InRange(pickup.SnapDistance!.Value, 0, RoomDataGenerator.StandCellReach);

        var pl18 = Load("pl18");
        Assert.Equal([true, true, false], pl18.Floor.Levels.Select(l => l.Reachable));
        Assert.Equal([1], pl18.Floor.Levels[0].Joins.Select(j => j.Level));
        Assert.Equal([0], pl18.Floor.Levels[1].Joins.Select(j => j.Level));
    }

    /// <summary>
    /// A 4x3 floor at y 0: a corridor (0,1)-(1,1) that jogs to (2,2)-(3,2), the two halves touching only
    /// at the corner of (1,1) and (2,2). No wall is near the diagonal between their centres.
    /// </summary>
    private static WalkGrid Jog()
    {
        const int w = 4, d = 3;
        var floor = Heights(w, d);
        foreach (var (x, z) in new[] { (0, 1), (1, 1), (2, 2), (3, 2) })
            floor[z * w + x] = 0;
        return new WalkGrid(25, 30, 1, 0, 0, w, d, [Level(0, 0, w, d, floor)]);
    }

    private static readonly IReadOnlyList<CollisionWallSegment> s_noWalls = [];

    [Fact]
    public void DiagonalPinch_IsALinkAndNoCellIsAdded()
    {
        var grid = Jog();

        var links = FloorLevelLinks.FindDiagonalLinks(grid, _ => s_noWalls);

        Assert.Equal([new DiagonalLink(1, 1, 2, 2)], links[0]);
        Assert.Equal(4, grid.Levels[0].WalkableCellCount);
        Assert.False(grid.Levels[0].IsWalkable(2, 1));
        Assert.False(grid.Levels[0].IsWalkable(1, 2));

        // A walk from (0,1) crosses the link to the other half, and does not without it.
        var joins = FloorLevelLinks.ComputeJoins(grid);
        Assert.True(FloorLevelLinks.ComputeReachable(grid, joins, [(0, 0, 1)], links)[0][2 * 4 + 3]);
        Assert.False(FloorLevelLinks.ComputeReachable(grid, joins, [(0, 0, 1)])[0][2 * 4 + 3]);
    }

    [Fact]
    public void DiagonalPinch_WithAWallNearTheDiagonal_IsNotALink()
    {
        var grid = Jog();
        // A wall post 20 units from the corner (50, 50) the diagonal passes through: closer than the player radius.
        IReadOnlyList<CollisionWallSegment> post = [new CollisionWallSegment(64, 36, 64.1f, 36.1f, 1, 0, 1, -100, 100)];

        Assert.Empty(FloorLevelLinks.FindDiagonalLinks(grid, _ => post)[0]);
    }

    /// <summary>
    /// Level 0 at (0,0) and level 1 at (1,1) join, but the cells between them, (1,0) and (0,1), are
    /// walkable on neither level: a walk does not cut that corner between levels either.
    /// </summary>
    [Fact]
    public void Reachable_DoesNotCutACornerBetweenLevels()
    {
        const int w = 2, d = 2;
        var low = Heights(w, d);
        low[0] = 0;
        var high = Heights(w, d);
        high[3] = 10;
        var grid = new WalkGrid(25, 30, 1, 0, 0, w, d, [Level(0, 0, w, d, low), Level(1, 10, w, d, high)]);
        var joins = FloorLevelLinks.ComputeJoins(grid);
        Assert.True(joins[0][1][0]);
        Assert.True(joins[1][0][3]);

        var reachable = FloorLevelLinks.ComputeReachable(grid, joins, [(0, 0, 0)]);

        Assert.False(reachable[1][3]);
    }

    /// <summary>
    /// The bot's reachable cells (PathPlanner.ReachableFromEntries, from each entry's snappedCell) are the
    /// cells ComputeReachable gives from the committed JSON alone, in every room with an entry on the grid.
    /// </summary>
    [Fact]
    public void CommittedRoomData_BotReachabilityMatchesTheGenerator()
    {
        var dir = Path.Combine(RepoRoot(), "data", "rooms");
        var catalog = Nav.RoomCatalog.LoadDirectory(dir);
        var differ = new List<string>();
        var uncovered = new List<string>();
        int covered = 0;
        foreach (var room in catalog.Rooms)
        {
            var doc = Load(room.Id);
            var floor = doc.Floor;
            int w = floor.Width, d = floor.Depth, n = floor.Levels.Count;
            var levels = floor.Levels.Select(l =>
            {
                var bits = Nav.WalkGrid.Decode(l.Walkable, w * d);
                return Level(l.Level, l.Y, w, d, [.. bits.Select(b => b ? l.Y : float.NaN)]);
            }).ToArray();
            var grid = new WalkGrid(floor.CellSize, floor.PlayerRadius, floor.WallMask, floor.Origin[0], floor.Origin[1], w, d, levels);
            var joins = new bool[n][][];
            for (var a = 0; a < n; a++)
            {
                joins[a] = new bool[n][];
                for (var b = 0; b < n; b++)
                    joins[a][b] = floor.Levels[a].Joins.FirstOrDefault(j => j.Level == b) is { } j ? Nav.WalkGrid.Decode(j.Cells, w * d) : new bool[w * d];
            }
            var diagonals = floor.Levels.Select(l => (IReadOnlyList<DiagonalLink>)[.. (l.Diagonals ?? []).Select(x => new DiagonalLink(x[0], x[1], x[2], x[3]))]).ToList();
            var starts = doc.Entries
                .Where(e => e.HasPrimary && !e.DemoOnly && e.FloorLevel.HasValue && e.SnappedCell is { Length: 2 })
                .Select(e => (e.FloorLevel!.Value, e.SnappedCell![0], e.SnappedCell[1]))
                .ToList();
            if (!starts.Any(s => grid.Levels[s.Item1].IsWalkable(s.Item2, s.Item3)))
            {
                uncovered.Add(room.Id);
                continue;
            }
            covered++;
            var expected = FloorLevelLinks.ComputeReachable(grid, joins, starts, diagonals);

            var bot = Nav.PathPlanner.ReachableFromEntries(room, new Nav.WalkGrid(room.Floor));

            for (var l = 0; l < n; l++)
            {
                for (var i = 0; i < w * d; i++)
                {
                    if (expected[l][i] != bot.Contains(new Nav.LevelCell(l, new Nav.Cell(i % w, i / w))))
                        differ.Add($"{room.Id} level {l} cell ({i % w},{i / w}): generator {expected[l][i]}");
                }
            }
        }
        Assert.Empty(differ);
        // A room with no walkable start would be skipped silently: every room in index.json (159) is compared.
        using var index = System.Text.Json.JsonDocument.Parse(File.ReadAllText(Path.Combine(dir, "index.json")));
        int expectedRooms = index.RootElement.GetProperty("roomCount").GetInt32();
        Assert.Empty(uncovered);
        Assert.Equal(expectedRooms, covered);
    }

    private static string RepoRoot()
    {
        var dir = new DirectoryInfo(AppContext.BaseDirectory);
        while (dir != null && !File.Exists(Path.Combine(dir.FullName, "biorand-re0.slnx")))
            dir = dir.Parent;
        return dir!.FullName;
    }

    private static RoomDataDocument Load(string room)
    {
        var dir = new DirectoryInfo(AppContext.BaseDirectory);
        while (dir != null && !File.Exists(Path.Combine(dir.FullName, "biorand-re0.slnx")))
            dir = dir.Parent;
        return RoomDataJson.DeserializeRoom(File.ReadAllText(Path.Combine(dir!.FullName, "data", "rooms", $"{room}.json")));
    }

    private static float[] Heights(int w, int d) => Enumerable.Repeat(float.NaN, w * d).ToArray();

    private static WalkGridLevel Level(int level, float y, int w, int d, float[] heights)
    {
        var bitmap = new byte[(w * d + 7) >> 3];
        var count = 0;
        for (var i = 0; i < heights.Length; i++)
        {
            if (float.IsNaN(heights[i]))
                continue;
            bitmap[i >> 3] |= (byte)(1 << (i & 7));
            count++;
        }
        return new WalkGridLevel(level, y, w, d, count, bitmap, heights);
    }
}
