using System.Numerics;
using IntelOrca.Biohazard.Mt.Collision;

namespace IntelOrca.Biohazard.BioRand.RE0.Rooms;

public readonly record struct WalkGridSnapResult(
    bool HasWalkableFloor,
    bool DirectWalkable,
    int? FloorLevel,
    int[]? SnappedCell,
    float[]? SnappedPos,
    float? SnapDistance);

/// <summary>
/// Snaps world-space points (room entries, pickups, save zones) onto the nearest valid walkable cell
/// on the matching vertical floor level of a <see cref="WalkGrid"/>.
/// </summary>
public static class WalkGridSnap
{
    public const float EntryDirectVerticalTolerance = 60f;
    public const float EntryTier1VerticalTolerance = 75f;
    public const float EntryTier2VerticalTolerance = 160f;

    public const float PickupBelowTolerance = 35f;
    public const float PickupTier1AboveTolerance = 160f;
    public const float PickupTier2AboveTolerance = 350f;
    public const float PickupTier2BelowTolerance = 60f;

    public static WalkGridSnapResult SnapPoint(WalkGrid grid, Vector3 pos, bool preferFloorAtOrBelow)
    {
        var nonEmptyLevels = grid.Levels.Where(l => l.WalkableCellCount > 0).ToArray();
        if (nonEmptyLevels.Length == 0)
            return default;

        if (TryDirectHit(grid, nonEmptyLevels, pos, preferFloorAtOrBelow, out var direct))
            return direct;

        if (preferFloorAtOrBelow)
        {
            var tier1Levels = nonEmptyLevels
                .Where(l => l.Y <= pos.Y + PickupBelowTolerance && pos.Y - l.Y <= PickupTier1AboveTolerance)
                .ToArray();
            if (tier1Levels.Length > 0 && TryBestInBand(grid, tier1Levels, pos, _ => true, out var tier1))
                return tier1;

            var tier2Levels = nonEmptyLevels
                .Where(l => l.Y <= pos.Y + PickupTier2BelowTolerance && pos.Y - l.Y <= PickupTier2AboveTolerance)
                .ToArray();
            if (tier2Levels.Length > 0 && TryBestInBand(grid, tier2Levels, pos, _ => true, out var tier2))
                return tier2;
        }
        else
        {
            if (TryBestInBand(
                    grid,
                    nonEmptyLevels,
                    pos,
                    cellY => MathF.Abs(cellY - pos.Y) <= EntryTier1VerticalTolerance,
                    out var tier1))
                return tier1;

            if (TryBestInBand(
                    grid,
                    nonEmptyLevels,
                    pos,
                    cellY => MathF.Abs(cellY - pos.Y) <= EntryTier2VerticalTolerance,
                    out var tier2))
                return tier2;
        }

        // Fallback: pick the level closest in Y to pos.Y, then nearest walkable cell in XZ.
        var closestLevelDelta = nonEmptyLevels.Min(l => MathF.Abs(l.Y - pos.Y));
        var closestLevels = nonEmptyLevels
            .Where(l => MathF.Abs(MathF.Abs(l.Y - pos.Y) - closestLevelDelta) < 1e-3f)
            .ToArray();

        if (TryBestInBand(grid, closestLevels, pos, _ => true, out var fallback))
            return fallback;

        return default;
    }

    private static bool TryDirectHit(
        WalkGrid grid,
        WalkGridLevel[] levels,
        Vector3 pos,
        bool preferFloorAtOrBelow,
        out WalkGridSnapResult result)
    {
        result = default;
        if (!grid.TryWorldToCell(pos.X, pos.Z, out var cx, out var cz))
            return false;

        WalkGridLevel? bestLevel = null;
        var bestCellY = 0f;
        var bestDy = float.MaxValue;

        foreach (var level in levels)
        {
            if (!level.IsWalkable(cx, cz) || !level.TryGetHeight(cx, cz, out var cellY))
                continue;

            var matchesBand = preferFloorAtOrBelow
                ? cellY <= pos.Y + PickupBelowTolerance && pos.Y - cellY <= PickupTier1AboveTolerance
                : MathF.Abs(cellY - pos.Y) <= EntryDirectVerticalTolerance;
            if (!matchesBand)
                continue;

            var dy = MathF.Abs(cellY - pos.Y);
            if (bestLevel == null ||
                dy < bestDy - 1e-4f ||
                (MathF.Abs(dy - bestDy) <= 1e-4f && level.Level < bestLevel.Level))
            {
                bestLevel = level;
                bestCellY = cellY;
                bestDy = dy;
            }
        }

        if (bestLevel == null)
            return false;

        var center = grid.GetCellCenter(cx, cz, bestCellY);
        result = new WalkGridSnapResult(
            HasWalkableFloor: true,
            DirectWalkable: true,
            FloorLevel: bestLevel.Level,
            SnappedCell: [cx, cz],
            SnappedPos: [center.X, center.Y, center.Z],
            SnapDistance: 0f);
        return true;
    }

    private static bool TryBestInBand(
        WalkGrid grid,
        WalkGridLevel[] levels,
        Vector3 pos,
        Func<float, bool> verticalPredicate,
        out WalkGridSnapResult result)
    {
        result = default;
        var found = false;
        var bestLevel = 0;
        var bestX = 0;
        var bestZ = 0;
        var bestCenter = Vector3.Zero;
        var bestDist = float.MaxValue;
        var bestDy = float.MaxValue;

        foreach (var level in levels)
        {
            for (var z = 0; z < level.Depth; z++)
            {
                for (var x = 0; x < level.Width; x++)
                {
                    if (!level.TryGetHeight(x, z, out var cellY) || !verticalPredicate(cellY))
                        continue;

                    var center = grid.GetCellCenter(x, z, cellY);
                    var dx = center.X - pos.X;
                    var dz = center.Z - pos.Z;
                    var dist = MathF.Sqrt(dx * dx + dz * dz);
                    var dy = MathF.Abs(cellY - pos.Y);

                    if (!found ||
                        dist < bestDist - 1e-4f ||
                        (MathF.Abs(dist - bestDist) <= 1e-4f &&
                         (dy < bestDy - 1e-4f ||
                          (MathF.Abs(dy - bestDy) <= 1e-4f && level.Level < bestLevel))))
                    {
                        found = true;
                        bestLevel = level.Level;
                        bestX = x;
                        bestZ = z;
                        bestCenter = center;
                        bestDist = dist;
                        bestDy = dy;
                    }
                }
            }
        }

        if (!found)
            return false;

        result = new WalkGridSnapResult(
            HasWalkableFloor: true,
            DirectWalkable: false,
            FloorLevel: bestLevel,
            SnappedCell: [bestX, bestZ],
            SnappedPos: [bestCenter.X, bestCenter.Y, bestCenter.Z],
            SnapDistance: bestDist);
        return true;
    }
}
