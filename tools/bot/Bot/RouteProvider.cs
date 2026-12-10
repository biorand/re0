using System.Numerics;

namespace IntelOrca.Biohazard.BioRand.RE0.Bot;

public readonly record struct RouteKey(string Room, int Entry, string Goal);

public sealed record RouteRequest(RouteKey Key, RoomMap Scene, WalkGrid Grid, DoorPlan Plan, Vector2 From);

public sealed record PlannedRoute(IReadOnlyList<Vector2> Waypoints, float Length, float GridLength);

public interface IRouteProvider
{
    PlannedRoute? Plan(RouteRequest request);
}

public sealed class GridRouteProvider : IRouteProvider
{
    public static GridRouteProvider Instance { get; } = new();

    public PlannedRoute? Plan(RouteRequest request)
    {
        var grid = request.Grid;
        var plan = request.Plan;
        var start = grid.NearestWalkable(plan.Level, request.From, DoorPlanner.EntrySnapDistance);
        if (start is not Cell cell)
            return null;
        var path = PathPlanner.FindPath(grid, plan.Level, cell, plan.Goals, plan.Avoid);
        if (path is null)
            return null;
        var waypoints = PathPlanner.Smooth(grid, plan.Level, request.From, path, plan.Avoid);
        return new PlannedRoute(waypoints, Length(request.From, waypoints), Length(request.From, path.Select(grid.CenterOf).ToList()));
    }

    public static float Length(Vector2 from, IReadOnlyList<Vector2> points)
    {
        float length = 0;
        var at = from;
        foreach (var p in points)
        {
            length += Vector2.Distance(at, p);
            at = p;
        }
        return length;
    }
}
