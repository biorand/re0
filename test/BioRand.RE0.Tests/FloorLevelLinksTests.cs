using IntelOrca.Biohazard.BioRand.RE0.Rooms;
using IntelOrca.Biohazard.Mt.Collision;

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
