namespace IntelOrca.Biohazard.BioRand.RE0.Bot.Playthrough;

/// <summary>
/// Where to stand to use an item for a puzzle: walkable cells next to the zone of the room's
/// <c>use-item</c> trigger for that item (<c>.bes2</c> condition 8, UseItemInZone).
/// </summary>
public sealed record UseItemPlan(
    RoomMap Room,
    int ItemId,
    RoomZone? Zone,
    RoomZoneTrigger? Trigger,
    int Level,
    IReadOnlySet<Cell> Goals,
    IReadOnlySet<Cell> Avoid,
    string? Problem)
{
    public bool IsPlayable => Problem is null && Goals.Count > 0;

    public NavGoal ToNavGoal() => new(Level, Goals, Avoid, $"use{ItemId}");
}

public static class UseItemPlanner
{
    public const string UseItemKind = "use-item";

    private static readonly RoomDoor s_noDoor = new() { DoorId = -1 };

    public static UseItemPlan Plan(RoomMap room, int itemId, WalkGrid? grid = null)
    {
        grid ??= new WalkGrid(room.Floor);
        var uses = room.Zones
            .Where(z => !z.Empty)
            .SelectMany(z => z.Triggers.Where(t => !t.Disabled && t.Kind == UseItemKind && t.TriggerItemId == itemId).Select(t => (Zone: z, Trigger: t)))
            .ToList();
        if (uses.Count == 0)
            return Failed(room, itemId, $"no zone of {room.Id} has a use-item trigger for item {itemId}");
        if (grid.LevelCount == 0)
            return Failed(room, itemId, "room has no walk grid");

        string? problem = null;
        foreach (var (zone, trigger) in uses)
        {
            int level = grid.NearestReachableLevel(zone.Center[1]);
            var goals = DoorPlanner.FindGoals(grid, level, zone, DoorInteraction.Press);
            var avoid = DoorPlanner.FindWalkInCells(room, s_noDoor, grid, level);
            goals.ExceptWith(avoid);
            if (goals.Count > 0)
                return new UseItemPlan(room, itemId, zone, trigger, level, goals, avoid, null);
            problem ??= $"no walkable cell next to zone b[{zone.Index}] where item {itemId} is used";
        }
        return Failed(room, itemId, problem!);
    }

    /// <summary>A path from an entry of the room to where the item is used, or why there is none.</summary>
    public static string? CheckReachable(UseItemPlan plan, WalkGrid grid, RoomEntry? entry)
    {
        if (!plan.IsPlayable)
            return plan.Problem;
        if (entry is not { Pos: not null })
            return null;
        return PathPlanner.CanReachFromEntry(grid, entry, plan.ToNavGoal())
            ? null
            : $"no walkable path from entry {entry.Index} to zone b[{plan.Zone!.Index}] where item {plan.ItemId} is used";
    }

    private static UseItemPlan Failed(RoomMap room, int itemId, string problem) =>
        new(room, itemId, null, null, -1, new HashSet<Cell>(), new HashSet<Cell>(), problem);
}
