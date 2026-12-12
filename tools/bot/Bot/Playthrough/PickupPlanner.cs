using System.Numerics;

namespace IntelOrca.Biohazard.BioRand.RE0.Bot.Playthrough;

/// <summary>
/// Where to stand to take an item: walkable cells on the item's floor level close to it, the closest
/// band first, so the bot faces the item from just in front of it.
/// </summary>
public sealed record PickupPlan(
    RoomMap Room,
    int LocationId,
    Vector3 Item,
    int Level,
    IReadOnlySet<Cell> Goals,
    IReadOnlySet<Cell> Avoid,
    RoomZone? Zone,
    float Gap,
    string? Problem)
{
    public bool IsPlayable => Problem is null && Goals.Count > 0;

    /// <summary>The point to face: the item, or the closest point of a script pickup's zone.</summary>
    public Vector2 FacePoint(Vector2 from) =>
        Zone is null ? new Vector2(Item.X, Item.Z) : Zone.Bounds.ClosestPointXZ(from);

    public NavGoal ToNavGoal() => new(Level, Goals, Avoid, $"pickup{LocationId}");
}

public static class PickupPlanner
{
    /// <summary>
    /// The farthest the closest walkable cell may be from an item. Items on tables sit up to ~100
    /// units from the floor grid (pl03/6 is 99.3 in the room data).
    /// </summary>
    public const float MaxGap = 110f;

    /// <summary>Cells up to this far from the item are goals when the item is on open floor.</summary>
    public const float NearDistance = 45f;

    /// <summary>When the nearest floor cell is farther than <see cref="NearDistance"/>, goals are the cells within this much of it.</summary>
    public const float FarBand = 5f;

    private static readonly RoomDoor s_noDoor = new() { DoorId = -1 };

    /// <param name="livePosition">The item's position from the game (local coordinates), when it is known.</param>
    public static PickupPlan Plan(RoomMap room, int locationId, WalkGrid? grid = null, Vector3? livePosition = null)
    {
        grid ??= new WalkGrid(room.Floor);
        if (grid.LevelCount == 0)
            return Failed(room, locationId, "room has no walk grid");

        if (room.Pickups.FirstOrDefault(p => p.Id == locationId) is { } pickup)
        {
            var item = livePosition ?? pickup.Position;
            int level = pickup.FloorLevel is int l && l >= 0 && l < grid.LevelCount && livePosition is null
                ? l
                : grid.NearestReachableLevel(item.Y);
            var xz = new Vector2(item.X, item.Z);
            // Stand where a walk from a door entry gets to: cells under a counter or walled in
            // behind furniture are walkable on the grid but no use.
            var reachable = PathPlanner.ReachableFromEntries(room, grid);
            var standable = grid.WalkableCells(level).ToList();
            bool walked = standable.Any(c => reachable.Contains(new LevelCell(level, c)));
            if (walked)
                standable.RemoveAll(c => !reachable.Contains(new LevelCell(level, c)));
            var cells = standable.Select(c => (Cell: c, Distance: Vector2.Distance(grid.CenterOf(c), xz))).ToList();
            if (cells.Count == 0)
                return Failed(room, locationId, $"no walkable cell on floor level {level}");
            float nearest = cells.Min(c => c.Distance);
            if (nearest > MaxGap)
                return Failed(room, locationId, $"the item is {nearest:0} units from the nearest {(walked ? "cell a walk from the door entries reaches" : "walkable cell")}") with { Item = item, Level = level, Gap = nearest };
            // An item the floor stops short of (on a table, behind a counter) is taken from as close as the
            // floor allows: the take prompt's reach is not measured, so only the nearest band is a goal.
            float limit = nearest > NearDistance ? nearest + FarBand : Math.Max(NearDistance, nearest + grid.CellSize * 0.75f);
            var goals = cells.Where(c => c.Distance <= limit).Select(c => c.Cell).ToHashSet();
            var avoid = DoorPlanner.FindWalkInCells(room, s_noDoor, grid, level);
            goals.ExceptWith(avoid);
            if (goals.Count == 0)
                return Failed(room, locationId, "every cell next to the item is in a walk-in door zone") with { Item = item, Level = level, Gap = nearest };
            return new PickupPlan(room, locationId, item, level, goals, avoid, null, nearest, null);
        }

        if (room.ScriptPickups.FirstOrDefault(p => p.MapLocationId == locationId) is { } script)
        {
            var zone = room.GetZone(script.ZoneLayer, script.Zone);
            if (zone is null)
                return Failed(room, locationId, $"script pickup zone {script.ZoneLayer}[{script.Zone}] not found");
            int level = grid.NearestReachableLevel(zone.Center[1]);
            var goals = DoorPlanner.FindGoals(grid, level, zone, DoorInteraction.Press);
            var avoid = DoorPlanner.FindWalkInCells(room, s_noDoor, grid, level);
            goals.ExceptWith(avoid);
            if (goals.Count == 0)
                return Failed(room, locationId, $"no walkable cell near script pickup zone {script.ZoneLayer}[{script.Zone}]") with { Zone = zone, Level = level };
            float gap = goals.Min(c => zone.Bounds.DistanceXZ(grid.CenterOf(c)));
            return new PickupPlan(room, locationId, zone.CenterPosition, level, goals, avoid, zone, gap, null);
        }

        return Failed(room, locationId, $"location {room.Id}/{locationId} is not in the room data");
    }

    /// <summary>
    /// A path from an entry of the room to the pickup, or why there is none.
    /// </summary>
    public static string? CheckReachable(PickupPlan plan, WalkGrid grid, RoomEntry? entry)
    {
        if (!plan.IsPlayable)
            return plan.Problem;
        if (entry is not { Pos: not null })
            return null;
        if (PathPlanner.CanReachFromEntry(grid, entry, plan.ToNavGoal()))
            return null;
        int entryLevel = PathPlanner.EntryStart(grid, entry)?.Level ?? -1;
        return entryLevel == plan.Level
            ? $"no walkable path from entry {entry.Index} to the item"
            : $"the item's stand cells are on floor level {plan.Level} (y {grid.LevelY(plan.Level):0}) and no stairs or ramp in the walk grid join it to entry {entry.Index} on level {entryLevel}";
    }

    private static PickupPlan Failed(RoomMap room, int locationId, string problem) =>
        new(room, locationId, Vector3.Zero, -1, new HashSet<Cell>(), new HashSet<Cell>(), null, 0, problem);
}
