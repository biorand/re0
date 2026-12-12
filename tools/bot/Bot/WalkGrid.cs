using System.Numerics;

namespace IntelOrca.Biohazard.BioRand.RE0.Bot;

public readonly record struct Cell(int X, int Z);

public sealed class WalkGrid
{
    private readonly bool[][] _levels;
    private readonly float[] _levelY;
    private readonly float[] _levelMinY;
    private readonly float[] _levelMaxY;
    private readonly bool[] _reachable;

    /// <summary>
    /// <c>_joins[a][b]</c>: cells of level a next to a cell of level b at the same height; null when
    /// the room data has no joins (no level joins another).
    /// </summary>
    private readonly bool[]?[][]? _joins;

    /// <summary>Diagonal links per level, both ways: (level, from cell index, to cell index).</summary>
    private readonly HashSet<(int Level, int From, int To)> _links = [];
    private readonly List<(Vector2 A, Vector2 B)>[] _linkSegments;

    public WalkGrid(RoomFloor floor)
    {
        CellSize = floor.CellSize;
        Origin = new Vector2(floor.Origin[0], floor.Origin[1]);
        Width = floor.Width;
        Depth = floor.Depth;
        int cells = floor.Width * floor.Depth;
        _levels = [.. floor.Levels.Select(l => Decode(l.Walkable, cells))];
        _levelY = [.. floor.Levels.Select(l => l.Y)];
        _levelMinY = [.. floor.Levels.Select(l => l.MinY)];
        _levelMaxY = [.. floor.Levels.Select(l => l.MaxY)];
        _reachable = [.. floor.Levels.Select(l => l.Reachable)];
        if (floor.Levels.All(l => l.Joins is not null))
        {
            _joins = new bool[]?[floor.Levels.Count][];
            for (int a = 0; a < floor.Levels.Count; a++)
            {
                _joins[a] = new bool[]?[floor.Levels.Count];
                foreach (var join in floor.Levels[a].Joins!)
                {
                    if (join.Level >= 0 && join.Level < floor.Levels.Count && join.Level != a)
                        _joins[a][join.Level] = Decode(join.Cells, cells);
                }
            }
        }
        _linkSegments = new List<(Vector2, Vector2)>[floor.Levels.Count];
        for (int l = 0; l < floor.Levels.Count; l++)
        {
            _linkSegments[l] = [];
            foreach (var d in floor.Levels[l].Diagonals ?? [])
            {
                if (d is not [int ax, int az, int bx, int bz] || Math.Abs(ax - bx) != 1 || Math.Abs(az - bz) != 1)
                    continue;
                var a = new Cell(ax, az);
                var b = new Cell(bx, bz);
                if (!InBounds(a) || !InBounds(b))
                    continue;
                _links.Add((l, az * Width + ax, bz * Width + bx));
                _links.Add((l, bz * Width + bx, az * Width + ax));
                _linkSegments[l].Add((CenterOf(a), CenterOf(b)));
            }
        }
    }

    public float CellSize { get; }
    public Vector2 Origin { get; }
    public int Width { get; }
    public int Depth { get; }
    public int LevelCount => _levels.Length;

    public float LevelY(int level) => _levelY[level];

    /// <summary>Whether a walk from a door entry reaches the level (room data <c>reachable</c>).</summary>
    public bool IsReachable(int level) => level >= 0 && level < _reachable.Length && _reachable[level];

    /// <summary>Whether the room data links the two corner-touching cells of the level (<c>diagonals</c>).</summary>
    public bool IsDiagonalLink(int level, Cell a, Cell b) =>
        InBounds(a) && InBounds(b) && _links.Contains((level, a.Z * Width + a.X, b.Z * Width + b.X));

    /// <summary>
    /// Whether a walk on <paramref name="level"/> may step from <paramref name="c"/> by
    /// (<paramref name="dx"/>, <paramref name="dz"/>): onto a <paramref name="passable"/> cell, and for a
    /// diagonal only past two passable cells or along a diagonal link.
    /// </summary>
    public bool CanStep(int level, Cell c, int dx, int dz, Func<Cell, bool> passable)
    {
        var next = new Cell(c.X + dx, c.Z + dz);
        if (!passable(next))
            return false;
        if (dx == 0 || dz == 0)
            return true;
        return passable(new Cell(c.X + dx, c.Z)) && passable(new Cell(c.X, c.Z + dz)) || IsDiagonalLink(level, c, next);
    }

    /// <summary>Whether <paramref name="p"/> lies within <paramref name="tolerance"/> of a diagonal link's centre line.</summary>
    public bool NearDiagonalLink(int level, Vector2 p, float tolerance)
    {
        if (level < 0 || level >= _linkSegments.Length)
            return false;
        foreach (var (a, b) in _linkSegments[level])
        {
            var ab = b - a;
            float t = Math.Clamp(Vector2.Dot(p - a, ab) / ab.LengthSquared(), 0, 1);
            if (Vector2.Distance(p, a + ab * t) <= tolerance)
                return true;
        }
        return false;
    }

    /// <summary>
    /// The cells of <paramref name="to"/> a player on <paramref name="from"/> at <paramref name="c"/>
    /// can step onto: the cell or a neighbour that is a join cell of <paramref name="to"/> back to
    /// <paramref name="from"/>, when <paramref name="c"/> is a join cell. Room data without joins
    /// joins no levels.
    /// </summary>
    public IEnumerable<Cell> LevelSteps(int from, Cell c, int to)
    {
        if (from == to || !IsWalkable(from, c) || _joins is null)
            yield break;
        if (_joins[from][to] is not { } outward || !outward[c.Z * Width + c.X] || _joins[to][from] is not { } back)
            yield break;
        for (int dz = -1; dz <= 1; dz++)
        {
            for (int dx = -1; dx <= 1; dx++)
            {
                var n = new Cell(c.X + dx, c.Z + dz);
                if (!IsWalkable(to, n) || !back[n.Z * Width + n.X])
                    continue;
                // A diagonal step needs both corner cells walkable on one of the two levels, as on one level.
                if (dx != 0 && dz != 0 && (!WalkableOnEither(new Cell(c.X + dx, c.Z)) || !WalkableOnEither(new Cell(c.X, c.Z + dz))))
                    continue;
                yield return n;
            }
        }

        bool WalkableOnEither(Cell corner) => IsWalkable(from, corner) || IsWalkable(to, corner);
    }

    public bool InBounds(Cell c) => c.X >= 0 && c.Z >= 0 && c.X < Width && c.Z < Depth;

    public bool IsWalkable(int level, Cell c) =>
        level >= 0 && level < _levels.Length && InBounds(c) && _levels[level][c.Z * Width + c.X];

    public int WalkableCount(int level) => _levels[level].Count(b => b);

    public Cell CellOf(Vector2 xz) =>
        new((int)MathF.Floor((xz.X - Origin.X) / CellSize), (int)MathF.Floor((xz.Y - Origin.Y) / CellSize));

    public Vector2 CenterOf(Cell c) =>
        new(Origin.X + (c.X + 0.5f) * CellSize, Origin.Y + (c.Z + 0.5f) * CellSize);

    /// <summary>
    /// The level a player observed at height <paramref name="y"/> stands on, among all levels: one a
    /// walk from the door entries does not reach (a level only a demo entry or an event uses) included.
    /// </summary>
    public int NearestLevel(float y) => NearestLevel(y, Enumerable.Range(0, _levels.Length).ToList());

    /// <summary>
    /// The level to stand on near height <paramref name="y"/> (an item, a zone): among the levels a
    /// walk from the door entries reaches, as a table top or a counter is not one.
    /// </summary>
    public int NearestReachableLevel(float y)
    {
        var levels = Enumerable.Range(0, _levels.Length).Where(IsReachable).ToList();
        return NearestLevel(y, levels.Count > 0 ? levels : [.. Enumerable.Range(0, _levels.Length)]);
    }

    private int NearestLevel(float y, List<int> levels)
    {
        if (levels.Count == 0)
            return -1;
        var containing = levels.Where(i => y >= _levelMinY[i] - 20 && y <= _levelMaxY[i] + 20).ToList();
        return (containing.Count > 0 ? containing : levels)
            .OrderBy(i => MathF.Abs(_levelY[i] - y))
            .ThenByDescending(WalkableCount)
            .First();
    }

    public Cell? NearestWalkable(int level, Vector2 p, float maxDistance)
    {
        var start = CellOf(p);
        if (IsWalkable(level, start))
            return start;
        Cell? best = null;
        float bestDistance = maxDistance;
        int radius = (int)MathF.Ceiling(maxDistance / CellSize) + 1;
        for (int dz = -radius; dz <= radius; dz++)
        {
            for (int dx = -radius; dx <= radius; dx++)
            {
                var c = new Cell(start.X + dx, start.Z + dz);
                if (!IsWalkable(level, c))
                    continue;
                float d = Vector2.Distance(CenterOf(c), p);
                if (d <= bestDistance)
                {
                    bestDistance = d;
                    best = c;
                }
            }
        }
        return best;
    }

    public IEnumerable<Cell> WalkableCells(int level)
    {
        for (int z = 0; z < Depth; z++)
        {
            for (int x = 0; x < Width; x++)
            {
                var c = new Cell(x, z);
                if (IsWalkable(level, c))
                    yield return c;
            }
        }
    }

    public bool HasLineOfSight(int level, Vector2 a, Vector2 b, IReadOnlySet<Cell>? avoid = null)
    {
        float length = Vector2.Distance(a, b);
        int steps = Math.Max(1, (int)MathF.Ceiling(length / (CellSize / 5)));
        for (int i = 0; i <= steps; i++)
        {
            var p = Vector2.Lerp(a, b, i / (float)steps);
            var c = CellOf(p);
            // A line through a diagonal link crosses the corner between two cells that are not walkable.
            if (!IsWalkable(level, c) && !NearDiagonalLink(level, p, CellSize / 5)
                || (i > 0 && i < steps && avoid is not null && avoid.Contains(c)))
            {
                return false;
            }
        }
        return true;
    }

    internal static bool[] Decode(string base64, int cellCount)
    {
        var bytes = string.IsNullOrEmpty(base64) ? [] : Convert.FromBase64String(base64);
        var result = new bool[cellCount];
        for (int i = 0; i < cellCount; i++)
        {
            int b = i >> 3;
            result[i] = b < bytes.Length && (bytes[b] & (1 << (i & 7))) != 0;
        }
        return result;
    }
}
