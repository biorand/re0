using System.Numerics;
using IntelOrca.Biohazard.BioRand.RE0.Bot;
using IntelOrca.Biohazard.BioRand.RE0.Bot.Playthrough;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests.Bot;

public sealed class PickupPlannerTests
{
    private static RoomCatalog Catalog => RoutePlannerTests.Catalog.Value;

    private static float Distance(WalkGrid grid, Cell c, Vector3 item) => Vector2.Distance(grid.CenterOf(c), new Vector2(item.X, item.Z));

    [Fact]
    public void FloorItem_StandsInTheClosestBand()
    {
        var room = Catalog.Get("sh08")!;
        var grid = new WalkGrid(room.Floor);
        var plan = PickupPlanner.Plan(room, 8, grid);

        Assert.True(plan.IsPlayable, plan.Problem);
        Assert.Equal(room.Pickups.First(p => p.Id == 8).Position, plan.Item);
        float nearest = grid.WalkableCells(plan.Level).Min(c => Distance(grid, c, plan.Item));
        float limit = Math.Max(PickupPlanner.NearDistance, nearest + grid.CellSize * 0.75f);
        Assert.All(plan.Goals, c => Assert.True(Distance(grid, c, plan.Item) <= limit));
        Assert.Contains(plan.Goals, c => Distance(grid, c, plan.Item) == nearest);
        Assert.Equal(new Vector2(plan.Item.X, plan.Item.Z), plan.FacePoint(Vector2.Zero));
        Assert.DoesNotContain(plan.Goals, plan.Avoid.Contains);
    }

    [Fact]
    public void TableItem_OffTheGrid_IsStillPlanned()
    {
        // ch0e/0 lies 81.8 units from the nearest walkable cell centre (a table).
        var room = Catalog.Get("ch0e")!;
        var grid = new WalkGrid(room.Floor);
        var plan = PickupPlanner.Plan(room, 0, grid);

        Assert.True(plan.IsPlayable, plan.Problem);
        Assert.InRange(plan.Gap, 80f, 83f);
        Assert.All(plan.Goals, c => Assert.True(Distance(grid, c, plan.Item) <= plan.Gap + grid.CellSize * 0.75f + 0.01f));
        Assert.Null(PickupPlanner.CheckReachable(plan, grid, room.GetEntry(0)));
    }

    [Fact]
    public void LivePosition_MovesTheGoals()
    {
        var room = Catalog.Get("sh08")!;
        var grid = new WalkGrid(room.Floor);
        var data = PickupPlanner.Plan(room, 8, grid);
        // The game reports the item somewhere else on the same floor: the walkable cell farthest from it.
        var far = grid.WalkableCells(data.Level).MaxBy(c => Distance(grid, c, data.Item));
        var moved = new Vector3(grid.CenterOf(far).X, data.Item.Y, grid.CenterOf(far).Y);
        var live = PickupPlanner.Plan(room, 8, grid, moved);

        Assert.True(live.IsPlayable, live.Problem);
        Assert.Equal(moved, live.Item);
        Assert.NotEqual(data.Goals.OrderBy(c => c.X).ThenBy(c => c.Z), live.Goals.OrderBy(c => c.X).ThenBy(c => c.Z));
    }

    [Fact]
    public void ScriptPickup_UsesItsTriggerZone()
    {
        var room = Catalog.Get("ch0e")!;
        var plan = PickupPlanner.Plan(room, 104);

        Assert.True(plan.IsPlayable, plan.Problem);
        Assert.NotNull(plan.Zone);
        var zone = plan.Zone!;
        var inside = new Vector2(zone.Center[0], zone.Center[2]);
        Assert.Equal(zone.Bounds.ClosestPointXZ(inside + new Vector2(500, 0)), plan.FacePoint(inside + new Vector2(500, 0)));
    }

    [Fact]
    public void UnknownLocation_SaysSo()
    {
        var plan = PickupPlanner.Plan(Catalog.Get("sh08")!, 77);
        Assert.False(plan.IsPlayable);
        Assert.Equal("location sh08/77 is not in the room data", plan.Problem);
    }

    [Fact]
    public void RaisedFloorWithoutStairs_IsUnreachableFromTheEntry()
    {
        var room = Catalog.Get("sh01")!;
        var grid = new WalkGrid(room.Floor);
        var plan = PickupPlanner.Plan(room, 5, grid);

        Assert.True(plan.IsPlayable, plan.Problem);
        Assert.Equal(1, plan.Level);
        Assert.Contains("floor level 1", PickupPlanner.CheckReachable(plan, grid, room.GetEntry(0)));
    }

    [Fact]
    public void PathAcrossLevels_ChangesLevelOnSharedCells()
    {
        // Level 0 is a ramp of cells x 0..5 rising to y 80; level 1 overlaps it at x 5 and goes on to x 9.
        var grid = new WalkGrid(TwoLevels(level1MinY: 75, level1MaxY: 100));
        var path = PathPlanner.FindPathAcrossLevels(grid, 0, new Cell(0, 0), 1, new HashSet<Cell> { new(9, 0) });

        Assert.NotNull(path);
        Assert.Equal(new LevelCell(0, new Cell(0, 0)), path![0]);
        Assert.Equal(new LevelCell(1, new Cell(9, 0)), path[^1]);
        Assert.Contains(new LevelCell(1, new Cell(5, 0)), path);
        Assert.True(PathPlanner.CanReach(grid, new Vector3(12, 0, 12), new NavGoal(1, new HashSet<Cell> { new(9, 0) }, new HashSet<Cell>(), "t")));
        Assert.Null(PathPlanner.FindPathAcrossLevels(grid, 0, new Cell(0, 0), 1, new HashSet<Cell> { new(9, 0) }, new HashSet<Cell> { new(5, 0) }));
    }

    [Fact]
    public void PathAcrossLevels_DoesNotClimbToABalcony()
    {
        // Same cells, but level 1 is a balcony at y 200, above the top of the ramp.
        var grid = new WalkGrid(TwoLevels(level1MinY: 200, level1MaxY: 200));

        Assert.Null(PathPlanner.FindPathAcrossLevels(grid, 0, new Cell(0, 0), 1, new HashSet<Cell> { new(9, 0) }));
    }

    /// <summary>A player on the balcony (level 1, y 200) above a ground goal cell has not arrived; on the ground, or on the balcony's own goal, they have.</summary>
    [Fact]
    public void Arrival_NeedsTheGoalsFloorLevel()
    {
        var grid = new WalkGrid(TwoLevels(level1MinY: 200, level1MaxY: 200));
        var cell = new Cell(5, 0);
        var at = grid.CenterOf(cell);
        var ground = new NavGoal(0, new HashSet<Cell> { cell }, new HashSet<Cell>(), "ground");
        var balcony = new NavGoal(1, new HashSet<Cell> { cell }, new HashSet<Cell>(), "balcony");

        Assert.True(DoorSweeper.IsAtGoal(ground, grid, at, 0));
        Assert.False(DoorSweeper.IsAtGoal(ground, grid, at, 200));
        Assert.True(DoorSweeper.IsAtGoal(balcony, grid, at, 200));
        Assert.False(DoorSweeper.IsAtGoal(balcony, grid, at, 0));
    }

    private static RoomFloor TwoLevels(float level1MinY, float level1MaxY) => new()
    {
        CellSize = 25,
        Width = 10,
        Depth = 1,
        Levels =
        [
            new RoomFloorLevel { Level = 0, Y = 0, MinY = 0, MaxY = 80, HasStairs = true, Walkable = Bits(10, 0, 1, 2, 3, 4, 5) },
            new RoomFloorLevel { Level = 1, Y = level1MinY, MinY = level1MinY, MaxY = level1MaxY, Walkable = Bits(10, 5, 6, 7, 8, 9) },
        ],
    };

    private static string Bits(int count, params int[] set)
    {
        var bytes = new byte[(count + 7) / 8];
        foreach (var i in set)
            bytes[i >> 3] |= (byte)(1 << (i & 7));
        return Convert.ToBase64String(bytes);
    }
}
