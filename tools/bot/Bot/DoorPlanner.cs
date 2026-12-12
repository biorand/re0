using System.Numerics;

namespace IntelOrca.Biohazard.BioRand.RE0.Bot;

public enum DoorInteraction
{
    Unsupported,
    Press,
    WalkIn,
}

public sealed record EntryRoute(RoomEntry Entry, Cell Start, IReadOnlyList<Cell> Path, IReadOnlyList<Vector2> Waypoints)
{
    public float Length(WalkGrid grid)
    {
        float total = 0;
        var points = Path.Select(grid.CenterOf).ToList();
        for (int i = 1; i < points.Count; i++)
            total += Vector2.Distance(points[i - 1], points[i]);
        return total;
    }
}

public sealed record DoorPlan(
    RoomMap Room,
    RoomDoor Door,
    RoomDoorBinding? Binding,
    RoomZone? Zone,
    DoorInteraction Interaction,
    int Level,
    IReadOnlySet<Cell> Goals,
    IReadOnlySet<Cell> Avoid,
    IReadOnlyList<EntryRoute> Routes,
    string? Problem,
    float ApproachGap = 0)
{
    public bool IsZoneOutOfReach => Interaction == DoorInteraction.Press && ApproachGap > DoorPlanner.PressReach;

    public bool IsPlayable => Problem is null && Zone is not null && Interaction != DoorInteraction.Unsupported && Goals.Count > 0;

    public NavGoal ToNavGoal() => new(Level, Goals, Avoid, $"door{Door.DoorId}");

    public Vector2 FacePoint(Vector2 from) =>
        Interaction == DoorInteraction.WalkIn || Zone is null
            ? new Vector2(Zone?.Center[0] ?? from.X, Zone?.Center[2] ?? from.Y)
            : Zone.Bounds.ClosestPointXZ(from);
}

public static class DoorPlanner
{
    public const float PressReach = 55f;
    public const float MaxApproachGap = 130f;
    public const float EntrySnapDistance = 60f;

    public static DoorInteraction InteractionOf(RoomDoorBinding binding) => binding.CondName switch
    {
        "DoorInteract" or "ExamineZone" => DoorInteraction.Press,
        "EnterZone" => DoorInteraction.WalkIn,
        _ => DoorInteraction.Unsupported,
    };

    public static DoorPlan Plan(RoomMap room, RoomDoor door, WalkGrid? grid = null)
    {
        grid ??= new WalkGrid(room.Floor);
        var binding = door.Bindings.FirstOrDefault(b => InteractionOf(b) != DoorInteraction.Unsupported && room.GetZone(b.ZoneLayer, b.Zone) is not null)
            ?? door.Bindings.FirstOrDefault();
        if (binding is null)
            return Failed(room, door, null, null, "door has no trigger binding");
        var interaction = InteractionOf(binding);
        if (interaction == DoorInteraction.Unsupported)
            return Failed(room, door, binding, null, $"binding {binding.CondName} is not supported by bot v0");
        var zone = room.GetZone(binding.ZoneLayer, binding.Zone);
        if (zone is null)
            return Failed(room, door, binding, null, $"zone {binding.ZoneLayer}[{binding.Zone}] not found");
        if (grid.LevelCount == 0)
            return Failed(room, door, binding, zone, "room has no walk grid");

        DoorPlan? fallback = null;
        foreach (int level in CandidateLevels(grid, zone, interaction))
        {
            var plan = PlanOnLevel(room, door, binding, zone, interaction, grid, level);
            if (plan.Problem is null && plan.Routes.Count > 0)
                return plan;
            if (fallback is null || fallback.Problem is not null && plan.Problem is null)
                fallback = plan;
        }
        return fallback!;
    }

    public static IEnumerable<int> CandidateLevels(WalkGrid grid, RoomZone zone, DoorInteraction interaction)
    {
        int nearest = grid.NearestReachableLevel(zone.Center[1]);
        if (interaction != DoorInteraction.WalkIn)
            return [nearest];
        float min = zone.Bounds.Min[1];
        float max = zone.Bounds.Max[1];
        return Enumerable.Range(0, grid.LevelCount)
            .Where(l => grid.WalkableCount(l) > 0)
            .OrderBy(l => grid.LevelY(l) < min ? min - grid.LevelY(l) : grid.LevelY(l) > max ? grid.LevelY(l) - max : 0)
            .ThenBy(l => l == nearest ? 0 : 1)
            .ToList();
    }

    private static DoorPlan PlanOnLevel(RoomMap room, RoomDoor door, RoomDoorBinding binding, RoomZone zone, DoorInteraction interaction, WalkGrid grid, int level)
    {
        var goals = FindGoals(grid, level, zone, interaction);
        if (goals.Count == 0)
            return new DoorPlan(room, door, binding, zone, interaction, level, goals, new HashSet<Cell>(), [], "no walkable cell near the door zone");
        var avoid = FindWalkInCells(room, door, grid, level);

        var routes = new List<EntryRoute>();
        foreach (var entry in room.Entries.Where(e => e.IsUsable))
        {
            var pos = entry.Position;
            if (grid.NearestReachableLevel(pos.Y) != level)
                continue;
            var start = grid.NearestWalkable(level, new Vector2(pos.X, pos.Z), EntrySnapDistance);
            if (start is not Cell s)
                continue;
            var path = PathPlanner.FindPath(grid, level, s, goals, avoid);
            if (path is null)
                continue;
            var waypoints = PathPlanner.Smooth(grid, level, new Vector2(pos.X, pos.Z), path, avoid);
            routes.Add(new EntryRoute(entry, s, path, waypoints));
        }
        routes.Sort((a, b) => a.Length(grid).CompareTo(b.Length(grid)));
        float gap = goals.Min(c => zone.Bounds.DistanceXZ(grid.CenterOf(c)));
        return new DoorPlan(room, door, binding, zone, interaction, level, goals, avoid, routes, null, gap);
    }

    public static HashSet<Cell> FindWalkInCells(RoomMap room, RoomDoor except, WalkGrid grid, int level)
    {
        var result = new HashSet<Cell>();
        foreach (var door in room.Doors.Where(d => d.DoorId != except.DoorId))
        {
            foreach (var binding in door.Bindings.Where(b => InteractionOf(b) == DoorInteraction.WalkIn))
            {
                if (room.GetZone(binding.ZoneLayer, binding.Zone) is not { } zone)
                    continue;
                foreach (var cell in grid.WalkableCells(level))
                {
                    if (zone.Bounds.DistanceXZ(grid.CenterOf(cell)) <= grid.CellSize)
                        result.Add(cell);
                }
            }
        }
        return result;
    }

    public static HashSet<Cell> FindGoals(WalkGrid grid, int level, RoomZone zone, DoorInteraction interaction)
    {
        var candidates = grid.WalkableCells(level)
            .Select(c => (Cell: c, Gap: zone.Bounds.DistanceXZ(grid.CenterOf(c))))
            .ToList();
        if (candidates.Count == 0)
            return [];
        float nearest = candidates.Min(c => c.Gap);
        if (nearest > MaxApproachGap)
            return [];
        float limit = interaction == DoorInteraction.WalkIn
            ? nearest + grid.CellSize * 0.5f
            : Math.Max(PressReach, nearest + grid.CellSize * 0.75f);
        return [.. candidates.Where(c => c.Gap <= limit).Select(c => c.Cell)];
    }

    private static DoorPlan Failed(RoomMap room, RoomDoor door, RoomDoorBinding? binding, RoomZone? zone, string problem) =>
        new(room, door, binding, zone, binding is null ? DoorInteraction.Unsupported : InteractionOf(binding), -1, new HashSet<Cell>(), new HashSet<Cell>(), [], problem);
}
