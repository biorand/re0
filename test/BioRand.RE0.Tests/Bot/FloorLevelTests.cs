using System.Numerics;
using IntelOrca.Biohazard.BioRand.RE0.Bot;
using IntelOrca.Biohazard.BioRand.RE0.Bot.Playthrough;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests.Bot;

/// <summary>Floor levels, joins and diagonal links as the bot reads them from the room data.</summary>
public sealed class FloorLevelTests
{
    private static RoomCatalog Catalog => RoutePlannerTests.Catalog.Value;

    /// <summary>
    /// The cells the room data used to add at diagonal pinches, closer to a wall than the player radius:
    /// they are not walkable, and a diagonal link joins the two cells that touch at the corner instead.
    /// </summary>
    [Theory]
    [InlineData("sh1a", 0, 37, 26)]
    [InlineData("pl02", 0, 9, 7)]
    [InlineData("tr08", 0, 16, 14)]
    [InlineData("tr15", 0, 16, 14)]
    [InlineData("tr22", 0, 16, 14)]
    [InlineData("sh00", 4, 36, 25)]
    [InlineData("sh00", 4, 43, 25)]
    [InlineData("sh0a", 4, 36, 25)]
    [InlineData("sh29", 4, 43, 25)]
    [InlineData("tr11", 1, 10, 5)]
    [InlineData("bt02", 1, 52, 44)]
    [InlineData("bt08", 1, 52, 44)]
    public void PinchCells_AreNotWalkable(string room, int level, int x, int z)
    {
        var grid = new WalkGrid(Catalog.Get(room)!.Floor);
        Assert.False(grid.IsWalkable(level, new Cell(x, z)));
        Assert.Contains(Catalog.Get(room)!.Floor.Levels[level].Diagonals!, d => Math.Abs(d[0] - x) + Math.Abs(d[1] - z) == 1 && Math.Abs(d[2] - x) + Math.Abs(d[3] - z) == 1);
    }

    /// <summary>sh1a's corridor turns at its narrowest: every pickup is past the jog, which the walk crosses by its link.</summary>
    [Fact]
    public void Sh1a_PickupsAreReachedThroughTheLink()
    {
        var room = Catalog.Get("sh1a")!;
        var grid = new WalkGrid(room.Floor);
        Assert.True(grid.IsDiagonalLink(0, new Cell(36, 26), new Cell(37, 27)));
        Assert.True(grid.IsDiagonalLink(0, new Cell(37, 27), new Cell(36, 26)));
        Assert.False(grid.IsDiagonalLink(0, new Cell(36, 27), new Cell(37, 26)));

        var entry = room.GetEntry(0)!;
        foreach (var pickup in room.Pickups)
        {
            var plan = PickupPlanner.Plan(room, pickup.Id, grid);
            Assert.True(plan.IsPlayable, plan.Problem);
            Assert.Null(PickupPlanner.CheckReachable(plan, grid, entry));
        }
        // The route over the link keeps both corner cells as waypoints, and has line of sight between them.
        var goal = new NavGoal(0, new HashSet<Cell> { new(36, 26) }, new HashSet<Cell>(), "past the jog");
        var route = PathPlanner.FindRoute(grid, PathPlanner.EntryStart(grid, entry)!.Value, goal)!;
        Assert.Equal([new LevelCell(0, new Cell(37, 27)), new LevelCell(0, new Cell(36, 26))], route.TakeLast(2));
        Assert.True(grid.HasLineOfSight(0, grid.CenterOf(new Cell(36, 26)), grid.CenterOf(new Cell(37, 27))));
    }

    private static RoomFloorLevel Level(int level, float y, string walkable, params RoomFloorJoin[] joins) =>
        new() { Level = level, Y = y, MinY = y, MaxY = y, Walkable = walkable, Joins = [.. joins] };

    private static string Bits(int count, params int[] set)
    {
        var bytes = new byte[(count + 7) / 8];
        foreach (var i in set)
            bytes[i >> 3] |= (byte)(1 << (i & 7));
        return Convert.ToBase64String(bytes);
    }

    /// <summary>
    /// An entry stands where the room data snapped it (an override can put it on another cell than the
    /// nearest one): the reachable cells start there. Cells 0..2 and 6..8 of a 9x1 floor are not joined.
    /// </summary>
    [Fact]
    public void ReachableFromEntries_StartsOnTheEntrysSnappedCell()
    {
        var room = new RoomMap
        {
            Floor = new RoomFloor { CellSize = 25, Width = 9, Depth = 1, Levels = [Level(0, 0, Bits(9, 0, 1, 2, 6, 7, 8))] },
            Entries = [new RoomEntry { Index = 0, Pos = [12.5f, 0, 12.5f], HasPrimary = true, FloorLevel = 0, SnappedCell = [7, 0] }],
        };
        var grid = new WalkGrid(room.Floor);

        var reachable = PathPlanner.ReachableFromEntries(room, grid);

        Assert.Equal([6, 7, 8], reachable.Select(c => c.Cell.X).Order());
        Assert.Equal(new LevelCell(0, new Cell(7, 0)), PathPlanner.EntryStart(grid, room.Entries[0]));
    }

    /// <summary>Without joins in the room data, levels whose height ranges overlap do not join.</summary>
    [Fact]
    public void LevelsWithoutJoins_DoNotJoin()
    {
        var floor = new RoomFloor
        {
            CellSize = 25,
            Width = 4,
            Depth = 1,
            Levels =
            [
                new RoomFloorLevel { Level = 0, Y = 0, MinY = 0, MaxY = 50, Walkable = Bits(4, 0, 1, 2) },
                new RoomFloorLevel { Level = 1, Y = 50, MinY = 40, MaxY = 60, Walkable = Bits(4, 2, 3) },
            ],
        };
        var grid = new WalkGrid(floor);

        Assert.Empty(grid.LevelSteps(0, new Cell(2, 0), 1));
        Assert.Null(PathPlanner.FindPathAcrossLevels(grid, 0, new Cell(0, 0), 1, new HashSet<Cell> { new(3, 0) }));
    }

    /// <summary>
    /// Level 0 at (0,0) and level 1 at (1,1) are join cells of each other, but (1,0) and (0,1) are walkable
    /// on neither level: the step would cut a corner, as a diagonal on one level may not.
    /// </summary>
    [Fact]
    public void LevelSteps_DoNotCutACorner()
    {
        var floor = new RoomFloor
        {
            CellSize = 25,
            Width = 2,
            Depth = 2,
            Levels =
            [
                Level(0, 0, Bits(4, 0), new RoomFloorJoin { Level = 1, Cells = Bits(4, 0) }),
                Level(1, 10, Bits(4, 3), new RoomFloorJoin { Level = 0, Cells = Bits(4, 3) }),
            ],
        };
        var grid = new WalkGrid(floor);
        Assert.Empty(grid.LevelSteps(0, new Cell(0, 0), 1));

        // With (1,0) and (0,1) walkable on level 1 the corner is open.
        floor.Levels[1].Walkable = Bits(4, 1, 2, 3);
        Assert.Equal([new Cell(1, 1)], new WalkGrid(floor).LevelSteps(0, new Cell(0, 0), 1));
    }

    /// <summary>A player seen on the table top in sh01 is on that level; an item there is stood for from the floor.</summary>
    [Fact]
    public void NearestLevel_IsTheObservedLevel_NearestReachableLevel_IsWhereToStand()
    {
        var grid = new WalkGrid(Catalog.Get("sh01")!.Floor);
        int table = grid.NearestLevel(80);
        Assert.NotEqual(0, table);
        Assert.False(grid.IsReachable(table));
        Assert.Equal(0, grid.NearestReachableLevel(80));
        Assert.Equal(0, grid.NearestLevel(0));
    }
}
