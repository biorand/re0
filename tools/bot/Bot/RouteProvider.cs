using System.Numerics;

namespace IntelOrca.Biohazard.BioRand.RE0.Bot;

public readonly record struct RouteKey(string Room, int Entry, string Goal);

public sealed record RouteRequest(RouteKey Key, RoomMap Scene, WalkGrid Grid, NavGoal Goal, Vector2 From, float? FromY = null);

/// <summary>
/// Cells to walk to on one floor level, and cells to keep off on the way (other doors' walk-in zones).
/// </summary>
public sealed record NavGoal(int Level, IReadOnlySet<Cell> Goals, IReadOnlySet<Cell> Avoid, string Name);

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
        var goal = request.Goal;
        // The player plans from the level they stand on (the same rule as PathPlanner.CanReach).
        int level = request.FromY is float fromY ? grid.NearestLevel(fromY) : goal.Level;
        var route = PathPlanner.FindRoute(grid, level, request.From, goal);
        if (route is null)
            return null;
        var points = PathPlanner.SmoothAcrossLevels(grid, request.From, route, goal.Avoid);
        return new PlannedRoute(points, Length(request.From, points), Length(request.From, route.Select(x => grid.CenterOf(x.Cell)).ToList()));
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
