using System.Numerics;

namespace IntelOrca.Biohazard.BioRand.RE0.Bot;

public readonly record struct LevelCell(int Level, Cell Cell);

public static class PathPlanner
{
    private static readonly (int Dx, int Dz, float Cost)[] s_moves =
    [
        (1, 0, 1), (-1, 0, 1), (0, 1, 1), (0, -1, 1),
        (1, 1, MathF.Sqrt(2)), (1, -1, MathF.Sqrt(2)), (-1, 1, MathF.Sqrt(2)), (-1, -1, MathF.Sqrt(2)),
    ];

    public static IReadOnlyList<Cell>? FindPath(WalkGrid grid, int level, Cell start, IReadOnlySet<Cell> goals, IReadOnlySet<Cell>? avoid = null)
    {
        bool Passable(Cell c) => grid.IsWalkable(level, c) && (avoid is null || !avoid.Contains(c) || goals.Contains(c));
        if (goals.Count == 0 || !grid.IsWalkable(level, start))
            return null;
        if (goals.Contains(start))
            return [start];

        var open = new PriorityQueue<Cell, float>();
        var cameFrom = new Dictionary<Cell, Cell>();
        var cost = new Dictionary<Cell, float> { [start] = 0 };
        open.Enqueue(start, Heuristic(start, goals));
        var closed = new HashSet<Cell>();
        while (open.TryDequeue(out var current, out _))
        {
            if (!closed.Add(current))
                continue;
            if (goals.Contains(current))
                return Reconstruct(cameFrom, current);
            foreach (var (dx, dz, step) in s_moves)
            {
                var next = new Cell(current.X + dx, current.Z + dz);
                if (closed.Contains(next) || !grid.CanStep(level, current, dx, dz, Passable))
                    continue;
                float g = cost[current] + step;
                if (cost.TryGetValue(next, out var known) && known <= g)
                    continue;
                cost[next] = g;
                cameFrom[next] = current;
                open.Enqueue(next, g + Heuristic(next, goals));
            }
        }
        return null;
    }

    /// <summary>
    /// A path that may change floor level where stairs or a ramp join two levels
    /// (<see cref="WalkGrid.LevelSteps"/>). It ends on a goal cell of <paramref name="goalLevel"/>.
    /// </summary>
    public static IReadOnlyList<LevelCell>? FindPathAcrossLevels(WalkGrid grid, int startLevel, Cell start, int goalLevel, IReadOnlySet<Cell> goals, IReadOnlySet<Cell>? avoid = null)
    {
        bool Passable(int level, Cell c) => grid.IsWalkable(level, c) && (avoid is null || !avoid.Contains(c) || level == goalLevel && goals.Contains(c));
        if (goals.Count == 0 || !grid.IsWalkable(startLevel, start))
            return null;
        var first = new LevelCell(startLevel, start);
        var open = new PriorityQueue<LevelCell, float>();
        var cameFrom = new Dictionary<LevelCell, LevelCell>();
        var cost = new Dictionary<LevelCell, float> { [first] = 0 };
        var closed = new HashSet<LevelCell>();
        open.Enqueue(first, Heuristic(start, goals));
        while (open.TryDequeue(out var current, out _))
        {
            if (!closed.Add(current))
                continue;
            if (current.Level == goalLevel && goals.Contains(current.Cell))
            {
                var path = new List<LevelCell> { current };
                while (cameFrom.TryGetValue(path[^1], out var prev))
                    path.Add(prev);
                path.Reverse();
                return path;
            }
            void Visit(LevelCell next, float step)
            {
                if (closed.Contains(next))
                    return;
                float g = cost[current] + step;
                if (cost.TryGetValue(next, out var known) && known <= g)
                    return;
                cost[next] = g;
                cameFrom[next] = current;
                open.Enqueue(next, g + Heuristic(next.Cell, goals));
            }
            int level = current.Level;
            var c = current.Cell;
            foreach (var (dx, dz, step) in s_moves)
            {
                if (grid.CanStep(level, c, dx, dz, x => Passable(level, x)))
                    Visit(new LevelCell(level, new Cell(c.X + dx, c.Z + dz)), step);
            }
            for (int other = 0; other < grid.LevelCount; other++)
            {
                foreach (var step in grid.LevelSteps(level, c, other))
                {
                    if (Passable(other, step))
                        Visit(new LevelCell(other, step), step == c ? 1 : step.X != c.X && step.Z != c.Z ? MathF.Sqrt(2) : 1);
                }
            }
        }
        return null;
    }

    /// <summary>
    /// Every cell a walk from <paramref name="starts"/> reaches, with the moves of
    /// <see cref="FindPathAcrossLevels"/>.
    /// </summary>
    public static HashSet<LevelCell> ReachableCells(WalkGrid grid, IEnumerable<LevelCell> starts)
    {
        var result = new HashSet<LevelCell>();
        var queue = new Queue<LevelCell>();
        foreach (var s in starts)
        {
            if (grid.IsWalkable(s.Level, s.Cell) && result.Add(s))
                queue.Enqueue(s);
        }
        while (queue.TryDequeue(out var current))
        {
            int level = current.Level;
            var c = current.Cell;
            foreach (var (dx, dz, _) in s_moves)
            {
                var next = new Cell(c.X + dx, c.Z + dz);
                if (grid.CanStep(level, c, dx, dz, x => grid.IsWalkable(level, x)) && result.Add(new LevelCell(level, next)))
                    queue.Enqueue(new LevelCell(level, next));
            }
            for (int other = 0; other < grid.LevelCount; other++)
            {
                foreach (var step in grid.LevelSteps(level, c, other))
                {
                    if (result.Add(new LevelCell(other, step)))
                        queue.Enqueue(new LevelCell(other, step));
                }
            }
        }
        return result;
    }

    /// <summary>
    /// Cells a walk from the room's door entries reaches: from the cell each entry stands on in the room
    /// data (<see cref="EntryStart"/>), the starts the room data's <c>reachable</c> flags come from.
    /// </summary>
    public static HashSet<LevelCell> ReachableFromEntries(RoomMap room, WalkGrid grid) =>
        ReachableCells(grid, room.Entries.Where(e => e.IsUsable).Select(e => EntryStart(grid, e)).OfType<LevelCell>());

    /// <summary>
    /// The cell a door entry stands on: the room data's <c>floorLevel</c> and <c>snappedCell</c>, or, for
    /// room data without them, the nearest walkable cell on the nearest reachable level.
    /// </summary>
    public static LevelCell? EntryStart(WalkGrid grid, RoomEntry entry)
    {
        if (entry.FloorLevel is int level && entry.SnappedCell is [int x, int z])
            return grid.IsWalkable(level, new Cell(x, z)) ? new LevelCell(level, new Cell(x, z)) : null;
        int nearest = grid.NearestReachableLevel(entry.Position.Y);
        return nearest >= 0 && grid.NearestWalkable(nearest, new Vector2(entry.Position.X, entry.Position.Z), DoorPlanner.EntrySnapDistance) is Cell c
            ? new LevelCell(nearest, c)
            : null;
    }

    /// <summary>Whether a player coming in by <paramref name="entry"/> can walk to the goal.</summary>
    public static bool CanReachFromEntry(WalkGrid grid, RoomEntry entry, NavGoal goal) =>
        EntryStart(grid, entry) is LevelCell start && FindRoute(grid, start, goal) is not null;

    /// <summary>Waypoints of a path across levels: each run on one level smoothed on that level.</summary>
    public static IReadOnlyList<Vector2> SmoothAcrossLevels(WalkGrid grid, Vector2 start, IReadOnlyList<LevelCell> path, IReadOnlySet<Cell>? avoid = null)
    {
        var result = new List<Vector2>();
        var anchor = start;
        int i = 0;
        while (i < path.Count)
        {
            int level = path[i].Level;
            int end = i;
            while (end + 1 < path.Count && path[end + 1].Level == level)
                end++;
            var run = path.Skip(i).Take(end - i + 1).Select(x => x.Cell).ToList();
            var points = Smooth(grid, level, anchor, run, avoid);
            foreach (var p in points)
            {
                if (result.Count == 0 || result[^1] != p)
                    result.Add(p);
            }
            if (points.Count > 0)
                anchor = points[^1];
            i = end + 1;
        }
        return result;
    }

    /// <summary>Whether a player standing at <paramref name="from"/> can walk to the goal.</summary>
    public static bool CanReach(WalkGrid grid, Vector3 from, NavGoal goal) =>
        FindRoute(grid, grid.NearestLevel(from.Y), new Vector2(from.X, from.Z), goal) is not null;

    /// <summary>
    /// The cells from a player at <paramref name="from"/> on <paramref name="level"/> to the goal: on that
    /// level when it is the goal's level and a path there exists, otherwise by stairs and ramps. A player on
    /// a balcony above goal cells is not snapped down onto them.
    /// </summary>
    public static IReadOnlyList<LevelCell>? FindRoute(WalkGrid grid, int level, Vector2 from, NavGoal goal) =>
        level >= 0 && grid.NearestWalkable(level, from, DoorPlanner.EntrySnapDistance) is Cell start
            ? FindRoute(grid, new LevelCell(level, start), goal)
            : null;

    /// <inheritdoc cref="FindRoute(WalkGrid, int, Vector2, NavGoal)"/>
    public static IReadOnlyList<LevelCell>? FindRoute(WalkGrid grid, LevelCell start, NavGoal goal)
    {
        if (start.Level == goal.Level && FindPath(grid, start.Level, start.Cell, goal.Goals, goal.Avoid) is { } path)
            return [.. path.Select(c => new LevelCell(start.Level, c))];
        return FindPathAcrossLevels(grid, start.Level, start.Cell, goal.Level, goal.Goals, goal.Avoid);
    }

    public static IReadOnlyList<Vector2> Smooth(WalkGrid grid, int level, Vector2 start, IReadOnlyList<Cell> path, IReadOnlySet<Cell>? avoid = null)
    {
        var points = path.Select(grid.CenterOf).ToList();
        var result = new List<Vector2>();
        var anchor = start;
        int i = 0;
        while (i < points.Count)
        {
            int furthest = i;
            for (int j = points.Count - 1; j > i; j--)
            {
                if (grid.HasLineOfSight(level, anchor, points[j], avoid))
                {
                    furthest = j;
                    break;
                }
            }
            result.Add(points[furthest]);
            anchor = points[furthest];
            i = furthest + 1;
        }
        return result;
    }

    private static float Heuristic(Cell c, IReadOnlySet<Cell> goals)
    {
        float best = float.MaxValue;
        foreach (var g in goals)
        {
            int dx = Math.Abs(g.X - c.X);
            int dz = Math.Abs(g.Z - c.Z);
            float octile = Math.Max(dx, dz) + (MathF.Sqrt(2) - 1) * Math.Min(dx, dz);
            if (octile < best)
                best = octile;
        }
        return best;
    }

    private static List<Cell> Reconstruct(Dictionary<Cell, Cell> cameFrom, Cell end)
    {
        var path = new List<Cell> { end };
        while (cameFrom.TryGetValue(path[^1], out var prev))
            path.Add(prev);
        path.Reverse();
        return path;
    }
}
