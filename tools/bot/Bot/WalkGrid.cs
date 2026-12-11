using System.Numerics;

namespace IntelOrca.Biohazard.BioRand.RE0.Bot;

public readonly record struct Cell(int X, int Z);

public sealed class WalkGrid
{
    private readonly bool[][] _levels;
    private readonly float[] _levelY;
    private readonly float[] _levelMinY;
    private readonly float[] _levelMaxY;

    public WalkGrid(RoomFloor floor)
    {
        CellSize = floor.CellSize;
        Origin = new Vector2(floor.Origin[0], floor.Origin[1]);
        Width = floor.Width;
        Depth = floor.Depth;
        _levels = [.. floor.Levels.Select(l => Decode(l.Walkable, floor.Width * floor.Depth))];
        _levelY = [.. floor.Levels.Select(l => l.Y)];
        _levelMinY = [.. floor.Levels.Select(l => l.MinY)];
        _levelMaxY = [.. floor.Levels.Select(l => l.MaxY)];
    }

    public float CellSize { get; }
    public Vector2 Origin { get; }
    public int Width { get; }
    public int Depth { get; }
    public int LevelCount => _levels.Length;

    public float LevelY(int level) => _levelY[level];

    /// <summary>
    /// Whether the height ranges of two levels overlap or touch, so a ramp or stairs can join them.
    /// A balcony over a floor has a range of its own and does not join the floor below it.
    /// </summary>
    public bool LevelsJoin(int a, int b, float tolerance = 5) =>
        _levelMinY[a] <= _levelMaxY[b] + tolerance && _levelMinY[b] <= _levelMaxY[a] + tolerance;

    public bool InBounds(Cell c) => c.X >= 0 && c.Z >= 0 && c.X < Width && c.Z < Depth;

    public bool IsWalkable(int level, Cell c) =>
        level >= 0 && level < _levels.Length && InBounds(c) && _levels[level][c.Z * Width + c.X];

    public int WalkableCount(int level) => _levels[level].Count(b => b);

    public Cell CellOf(Vector2 xz) =>
        new((int)MathF.Floor((xz.X - Origin.X) / CellSize), (int)MathF.Floor((xz.Y - Origin.Y) / CellSize));

    public Vector2 CenterOf(Cell c) =>
        new(Origin.X + (c.X + 0.5f) * CellSize, Origin.Y + (c.Z + 0.5f) * CellSize);

    public int NearestLevel(float y)
    {
        if (_levels.Length == 0)
            return -1;
        var levels = Enumerable.Range(0, _levels.Length).ToList();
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
            if (!IsWalkable(level, c) || (i > 0 && i < steps && avoid is not null && avoid.Contains(c)))
                return false;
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
