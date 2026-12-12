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

    /// <summary>
    /// Items the floor stops short of (sh1a/1 at 82.7, sh01/5 at 87): the take prompt's reach is not
    /// measured, so every goal cell is within 5 units of the nearest one and the bot presses as close as the floor allows.
    /// </summary>
    [Theory]
    [InlineData("sh1a", 1, 82.7f)]
    [InlineData("sh01", 5, 87f)]
    public void FarItem_PressesFromTheNearestBand(string roomId, int location, float expectedGap)
    {
        var room = Catalog.Get(roomId)!;
        var grid = new WalkGrid(room.Floor);
        var plan = PickupPlanner.Plan(room, location, grid);

        Assert.True(plan.IsPlayable, plan.Problem);
        Assert.InRange(plan.Gap, expectedGap - 1, expectedGap + 1);
        Assert.All(plan.Goals, c => Assert.InRange(Distance(grid, c, plan.Item), plan.Gap, plan.Gap + PickupPlanner.FarBand + 0.01f));
        Assert.Contains(plan.Goals, c => Math.Abs(Distance(grid, c, plan.Item) - plan.Gap) < 0.01f);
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

    /// <summary>
    /// Items on tables and counters (y 75 to 100 surfaces no stairs or ramp reach) are taken from the
    /// floor beside them: the stand cells are on a level a walk from the door entries reaches. sh1a/2
    /// is past a corridor jog the grid joins with a bridge cell.
    /// </summary>
    [Theory]
    [InlineData("sh01", 5)]
    [InlineData("sh10", 3)]
    [InlineData("sh0d", 2)]
    [InlineData("sh02", 0)]
    [InlineData("sh1a", 2)]
    public void TableTopItem_IsTakenFromTheFloorAWalkReaches(string roomId, int locationId)
    {
        var room = Catalog.Get(roomId)!;
        var grid = new WalkGrid(room.Floor);
        var plan = PickupPlanner.Plan(room, locationId, grid);

        Assert.True(plan.IsPlayable, plan.Problem);
        Assert.True(grid.IsReachable(plan.Level));
        foreach (var entry in room.Entries.Where(e => e.IsUsable))
        {
            Assert.Null(PickupPlanner.CheckReachable(plan, grid, entry));
            int level = grid.NearestLevel(entry.Position.Y);
            var start = grid.NearestWalkable(level, new Vector2(entry.Position.X, entry.Position.Z), DoorPlanner.EntrySnapDistance)!.Value;
            var path = PathPlanner.FindPathAcrossLevels(grid, level, start, plan.Level, plan.Goals, plan.Avoid);
            Assert.NotNull(path);
            Assert.Contains(path![^1].Cell, plan.Goals);
        }
    }

    /// <summary>sh01's table tops (levels 1 to 3) have no stairs: no walk from the floor gets onto them.</summary>
    [Fact]
    public void TableTop_HasNoPathFromTheFloor()
    {
        var room = Catalog.Get("sh01")!;
        var grid = new WalkGrid(room.Floor);
        var entry = room.GetEntry(0)!;
        var start = grid.NearestWalkable(0, new Vector2(entry.Position.X, entry.Position.Z), DoorPlanner.EntrySnapDistance)!.Value;

        Assert.True(grid.IsReachable(0));
        for (int level = 1; level < grid.LevelCount; level++)
        {
            Assert.False(grid.IsReachable(level));
            Assert.Null(PathPlanner.FindPathAcrossLevels(grid, 0, start, level, grid.WalkableCells(level).ToHashSet()));
        }
        // An item at y 88 is stood for from the floor; a player seen at y 88 is on a table top.
        Assert.Equal(0, grid.NearestReachableLevel(88));
        Assert.False(grid.IsReachable(grid.NearestLevel(88)));
    }

    /// <summary>pl18's stairs join the floor (level 0) to the landing at y 200 (level 1); the y 760 level is not reached.</summary>
    [Fact]
    public void Stairs_JoinTheirLevels()
    {
        var room = Catalog.Get("pl18")!;
        var grid = new WalkGrid(room.Floor);
        var entry = room.GetEntry(0)!;
        var start = grid.NearestWalkable(0, new Vector2(entry.Position.X, entry.Position.Z), DoorPlanner.EntrySnapDistance)!.Value;

        var up = PathPlanner.FindPathAcrossLevels(grid, 0, start, 1, grid.WalkableCells(1).ToHashSet());
        Assert.NotNull(up);
        Assert.Contains(up!, c => c.Level == 0);
        Assert.Null(PathPlanner.FindPathAcrossLevels(grid, 0, start, 2, grid.WalkableCells(2).ToHashSet()));
        Assert.False(grid.IsReachable(2));
    }

    [Fact]
    public void PathAcrossLevels_WithJoins_ChangesLevelOnlyAtJoinCells()
    {
        // The same ramp and level 1, with level ranges that overlap everywhere: only the join cells
        // (x 5 on level 0, x 5 on level 1) change level.
        var floor = TwoLevels(level1MinY: 0, level1MaxY: 100);
        floor.Levels[0].Joins = [new RoomFloorJoin { Level = 1, Cells = Bits(10, 5) }];
        floor.Levels[1].Joins = [new RoomFloorJoin { Level = 0, Cells = Bits(10, 5) }];
        var grid = new WalkGrid(floor);

        var path = PathPlanner.FindPathAcrossLevels(grid, 0, new Cell(0, 0), 1, new HashSet<Cell> { new(9, 0) });
        Assert.NotNull(path);
        Assert.Contains(new LevelCell(1, new Cell(5, 0)), path!);
        Assert.Null(PathPlanner.FindPathAcrossLevels(grid, 0, new Cell(0, 0), 1, new HashSet<Cell> { new(9, 0) }, new HashSet<Cell> { new(5, 0) }));

        // No joins: a level over the floor is not reached, whatever its height range.
        floor.Levels[0].Joins = [];
        floor.Levels[1].Joins = [];
        Assert.Null(PathPlanner.FindPathAcrossLevels(new WalkGrid(floor), 0, new Cell(0, 0), 1, new HashSet<Cell> { new(9, 0) }));
    }

    [Fact]
    public void UseItem_SterilizingAgent_HasItsZoneInCh06()
    {
        var room = Catalog.Get("ch06")!;
        var grid = new WalkGrid(room.Floor);
        var plan = UseItemPlanner.Plan(room, 96, grid);

        Assert.True(plan.IsPlayable, plan.Problem);
        Assert.Equal(2, plan.Zone!.Index);
        Assert.Equal(4, plan.Trigger!.Trigger);
        Assert.Equal([221], plan.Trigger.FlagsSet);
        Assert.All(room.Entries.Where(e => e.IsUsable), e => Assert.Null(UseItemPlanner.CheckReachable(plan, grid, e)));
        Assert.Equal("no zone of ch06 has a use-item trigger for item 97", UseItemPlanner.Plan(room, 97, grid).Problem);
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

    /// <summary>
    /// The ramp and level 1 share cell x 5; when level 1 starts at the top of the ramp the room data
    /// joins them there (the generator's <c>joins</c>), and a balcony above it has no joins.
    /// </summary>
    private static RoomFloor TwoLevels(float level1MinY, float level1MaxY)
    {
        bool joined = level1MinY <= 80 + 5;
        return new()
        {
            CellSize = 25,
            Width = 10,
            Depth = 1,
            Levels =
            [
                new RoomFloorLevel
                {
                    Level = 0, Y = 0, MinY = 0, MaxY = 80, HasStairs = true, Walkable = Bits(10, 0, 1, 2, 3, 4, 5),
                    Joins = joined ? [new RoomFloorJoin { Level = 1, Cells = Bits(10, 5) }] : [],
                },
                new RoomFloorLevel
                {
                    Level = 1, Y = level1MinY, MinY = level1MinY, MaxY = level1MaxY, Walkable = Bits(10, 5, 6, 7, 8, 9),
                    Joins = joined ? [new RoomFloorJoin { Level = 0, Cells = Bits(10, 5) }] : [],
                },
            ],
        };
    }

    private static string Bits(int count, params int[] set)
    {
        var bytes = new byte[(count + 7) / 8];
        foreach (var i in set)
            bytes[i >> 3] |= (byte)(1 << (i & 7));
        return Convert.ToBase64String(bytes);
    }
}
