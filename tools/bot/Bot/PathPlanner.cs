using System.Numerics;

namespace IntelOrca.Biohazard.BioRand.RE0.Bot;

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
                if (!Passable(next) || closed.Contains(next))
                    continue;
                if (dx != 0 && dz != 0 &&
                    (!Passable(new Cell(current.X + dx, current.Z)) ||
                     !Passable(new Cell(current.X, current.Z + dz))))
                {
                    continue;
                }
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
