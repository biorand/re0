using IntelOrca.Biohazard.Mt.Collision;
using MtRoomCollision = IntelOrca.Biohazard.Mt.Collision.RoomCollision;

namespace IntelOrca.Biohazard.BioRand.RE0.Rooms;

/// <summary>Two walkable cells of a level, (Ax, Az) and (Bx, Bz), that a walk may cross diagonally.</summary>
public readonly record struct DiagonalLink(int Ax, int Az, int Bx, int Bz);

/// <summary>
/// How the floor levels of a <see cref="WalkGrid"/> connect, from the floor heights the grid samples
/// at each cell.
/// </summary>
/// <remarks>
/// Stair triangles (<c>.sbc</c> layer 0x2) are floor candidates of every level whose height range they
/// span, so a stair cell is walkable on both levels it joins at the same sampled height; a ramp that
/// belongs to one level meets the next level's floor in a neighbouring cell at about the same height.
/// A table, counter or balcony is a level of its own whose cells are never within
/// <see cref="JoinStepHeight"/> of another level's cell, so nothing joins it.
/// </remarks>
public static class FloorLevelLinks
{
    /// <summary>
    /// The most two touching cells of different levels may differ in height and still join: the
    /// height tolerance that groups floor triangles into one level, and about the rise of one cell
    /// on the steepest floor triangle the grid samples (normal Y 0.7, 45 degrees).
    /// </summary>
    public const float JoinStepHeight = MtRoomCollision.DefaultLevelHeightTolerance;

    private static readonly (int Dx, int Dz)[] s_around =
    [
        (0, 0), (1, 0), (-1, 0), (0, 1), (0, -1), (1, 1), (1, -1), (-1, 1), (-1, -1),
    ];

    /// <summary>
    /// For each level, the diagonal links: two walkable cells of the level that touch only at a corner
    /// (both orthogonal cells between them are not walkable), within <see cref="JoinStepHeight"/> of each
    /// other, where the line between their centres keeps the player radius clear of every wall at their
    /// mean height. The grid samples clearance at cell centres only, so a corridor that turns at its
    /// narrowest width (sh1a's 75 unit jog) leaves two halves joined at a corner, which no 4-connected
    /// path and no corner-cutting diagonal crosses. A link lets a walk take that one diagonal; no cell is
    /// added, so nothing stands or snaps closer to a wall than the grid allows.
    /// </summary>
    public static List<DiagonalLink>[] FindDiagonalLinks(MtRoomCollision collision, WalkGrid grid)
    {
        var wallsByHeight = new Dictionary<int, IReadOnlyList<CollisionWallSegment>>();
        return FindDiagonalLinks(grid, y =>
        {
            var key = (int)MathF.Round(y / 5f);
            if (!wallsByHeight.TryGetValue(key, out var walls))
                wallsByHeight[key] = walls = collision.GetWallSegments(key * 5f, grid.WallMask);
            return walls;
        });
    }

    /// <inheritdoc cref="FindDiagonalLinks(MtRoomCollision, WalkGrid)"/>
    public static List<DiagonalLink>[] FindDiagonalLinks(WalkGrid grid, Func<float, IReadOnlyList<CollisionWallSegment>> wallsAt)
    {
        var result = new List<DiagonalLink>[grid.Levels.Count];
        for (var li = 0; li < grid.Levels.Count; li++)
        {
            var level = grid.Levels[li];
            var links = result[li] = [];
            for (var z = 0; z + 1 < grid.Depth; z++)
            {
                for (var x = 0; x + 1 < grid.Width; x++)
                {
                    // The two diagonals of the 2x2 block at (x, z), each from its lower z cell.
                    foreach (var (ax, az, bx, bz, ox1, oz1, ox2, oz2) in new[]
                    {
                        (x, z, x + 1, z + 1, x + 1, z, x, z + 1),
                        (x + 1, z, x, z + 1, x, z, x + 1, z + 1),
                    })
                    {
                        if (!level.TryGetHeight(ax, az, out var ha) || !level.TryGetHeight(bx, bz, out var hb)
                            || level.IsWalkable(ox1, oz1) || level.IsWalkable(ox2, oz2) || MathF.Abs(ha - hb) > JoinStepHeight)
                        {
                            continue;
                        }
                        var walls = wallsAt((ha + hb) / 2);
                        var a = grid.GetCellCenter(ax, az);
                        var b = grid.GetCellCenter(bx, bz);
                        var clear = true;
                        for (var i = 0; i <= 8 && clear; i++)
                        {
                            var t = i / 8f;
                            clear = WallDistance(walls, a.X + (b.X - a.X) * t, a.Z + (b.Z - a.Z) * t) >= grid.PlayerRadius;
                        }
                        if (clear)
                            links.Add(new DiagonalLink(ax, az, bx, bz));
                    }
                }
            }
        }
        return result;
    }

    /// <summary>
    /// For each level, the cells where it joins another level: a cell of the level from which the
    /// same cell or a neighbour of the other level is within <see cref="JoinStepHeight"/>.
    /// The result is indexed <c>[level][other level]</c>; a level does not join itself.
    /// </summary>
    public static bool[][][] ComputeJoins(WalkGrid grid)
    {
        var n = grid.Levels.Count;
        var cells = grid.Width * grid.Depth;
        var result = new bool[n][][];
        for (var a = 0; a < n; a++)
        {
            result[a] = new bool[n][];
            for (var b = 0; b < n; b++)
            {
                result[a][b] = new bool[cells];
                if (a == b)
                    continue;
                var la = grid.Levels[a];
                var lb = grid.Levels[b];
                for (var z = 0; z < grid.Depth; z++)
                {
                    for (var x = 0; x < grid.Width; x++)
                    {
                        if (!la.TryGetHeight(x, z, out var ha))
                            continue;
                        foreach (var (dx, dz) in s_around)
                        {
                            if (lb.TryGetHeight(x + dx, z + dz, out var hb) && MathF.Abs(ha - hb) <= JoinStepHeight)
                            {
                                result[a][b][z * grid.Width + x] = true;
                                break;
                            }
                        }
                    }
                }
            }
        }
        return result;
    }

    /// <summary>
    /// The cells a player can stand on, <c>[level][cell]</c>: those a walk reaches from the cells door
    /// entries stand on, moving to the eight neighbours on a level (a diagonal only past two walkable
    /// cells, or along a <see cref="FindDiagonalLinks(WalkGrid, Func{float, IReadOnlyList{CollisionWallSegment}})">diagonal link</see>,
    /// like the bot's planner) and between levels at join cells. Every cell counts when no entry stands
    /// on the grid.
    /// </summary>
    public static bool[][] ComputeReachable(WalkGrid grid, bool[][][] joins, IEnumerable<(int Level, int X, int Z)> entryCells,
        IReadOnlyList<IReadOnlyList<DiagonalLink>>? diagonals = null)
    {
        var n = grid.Levels.Count;
        var width = grid.Width;
        var linked = new HashSet<(int Level, int A, int B)>();
        for (var l = 0; l < (diagonals?.Count ?? 0); l++)
        {
            foreach (var link in diagonals![l])
            {
                int a = link.Az * width + link.Ax, b = link.Bz * width + link.Bx;
                linked.Add((l, a, b));
                linked.Add((l, b, a));
            }
        }
        var reachable = new bool[n][];
        for (var l = 0; l < n; l++)
            reachable[l] = new bool[width * grid.Depth];
        var queue = new Queue<(int Level, int X, int Z)>();
        void Visit(int level, int x, int z)
        {
            if (level < 0 || level >= n || !grid.Levels[level].IsWalkable(x, z) || reachable[level][z * width + x])
                return;
            reachable[level][z * width + x] = true;
            queue.Enqueue((level, x, z));
        }
        foreach (var (level, x, z) in entryCells)
            Visit(level, x, z);
        if (queue.Count == 0)
        {
            for (var l = 0; l < n; l++)
            {
                for (var z = 0; z < grid.Depth; z++)
                {
                    for (var x = 0; x < width; x++)
                        reachable[l][z * width + x] = grid.Levels[l].IsWalkable(x, z);
                }
            }
            return reachable;
        }
        while (queue.TryDequeue(out var c))
        {
            var walk = grid.Levels[c.Level];
            foreach (var (dx, dz) in s_around)
            {
                if (dx != 0 && dz != 0 && (!walk.IsWalkable(c.X + dx, c.Z) || !walk.IsWalkable(c.X, c.Z + dz))
                    && !linked.Contains((c.Level, c.Z * width + c.X, (c.Z + dz) * width + c.X + dx)))
                {
                    continue;
                }
                Visit(c.Level, c.X + dx, c.Z + dz);
            }
            for (var other = 0; other < n; other++)
            {
                if (other == c.Level || !joins[c.Level][other][c.Z * width + c.X])
                    continue;
                var to = grid.Levels[other];
                foreach (var (dx, dz) in s_around)
                {
                    int x = c.X + dx, z = c.Z + dz;
                    if (x < 0 || z < 0 || x >= width || z >= grid.Depth || !joins[other][c.Level][z * width + x])
                        continue;
                    // A diagonal step needs both corner cells walkable on one of the two levels, as on one level.
                    if (dx != 0 && dz != 0
                        && (!walk.IsWalkable(x, c.Z) && !to.IsWalkable(x, c.Z) || !walk.IsWalkable(c.X, z) && !to.IsWalkable(c.X, z)))
                    {
                        continue;
                    }
                    Visit(other, x, z);
                }
            }
        }
        return reachable;
    }

    /// <summary>The grid with only the <paramref name="reachable"/> cells walkable.</summary>
    public static WalkGrid OnlyReachable(WalkGrid grid, bool[][] reachable)
    {
        var cells = grid.Width * grid.Depth;
        var levels = new WalkGridLevel[grid.Levels.Count];
        for (var l = 0; l < levels.Length; l++)
        {
            var level = grid.Levels[l];
            var bitmap = new byte[(cells + 7) >> 3];
            var heights = new float[cells];
            var count = 0;
            for (var z = 0; z < grid.Depth; z++)
            {
                for (var x = 0; x < grid.Width; x++)
                {
                    var i = z * grid.Width + x;
                    heights[i] = float.NaN;
                    if (!reachable[l][i] || !level.TryGetHeight(x, z, out var h))
                        continue;
                    heights[i] = h;
                    bitmap[i >> 3] |= (byte)(1 << (i & 7));
                    count++;
                }
            }
            levels[l] = new WalkGridLevel(level.Level, level.Y, grid.Width, grid.Depth, count, bitmap, heights);
        }
        return new WalkGrid(grid.CellSize, grid.PlayerRadius, grid.WallMask, grid.OriginX, grid.OriginZ, grid.Width, grid.Depth, levels);
    }

    public static string ToBase64(bool[] cells)
    {
        var bytes = new byte[(cells.Length + 7) >> 3];
        for (var i = 0; i < cells.Length; i++)
        {
            if (cells[i])
                bytes[i >> 3] |= (byte)(1 << (i & 7));
        }
        return Convert.ToBase64String(bytes);
    }

    private static float WallDistance(IReadOnlyList<CollisionWallSegment> walls, float px, float pz)
    {
        var best = float.MaxValue;
        foreach (var s in walls)
        {
            var dx = s.Bx - s.Ax;
            var dz = s.Bz - s.Az;
            var lengthSq = dx * dx + dz * dz;
            var t = lengthSq > 0 ? Math.Clamp(((px - s.Ax) * dx + (pz - s.Az) * dz) / lengthSq, 0f, 1f) : 0f;
            var ex = s.Ax + dx * t - px;
            var ez = s.Az + dz * t - pz;
            best = MathF.Min(best, MathF.Sqrt(ex * ex + ez * ez));
        }
        return best;
    }
}
