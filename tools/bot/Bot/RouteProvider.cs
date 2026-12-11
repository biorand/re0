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
        var start = grid.NearestWalkable(goal.Level, request.From, DoorPlanner.EntrySnapDistance);
        if (start is Cell cell && PathPlanner.FindPath(grid, goal.Level, cell, goal.Goals, goal.Avoid) is { } path)
        {
            var waypoints = PathPlanner.Smooth(grid, goal.Level, request.From, path, goal.Avoid);
            return new PlannedRoute(waypoints, Length(request.From, waypoints), Length(request.From, path.Select(grid.CenterOf).ToList()));
        }

        // The goal is on another floor level: go by the cells two levels share (stairs, ramps).
        int level = request.FromY is float fromY ? grid.NearestLevel(fromY) : goal.Level;
        if (level < 0 || grid.NearestWalkable(level, request.From, DoorPlanner.EntrySnapDistance) is not Cell from)
            return null;
        var across = PathPlanner.FindPathAcrossLevels(grid, level, from, goal.Level, goal.Goals, goal.Avoid);
        if (across is null)
            return null;
        var points = PathPlanner.SmoothAcrossLevels(grid, request.From, across, goal.Avoid);
        return new PlannedRoute(points, Length(request.From, points), Length(request.From, across.Select(x => grid.CenterOf(x.Cell)).ToList()));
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
