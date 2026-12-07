using System.Globalization;
using System.Numerics;
using System.Text;
using IntelOrca.Biohazard.Mt.Collision;

namespace IntelOrca.Biohazard.BioRand.RE0.Rooms;

/// <summary>
/// Deterministic standalone top-down SVG map renderer for <see cref="RoomDataDocument"/>.
/// </summary>
public static class RoomSvgRenderer
{
    private const float SvgWidth = 1260f;
    private const float HeaderHeight = 60f;
    private const float SidebarWidth = 320f;
    private const float AxisLeft = 48f;
    private const float AxisTop = 28f;
    private const float AxisRight = 16f;
    private const float AxisBottom = 32f;
    private const float PlotMaxWidth = SvgWidth - SidebarWidth - AxisLeft - AxisRight; // 876
    private const float PlotMaxHeight = 740f;
    private const float MinMapContentHeight = 560f;

    private static readonly string[] LevelFillPalette =
    [
        "#CBD5E1", // L0: Cool Slate
        "#BAE6FD", // L1: Sky Tint
        "#FEF08A", // L2: Soft Amber
        "#BBF7D0", // L3: Mint Tint
        "#E9D5FF", // L4: Soft Lavender
        "#FBCFE8", // L5: Soft Rose
        "#FED7AA", // L6: Soft Apricot
        "#99F6E4", // L7: Soft Teal
        "#C7D2FE", // L8: Periwinkle
        "#D9F99D", // L9: Soft Lime
    ];

    private static readonly string[] LevelStrokePalette =
    [
        "#64748B",
        "#0284C7",
        "#CA8A04",
        "#16A34A",
        "#9333EA",
        "#DB2777",
        "#EA580C",
        "#0D9488",
        "#4F46E5",
        "#65A30D",
    ];

    /// <summary>
    /// Renders a valid, deterministic, self-contained SVG 1.1 top-down map for <paramref name="room"/>.
    /// </summary>
    public static string Render(RoomDataDocument room)
    {
        ArgumentNullException.ThrowIfNull(room);

        var (worldMinX, worldMaxX, worldMinZ, worldMaxZ, excludedSummary) = ComputeViewportWorldBounds(room);
        var worldW = MathF.Max(1f, worldMaxX - worldMinX);
        var worldH = MathF.Max(1f, worldMaxZ - worldMinZ);
        var scale = MathF.Min(PlotMaxWidth / worldW, PlotMaxHeight / worldH);

        var scaledW = worldW * scale;
        var scaledH = worldH * scale;
        var mapContentHeight = MathF.Max(MinMapContentHeight, MathF.Ceiling(scaledH) + AxisTop + AxisBottom);
        var plotX0 = AxisLeft;
        var plotY0 = HeaderHeight + AxisTop;
        var plotBoxW = PlotMaxWidth;
        var plotBoxH = mapContentHeight - AxisTop - AxisBottom;

        var originScreenX = plotX0 + (plotBoxW - scaledW) * 0.5f;
        var originScreenY = plotY0 + (plotBoxH - scaledH) * 0.5f;

        float ToScreenX(float wx) => originScreenX + (wx - worldMinX) * scale;
        float ToScreenY(float wz) => originScreenY + (wz - worldMinZ) * scale;

        var orderedLevels = room.Floor.Levels
            .OrderBy(l => l.Y)
            .ThenBy(l => l.Level)
            .ToArray();

        var sidebarReqHeight = EstimateSidebarHeight(orderedLevels.Length, room.ItemBox?.Pos != null);
        var svgHeight = HeaderHeight + MathF.Max(mapContentHeight, sidebarReqHeight);

        var plotBounds = new RectF(plotX0, plotY0, plotBoxW, plotBoxH);
        var placer = new LabelPlacer(plotBounds);

        // Seed marker positions into the label placer so labels avoid obscuring nearby points.
        SeedMarkerObstacles(room, placer, ToScreenX, ToScreenY);

        var sb = new StringBuilder(16384);
        sb.Append("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
        sb.Append("<svg xmlns=\"http://www.w3.org/2000/svg\" version=\"1.1\" viewBox=\"0 0 ")
            .Append(Fmt(SvgWidth)).Append(' ').Append(Fmt(svgHeight))
            .Append("\" width=\"").Append(Fmt(SvgWidth)).Append("\" height=\"").Append(Fmt(svgHeight))
            .Append("\" font-family=\"ui-sans-serif, -apple-system, BlinkMacSystemFont, 'Segoe UI', Roboto, Helvetica, Arial, sans-serif\">\n");

        AppendTitleAndDefs(sb, room, originScreenX, originScreenY, room.Floor.CellSize, scale, plotBounds);

        // Outer canvas & plot pane background
        sb.Append("<rect x=\"0\" y=\"0\" width=\"").Append(Fmt(SvgWidth)).Append("\" height=\"").Append(Fmt(svgHeight))
            .Append("\" fill=\"#F8FAFC\"/>\n");
        sb.Append("<rect x=\"").Append(Fmt(plotX0)).Append("\" y=\"").Append(Fmt(plotY0))
            .Append("\" width=\"").Append(Fmt(plotBoxW)).Append("\" height=\"").Append(Fmt(plotBoxH))
            .Append("\" fill=\"#FFFFFF\" stroke=\"#CBD5E1\" stroke-width=\"1\"/>\n");

        // World grid ticks (rendered inside clip) + axis labels (rendered outside clip)
        var gridStep = ChooseGridStep(MathF.Max(worldW, worldH));
        var xTicks = CollectTicks(worldMinX, worldMaxX, gridStep);
        var zTicks = CollectTicks(worldMinZ, worldMaxZ, gridStep);

        sb.Append("<g id=\"map-content\" clip-path=\"url(#clip-map)\">\n");
        RenderGridLines(sb, xTicks, zTicks, plotBounds, ToScreenX, ToScreenY);
        RenderFloors(sb, room, orderedLevels, scale, ToScreenX, ToScreenY);
        RenderWallBounds(sb, room, ToScreenX, ToScreenY);
        RenderWalls(sb, orderedLevels, ToScreenX, ToScreenY);
        RenderAuxZones(sb, room, ToScreenX, ToScreenY);
        RenderCameraZones(sb, room, ToScreenX, ToScreenY);
        RenderEventZones(sb, room, ToScreenX, ToScreenY);
        RenderCameras(sb, room, orderedLevels, worldMinX, worldMaxX, worldMinZ, worldMaxZ, worldW, worldH, placer, ToScreenX, ToScreenY);
        RenderDoors(sb, room, placer, ToScreenX, ToScreenY);
        RenderPickups(sb, room, placer, ToScreenX, ToScreenY);
        RenderEnemies(sb, room, placer, ToScreenX, ToScreenY);
        RenderSave(sb, room, placer, ToScreenX, ToScreenY);
        RenderItemBox(sb, room, placer, ToScreenX, ToScreenY);
        RenderEntries(sb, room, placer, ToScreenX, ToScreenY);
        sb.Append("</g>\n");

        RenderAxes(sb, xTicks, zTicks, plotBounds, ToScreenX, ToScreenY);
        RenderHud(sb, room, orderedLevels, scale, svgHeight, excludedSummary);

        sb.Append("</svg>\n");
        return sb.ToString();
    }

    private static void AppendTitleAndDefs(
        StringBuilder sb,
        RoomDataDocument room,
        float originScreenX,
        float originScreenY,
        float cellSize,
        float scale,
        RectF plotBounds)
    {
        sb.Append("<title>").Append(EscapeXml($"{room.Id} — {room.Name}")).Append("</title>\n");
        sb.Append("<defs>\n");

        AppendArrowMarker(sb, "arrow-entry-usable", "#059669", 7f, 6f);
        AppendArrowMarker(sb, "arrow-entry-demo", "#D97706", 7f, 6f);
        AppendArrowMarker(sb, "arrow-camera", "#2563EB", 7f, 6f);

        sb.Append("  <pattern id=\"stair-hatch\" width=\"8\" height=\"8\" patternUnits=\"userSpaceOnUse\" patternTransform=\"rotate(45)\">\n");
        sb.Append("    <line x1=\"0\" y1=\"0\" x2=\"0\" y2=\"8\" stroke=\"#0369A1\" stroke-width=\"2\" stroke-opacity=\"0.38\"/>\n");
        sb.Append("  </pattern>\n");

        var cellPx = cellSize > 0f ? cellSize * scale : 0f;
        if (cellPx >= 4.5f)
        {
            var gx = ModPositive(originScreenX, cellPx);
            var gy = ModPositive(originScreenY, cellPx);
            sb.Append("  <pattern id=\"cell-grid\" x=\"").Append(Fmt(gx)).Append("\" y=\"").Append(Fmt(gy))
                .Append("\" width=\"").Append(Fmt(cellPx)).Append("\" height=\"").Append(Fmt(cellPx))
                .Append("\" patternUnits=\"userSpaceOnUse\">\n");
            sb.Append("    <path d=\"M ").Append(Fmt(cellPx)).Append(" 0 L 0 0 0 ").Append(Fmt(cellPx))
                .Append("\" fill=\"none\" stroke=\"#475569\" stroke-opacity=\"0.22\" stroke-width=\"0.6\"/>\n");
            sb.Append("  </pattern>\n");
        }

        sb.Append("  <clipPath id=\"clip-map\">\n");
        sb.Append("    <rect x=\"").Append(Fmt(plotBounds.X)).Append("\" y=\"").Append(Fmt(plotBounds.Y))
            .Append("\" width=\"").Append(Fmt(plotBounds.Width)).Append("\" height=\"").Append(Fmt(plotBounds.Height)).Append("\"/>\n");
        sb.Append("  </clipPath>\n");
        sb.Append("</defs>\n");
    }

    private static void AppendArrowMarker(StringBuilder sb, string id, string color, float width, float height)
    {
        sb.Append("  <marker id=\"").Append(id).Append("\" viewBox=\"0 0 10 10\" refX=\"8.5\" refY=\"5\" markerWidth=\"")
            .Append(Fmt(width)).Append("\" markerHeight=\"").Append(Fmt(height))
            .Append("\" orient=\"auto-start-reverse\" markerUnits=\"strokeWidth\">\n");
        sb.Append("    <path d=\"M 0 1.2 L 9 5 L 0 8.8 z\" fill=\"").Append(color).Append("\"/>\n");
        sb.Append("  </marker>\n");
    }

    private static (float MinX, float MaxX, float MinZ, float MaxZ, string? ExcludedSummary) ComputeViewportWorldBounds(RoomDataDocument room)
    {
        var minX = float.PositiveInfinity;
        var maxX = float.NegativeInfinity;
        var minZ = float.PositiveInfinity;
        var maxZ = float.NegativeInfinity;

        void ExpandPoint(float x, float z)
        {
            if (!float.IsFinite(x) || !float.IsFinite(z))
                return;
            if (x < minX) minX = x;
            if (x > maxX) maxX = x;
            if (z < minZ) minZ = z;
            if (z > maxZ) maxZ = z;
        }

        void ExpandBounds(RoomBoundsDto? b)
        {
            if (b == null || b.Min.Length < 3 || b.Max.Length < 3)
                return;
            ExpandPoint(b.Min[0], b.Min[2]);
            ExpandPoint(b.Max[0], b.Max[2]);
        }

        ExpandBounds(room.Bounds);
        foreach (var wall in room.Walls)
            ExpandBounds(wall.Bounds);

        if (room.Floor.Width > 0 && room.Floor.Depth > 0 && room.Floor.CellSize > 0 && room.Floor.Origin.Length >= 2)
        {
            ExpandPoint(room.Floor.Origin[0], room.Floor.Origin[1]);
            ExpandPoint(
                room.Floor.Origin[0] + room.Floor.Width * room.Floor.CellSize,
                room.Floor.Origin[1] + room.Floor.Depth * room.Floor.CellSize);
        }

        foreach (var z in room.Zones.Where(z => !z.Empty))
        {
            ExpandBounds(z.Bounds);
            if (z.Center is { Length: >= 3 }) ExpandPoint(z.Center[0], z.Center[2]);
        }
        foreach (var z in room.CameraZones.Where(z => !z.Empty))
        {
            ExpandBounds(z.Bounds);
            if (z.Center is { Length: >= 3 }) ExpandPoint(z.Center[0], z.Center[2]);
        }
        foreach (var z in room.FootstepZones.Where(z => !z.Empty))
        {
            ExpandBounds(z.Bounds);
            if (z.Center is { Length: >= 3 }) ExpandPoint(z.Center[0], z.Center[2]);
        }
        foreach (var z in room.NoDropZones.Where(z => !z.Empty))
        {
            ExpandBounds(z.Bounds);
            if (z.Center is { Length: >= 3 }) ExpandPoint(z.Center[0], z.Center[2]);
        }

        var unsetEntries = 0;
        foreach (var e in room.Entries)
        {
            if (e.Pos is { Length: >= 3 })
                ExpandPoint(e.Pos[0], e.Pos[2]);
            else if (e.PartnerPos is not { Length: >= 3 })
                unsetEntries++;

            if (e.PartnerPos is { Length: >= 3 })
                ExpandPoint(e.PartnerPos[0], e.PartnerPos[2]);
            if (e.SnappedPos is { Length: >= 3 })
                ExpandPoint(e.SnappedPos[0], e.SnappedPos[2]);
        }

        var placeholderPickups = 0;
        foreach (var p in room.Pickups)
        {
            if (p.Placeholder)
            {
                placeholderPickups++;
                continue;
            }
            if (p.Pos is { Length: >= 3 })
                ExpandPoint(p.Pos[0], p.Pos[2]);
            if (p.SnappedPos is { Length: >= 3 })
                ExpandPoint(p.SnappedPos[0], p.SnappedPos[2]);
        }

        foreach (var enemy in room.Enemies)
        {
            if (enemy.Pos is { Length: >= 3 })
                ExpandPoint(enemy.Pos[0], enemy.Pos[2]);
        }

        if (room.Save?.Pos is { Length: >= 3 })
            ExpandPoint(room.Save.Pos[0], room.Save.Pos[2]);
        if (room.ItemBox?.Pos is { Length: >= 3 })
            ExpandPoint(room.ItemBox.Pos[0], room.ItemBox.Pos[2]);

        var dummyCameras = 0;
        foreach (var cam in room.Cameras)
        {
            if (RoomCoordinateMath.IsDummyCamera(cam))
            {
                dummyCameras++;
                continue;
            }
            if (cam.Pos is { Length: >= 3 })
                ExpandPoint(cam.Pos[0], cam.Pos[2]);
            if (cam.Target is { Length: >= 3 })
                ExpandPoint(cam.Target[0], cam.Target[2]);
        }

        if (!float.IsFinite(minX) || !float.IsFinite(maxX) || !float.IsFinite(minZ) || !float.IsFinite(maxZ))
        {
            minX = -100f;
            maxX = 100f;
            minZ = -100f;
            maxZ = 100f;
        }

        var rawSpanX = MathF.Max(50f, maxX - minX);
        var rawSpanZ = MathF.Max(50f, maxZ - minZ);
        var pad = MathF.Max(45f, 0.07f * MathF.Max(rawSpanX, rawSpanZ));

        var excludedParts = new List<string>(3);
        if (dummyCameras > 0)
            excludedParts.Add($"{dummyCameras} dummy cam{(dummyCameras == 1 ? "" : "s")}");
        if (placeholderPickups > 0)
            excludedParts.Add($"{placeholderPickups} placeholder pickup{(placeholderPickups == 1 ? "" : "s")}");
        if (unsetEntries > 0)
            excludedParts.Add($"{unsetEntries} unset entr{(unsetEntries == 1 ? "y" : "ies")}");

        var summary = excludedParts.Count > 0 ? $"excl. {string.Join(", ", excludedParts)}" : null;
        return (minX - pad, maxX + pad, minZ - pad, maxZ + pad, summary);
    }

    private static void SeedMarkerObstacles(
        RoomDataDocument room,
        LabelPlacer placer,
        Func<float, float> toX,
        Func<float, float> toY)
    {
        foreach (var e in room.Entries)
        {
            var pt = e.Pos ?? e.PartnerPos;
            if (pt is { Length: >= 3 })
                placer.AddObstacle(toX(pt[0]) - 8f, toY(pt[2]) - 8f, 16f, 16f);
        }
        foreach (var p in room.Pickups.Where(p => !p.Placeholder && p.Pos is { Length: >= 3 }))
            placer.AddObstacle(toX(p.Pos[0]) - 6f, toY(p.Pos[2]) - 6f, 12f, 12f);
        foreach (var en in room.Enemies.Where(en => en.Pos is { Length: >= 3 }))
            placer.AddObstacle(toX(en.Pos[0]) - 6f, toY(en.Pos[2]) - 6f, 12f, 12f);
        foreach (var c in room.Cameras.Where(c => !RoomCoordinateMath.IsDummyCamera(c) && c.Pos is { Length: >= 3 }))
            placer.AddObstacle(toX(c.Pos[0]) - 6f, toY(c.Pos[2]) - 6f, 12f, 12f);
        if (room.Save?.Pos is { Length: >= 3 })
            placer.AddObstacle(toX(room.Save.Pos[0]) - 9f, toY(room.Save.Pos[2]) - 9f, 18f, 18f);
        if (room.ItemBox?.Pos is { Length: >= 3 })
            placer.AddObstacle(toX(room.ItemBox.Pos[0]) - 8f, toY(room.ItemBox.Pos[2]) - 8f, 16f, 16f);
    }

    private static void RenderGridLines(
        StringBuilder sb,
        List<float> xTicks,
        List<float> zTicks,
        RectF plotBounds,
        Func<float, float> toX,
        Func<float, float> toY)
    {
        sb.Append("  <g id=\"layer-grid\" stroke=\"#E2E8F0\" stroke-width=\"1\">\n");
        foreach (var wx in xTicks)
        {
            var sx = toX(wx);
            if (sx < plotBounds.X || sx > plotBounds.Right)
                continue;
            var isAxis = MathF.Abs(wx) < 0.01f;
            sb.Append("    <line x1=\"").Append(Fmt(sx)).Append("\" y1=\"").Append(Fmt(plotBounds.Y))
                .Append("\" x2=\"").Append(Fmt(sx)).Append("\" y2=\"").Append(Fmt(plotBounds.Bottom)).Append('"');
            if (isAxis)
                sb.Append(" stroke=\"#CBD5E1\" stroke-width=\"1.4\"");
            sb.Append("/>\n");
        }
        foreach (var wz in zTicks)
        {
            var sy = toY(wz);
            if (sy < plotBounds.Y || sy > plotBounds.Bottom)
                continue;
            var isAxis = MathF.Abs(wz) < 0.01f;
            sb.Append("    <line x1=\"").Append(Fmt(plotBounds.X)).Append("\" y1=\"").Append(Fmt(sy))
                .Append("\" x2=\"").Append(Fmt(plotBounds.Right)).Append("\" y2=\"").Append(Fmt(sy)).Append('"');
            if (isAxis)
                sb.Append(" stroke=\"#CBD5E1\" stroke-width=\"1.4\"");
            sb.Append("/>\n");
        }
        sb.Append("  </g>\n");
    }

    private static void RenderAxes(
        StringBuilder sb,
        List<float> xTicks,
        List<float> zTicks,
        RectF plotBounds,
        Func<float, float> toX,
        Func<float, float> toY)
    {
        sb.Append("<g id=\"layer-axes\" font-size=\"10\" fill=\"#475569\">\n");
        foreach (var wx in xTicks)
        {
            var sx = toX(wx);
            if (sx < plotBounds.X + 8f || sx > plotBounds.Right - 8f)
                continue;
            sb.Append("  <line x1=\"").Append(Fmt(sx)).Append("\" y1=\"").Append(Fmt(plotBounds.Y - 4f))
                .Append("\" x2=\"").Append(Fmt(sx)).Append("\" y2=\"").Append(Fmt(plotBounds.Y)).Append("\" stroke=\"#94A3B8\"/>\n");
            sb.Append("  <text x=\"").Append(Fmt(sx)).Append("\" y=\"").Append(Fmt(plotBounds.Y - 8f))
                .Append("\" text-anchor=\"middle\">").Append(Fmt(wx)).Append("</text>\n");
        }
        foreach (var wz in zTicks)
        {
            var sy = toY(wz);
            if (sy < plotBounds.Y + 6f || sy > plotBounds.Bottom - 6f)
                continue;
            sb.Append("  <line x1=\"").Append(Fmt(plotBounds.X - 4f)).Append("\" y1=\"").Append(Fmt(sy))
                .Append("\" x2=\"").Append(Fmt(plotBounds.X)).Append("\" y2=\"").Append(Fmt(sy)).Append("\" stroke=\"#94A3B8\"/>\n");
            sb.Append("  <text x=\"").Append(Fmt(plotBounds.X - 7f)).Append("\" y=\"").Append(Fmt(sy + 3.5f))
                .Append("\" text-anchor=\"end\">").Append(Fmt(wz)).Append("</text>\n");
        }

        sb.Append("  <text x=\"").Append(Fmt(plotBounds.X + plotBounds.Width * 0.5f)).Append("\" y=\"")
            .Append(Fmt(plotBounds.Bottom + 18f))
            .Append("\" text-anchor=\"middle\" font-size=\"11\" font-weight=\"600\" fill=\"#334155\">World +X (room-local units) →</text>\n");
        var zLabelX = 14f;
        var zLabelY = plotBounds.Y + plotBounds.Height * 0.5f;
        sb.Append("  <text x=\"").Append(Fmt(zLabelX)).Append("\" y=\"").Append(Fmt(zLabelY))
            .Append("\" text-anchor=\"middle\" font-size=\"11\" font-weight=\"600\" fill=\"#334155\" transform=\"rotate(-90 ")
            .Append(Fmt(zLabelX)).Append(' ').Append(Fmt(zLabelY)).Append(")\">← World +Z (down on map)</text>\n");
        sb.Append("</g>\n");
    }

    private static void RenderFloors(
        StringBuilder sb,
        RoomDataDocument room,
        RoomFloorLevel[] orderedLevels,
        float scale,
        Func<float, float> toX,
        Func<float, float> toY)
    {
        sb.Append("  <g id=\"layer-floors\">\n");
        var cellSize = room.Floor.CellSize;
        var width = room.Floor.Width;
        var depth = room.Floor.Depth;
        var originX = room.Floor.Origin.Length >= 1 ? room.Floor.Origin[0] : 0f;
        var originZ = room.Floor.Origin.Length >= 2 ? room.Floor.Origin[1] : 0f;
        var drawCellGrid = cellSize > 0f && cellSize * scale >= 4.5f;

        for (var i = 0; i < orderedLevels.Length; i++)
        {
            var level = orderedLevels[i];
            var fill = LevelFillPalette[i % LevelFillPalette.Length];
            var stroke = LevelStrokePalette[i % LevelStrokePalette.Length];
            var stairsAttr = level.HasStairs ? "true" : "false";

            sb.Append("    <g id=\"floor-level-").Append(level.Level).Append("\" data-level=\"").Append(level.Level)
                .Append("\" data-y=\"").Append(Fmt(level.Y)).Append("\" data-stairs=\"").Append(stairsAttr).Append("\">\n");
            sb.Append("      <title>").Append(EscapeXml(
                $"Floor Level {level.Level}: Y={Fmt(level.Y)} [{Fmt(level.MinY)}..{Fmt(level.MaxY)}], cells={level.WalkableCount}, stairs={stairsAttr}"))
                .Append("</title>\n");

            if (width > 0 && depth > 0 && cellSize > 0f && !string.IsNullOrEmpty(level.Walkable))
            {
                var bitmap = WalkGridLevel.DecodeBitmap(level.Walkable);
                var pathData = BuildRunLengthFloorPath(bitmap, width, depth, originX, originZ, cellSize, toX, toY);
                if (pathData.Length > 0)
                {
                    sb.Append("      <path d=\"").Append(pathData).Append("\" fill=\"").Append(fill)
                        .Append("\" fill-opacity=\"0.68\" stroke=\"none\"/>\n");
                    if (drawCellGrid)
                    {
                        sb.Append("      <path d=\"").Append(pathData)
                            .Append("\" fill=\"url(#cell-grid)\" stroke=\"none\"/>\n");
                    }
                    if (level.HasStairs)
                    {
                        sb.Append("      <path d=\"").Append(pathData)
                            .Append("\" fill=\"url(#stair-hatch)\" stroke=\"none\"/>\n");
                    }
                }
            }

            sb.Append("    </g>\n");
        }

        sb.Append("  </g>\n");
    }

    private static string BuildRunLengthFloorPath(
        byte[] bitmap,
        int width,
        int depth,
        float originX,
        float originZ,
        float cellSize,
        Func<float, float> toX,
        Func<float, float> toY)
    {
        var sb = new StringBuilder();
        for (var cz = 0; cz < depth; cz++)
        {
            var sy0 = toY(originZ + cz * cellSize);
            var sy1 = toY(originZ + (cz + 1) * cellSize);
            var rh = sy1 - sy0;

            var cx = 0;
            while (cx < width)
            {
                if (!WalkGridLevel.ReadBit(bitmap, width, cx, cz))
                {
                    cx++;
                    continue;
                }

                var start = cx;
                while (cx < width && WalkGridLevel.ReadBit(bitmap, width, cx, cz))
                    cx++;

                var sx0 = toX(originX + start * cellSize);
                var sx1 = toX(originX + cx * cellSize);
                var rw = sx1 - sx0;

                sb.Append('M').Append(Fmt(sx0)).Append(',').Append(Fmt(sy0))
                    .Append('h').Append(Fmt(rw))
                    .Append('v').Append(Fmt(rh))
                    .Append("h-").Append(Fmt(rw))
                    .Append('z');
            }
        }
        return sb.ToString();
    }

    private static void RenderWallBounds(
        StringBuilder sb,
        RoomDataDocument room,
        Func<float, float> toX,
        Func<float, float> toY)
    {
        sb.Append("  <g id=\"layer-wall-bounds\">\n");
        foreach (var wall in room.Walls)
        {
            if (wall.Mask == RoomCollision.PrimaryWallMask ||
                wall.Bounds.Min.Length < 3 ||
                wall.Bounds.Max.Length < 3)
            {
                continue;
            }

            var color = GetAuxWallColor(wall.Name);
            var x0 = toX(wall.Bounds.Min[0]);
            var x1 = toX(wall.Bounds.Max[0]);
            var y0 = toY(wall.Bounds.Min[2]);
            var y1 = toY(wall.Bounds.Max[2]);
            var w = MathF.Max(1f, x1 - x0);
            var h = MathF.Max(1f, y1 - y0);

            sb.Append("    <rect x=\"").Append(Fmt(x0)).Append("\" y=\"").Append(Fmt(y0))
                .Append("\" width=\"").Append(Fmt(w)).Append("\" height=\"").Append(Fmt(h))
                .Append("\" fill=\"none\" stroke=\"").Append(color)
                .Append("\" stroke-width=\"1.2\" stroke-dasharray=\"5,3\" stroke-opacity=\"0.85\">\n");
            sb.Append("      <title>").Append(EscapeXml(
                $"Wall group '{wall.Name}' (mask=0x{wall.Mask:x}, faces={wall.FaceCount}) [{Fmt(wall.Bounds.Min[0])}..{Fmt(wall.Bounds.Max[0])}, {Fmt(wall.Bounds.Min[2])}..{Fmt(wall.Bounds.Max[2])}]"))
                .Append("</title>\n");
            sb.Append("    </rect>\n");
        }
        sb.Append("  </g>\n");
    }

    private static void RenderWalls(
        StringBuilder sb,
        RoomFloorLevel[] orderedLevels,
        Func<float, float> toX,
        Func<float, float> toY)
    {
        sb.Append("  <g id=\"layer-walls\">\n");
        foreach (var level in orderedLevels)
        {
            sb.Append("    <g id=\"walls-level-").Append(level.Level).Append("\" data-level=\"").Append(level.Level).Append("\">\n");
            if (level.WallSegments.Count > 0)
            {
                var path = new StringBuilder(level.WallSegments.Count * 24);
                foreach (var seg in level.WallSegments)
                {
                    if (seg.Length < 4)
                        continue;
                    path.Append('M').Append(Fmt(toX(seg[0]))).Append(',').Append(Fmt(toY(seg[1])))
                        .Append('L').Append(Fmt(toX(seg[2]))).Append(',').Append(Fmt(toY(seg[3])));
                }
                if (path.Length > 0)
                {
                    sb.Append("      <path d=\"").Append(path)
                        .Append("\" fill=\"none\" stroke=\"#0F172A\" stroke-width=\"2.1\" stroke-linecap=\"round\">\n");
                    sb.Append("        <title>").Append(EscapeXml(
                        $"Primary wall segments level {level.Level} (Y={Fmt(level.Y)}, count={level.WallSegments.Count})"))
                        .Append("</title>\n");
                    sb.Append("      </path>\n");
                }
            }
            sb.Append("    </g>\n");
        }
        sb.Append("  </g>\n");
    }

    private static void RenderAuxZones(
        StringBuilder sb,
        RoomDataDocument room,
        Func<float, float> toX,
        Func<float, float> toY)
    {
        sb.Append("  <g id=\"layer-zones-aux\">\n");
        RenderSimpleZoneSet(sb, room.FootstepZones, "d", "footstep", "#64748B", "0.06", "2,3", toX, toY);
        RenderSimpleZoneSet(sb, room.NoDropZones, "f", "noDrop", "#E11D48", "0.09", "3,2", toX, toY);
        sb.Append("  </g>\n");
    }

    private static void RenderSimpleZoneSet(
        StringBuilder sb,
        IReadOnlyList<RoomSimpleZoneData> zones,
        string prefix,
        string kindName,
        string color,
        string fillOpacity,
        string dashArray,
        Func<float, float> toX,
        Func<float, float> toY)
    {
        foreach (var z in zones)
        {
            if (z.Empty || z.Bounds == null || z.Bounds.Min.Length < 3 || z.Bounds.Max.Length < 3)
                continue;

            var x0 = toX(z.Bounds.Min[0]);
            var x1 = toX(z.Bounds.Max[0]);
            var y0 = toY(z.Bounds.Min[2]);
            var y1 = toY(z.Bounds.Max[2]);
            var w = MathF.Max(2f, x1 - x0);
            var h = MathF.Max(2f, y1 - y0);

            sb.Append("    <g data-zone=\"").Append(prefix).Append(z.Index).Append("\">\n");
            sb.Append("      <title>").Append(EscapeXml(
                $"{kindName} zone {prefix}{z.Index}: [{Fmt(z.Bounds.Min[0])}..{Fmt(z.Bounds.Max[0])}, {Fmt(z.Bounds.Min[2])}..{Fmt(z.Bounds.Max[2])}]"))
                .Append("</title>\n");
            sb.Append("      <rect x=\"").Append(Fmt(x0)).Append("\" y=\"").Append(Fmt(y0))
                .Append("\" width=\"").Append(Fmt(w)).Append("\" height=\"").Append(Fmt(h))
                .Append("\" fill=\"").Append(color).Append("\" fill-opacity=\"").Append(fillOpacity)
                .Append("\" stroke=\"").Append(color).Append("\" stroke-width=\"1.1\" stroke-dasharray=\"")
                .Append(dashArray).Append("\"/>\n");
            if (w >= 20f && h >= 14f)
            {
                sb.Append("      <text x=\"").Append(Fmt(x0 + 3f)).Append("\" y=\"").Append(Fmt(y0 + 10f))
                    .Append("\" font-size=\"9\" font-weight=\"600\" fill=\"").Append(color).Append("\">")
                    .Append(prefix).Append(z.Index).Append("</text>\n");
            }
            sb.Append("    </g>\n");
        }
    }

    private static void RenderCameraZones(
        StringBuilder sb,
        RoomDataDocument room,
        Func<float, float> toX,
        Func<float, float> toY)
    {
        sb.Append("  <g id=\"layer-zones-camera\">\n");
        foreach (var z in room.CameraZones)
        {
            if (z.Empty || z.Bounds == null || z.Bounds.Min.Length < 3 || z.Bounds.Max.Length < 3)
                continue;

            var x0 = toX(z.Bounds.Min[0]);
            var x1 = toX(z.Bounds.Max[0]);
            var y0 = toY(z.Bounds.Min[2]);
            var y1 = toY(z.Bounds.Max[2]);
            var w = MathF.Max(2f, x1 - x0);
            var h = MathF.Max(2f, y1 - y0);

            sb.Append("    <g data-zone=\"c").Append(z.Index).Append("\">\n");
            sb.Append("      <title>").Append(EscapeXml(FormatZoneTooltip("c", z))).Append("</title>\n");
            sb.Append("      <rect x=\"").Append(Fmt(x0)).Append("\" y=\"").Append(Fmt(y0))
                .Append("\" width=\"").Append(Fmt(w)).Append("\" height=\"").Append(Fmt(h))
                .Append("\" fill=\"#3B82F6\" fill-opacity=\"0.04\" stroke=\"#3B82F6\" stroke-width=\"1\" stroke-dasharray=\"5,3\" stroke-opacity=\"0.75\"/>\n");
            if (w >= 22f && h >= 14f)
            {
                sb.Append("      <text x=\"").Append(Fmt(x1 - 3f)).Append("\" y=\"").Append(Fmt(y0 + 10f))
                    .Append("\" text-anchor=\"end\" font-size=\"9\" font-weight=\"600\" fill=\"#2563EB\" fill-opacity=\"0.85\">c")
                    .Append(z.Index).Append("</text>\n");
            }
            sb.Append("    </g>\n");
        }
        sb.Append("  </g>\n");
    }

    private static void RenderEventZones(
        StringBuilder sb,
        RoomDataDocument room,
        Func<float, float> toX,
        Func<float, float> toY)
    {
        sb.Append("  <g id=\"layer-zones-event\">\n");
        foreach (var z in room.Zones)
        {
            if (z.Empty || z.Bounds == null || z.Bounds.Min.Length < 3 || z.Bounds.Max.Length < 3)
                continue;

            var activeTriggers = z.Triggers.Where(t => !t.Disabled).ToArray();
            var isDoor = activeTriggers.Any(t => string.Equals(t.Kind, "door", StringComparison.Ordinal));
            var isSave = activeTriggers.Any(t => string.Equals(t.Kind, "save", StringComparison.Ordinal));
            var isItemOrPuzzle = activeTriggers.Any(t =>
                string.Equals(t.Kind, "item", StringComparison.Ordinal) ||
                string.Equals(t.Kind, "puzzle", StringComparison.Ordinal));

            var (color, dashed) = isDoor
                ? ("#059669", false)
                : isSave
                    ? ("#D97706", false)
                    : isItemOrPuzzle
                        ? ("#7C3AED", false)
                        : ("#4F46E5", true);

            var x0 = toX(z.Bounds.Min[0]);
            var x1 = toX(z.Bounds.Max[0]);
            var y0 = toY(z.Bounds.Min[2]);
            var y1 = toY(z.Bounds.Max[2]);
            var w = MathF.Max(2f, x1 - x0);
            var h = MathF.Max(2f, y1 - y0);

            sb.Append("    <g data-zone=\"b").Append(z.Index).Append("\">\n");
            sb.Append("      <title>").Append(EscapeXml(FormatZoneTooltip("b", z))).Append("</title>\n");
            sb.Append("      <rect x=\"").Append(Fmt(x0)).Append("\" y=\"").Append(Fmt(y0))
                .Append("\" width=\"").Append(Fmt(w)).Append("\" height=\"").Append(Fmt(h))
                .Append("\" fill=\"").Append(color).Append("\" fill-opacity=\"0.10\" stroke=\"")
                .Append(color).Append("\" stroke-width=\"1.3\"");
            if (dashed)
                sb.Append(" stroke-dasharray=\"4,2\"");
            sb.Append("/>\n");
            if (w >= 18f && h >= 13f)
            {
                sb.Append("      <text x=\"").Append(Fmt(x0 + 3f)).Append("\" y=\"").Append(Fmt(y0 + 10f))
                    .Append("\" font-size=\"9\" font-weight=\"600\" fill=\"").Append(color).Append("\">b")
                    .Append(z.Index).Append("</text>\n");
            }
            sb.Append("    </g>\n");
        }
        sb.Append("  </g>\n");
    }

    private static void RenderCameras(
        StringBuilder sb,
        RoomDataDocument room,
        RoomFloorLevel[] orderedLevels,
        float worldMinX,
        float worldMaxX,
        float worldMinZ,
        float worldMaxZ,
        float worldW,
        float worldH,
        LabelPlacer placer,
        Func<float, float> toX,
        Func<float, float> toY)
    {
        sb.Append("  <g id=\"layer-cameras\">\n");
        var distinctFloors = room.Cameras
            .Where(c => !RoomCoordinateMath.IsDummyCamera(c))
            .Select(c => c.FloorLabel)
            .Distinct(StringComparer.Ordinal)
            .Count();
        var showFloorSuffix = distinctFloors > 1;
        var maxRayLength = MathF.Min(260f, MathF.Max(worldW, worldH) * 0.30f);

        foreach (var cam in room.Cameras)
        {
            if (cam.Pos is not { Length: >= 3 } || RoomCoordinateMath.IsDummyCamera(cam))
                continue;

            var px = cam.Pos[0];
            var py = cam.Pos[1];
            var pz = cam.Pos[2];
            var ex = toX(px);
            var ey = toY(pz);

            var refFloorY = ResolveReferenceFloorY(orderedLevels, py);
            var hasTarget = RoomCoordinateMath.TryComputeCameraTargetXZ(
                cam,
                refFloorY,
                maxRayLength,
                out var txWorld,
                out var tzWorld,
                out var isExplicitTarget);

            RoomCoordinateMath.ComputeCameraForward(cam, out var fwd, out _, out _);

            var labelText = $"C{cam.Index}";
            if (showFloorSuffix && !string.IsNullOrEmpty(cam.FloorLabel))
                labelText += $" {cam.FloorLabel}";
            if (cam.Scrolling)
                labelText += "*";

            var title = $"Camera {cam.Index} ({cam.FloorLabel}): pos=[{Fmt(px)}, {Fmt(py)}, {Fmt(pz)}], rotRad=[{Fmt(cam.Rot[0])}, {Fmt(cam.Rot[1])}, {Fmt(cam.Rot[2])}], dist={Fmt(cam.Dist)}, scrolling={cam.Scrolling}, fwd=[{Fmt(fwd.X)}, {Fmt(fwd.Y)}, {Fmt(fwd.Z)}] ({(isExplicitTarget ? "explicit" : "provisional")})";

            sb.Append("    <g data-camera=\"").Append(cam.Index).Append("\">\n");
            sb.Append("      <title>").Append(EscapeXml(title)).Append("</title>\n");

            if (hasTarget)
            {
                var tx = toX(txWorld);
                var ty = toY(tzWorld);
                sb.Append("      <line x1=\"").Append(Fmt(ex)).Append("\" y1=\"").Append(Fmt(ey))
                    .Append("\" x2=\"").Append(Fmt(tx)).Append("\" y2=\"").Append(Fmt(ty))
                    .Append("\" stroke=\"#2563EB\" stroke-width=\"1.4\" stroke-opacity=\"0.8\"");
                if (!isExplicitTarget)
                    sb.Append(" stroke-dasharray=\"4,3\"");
                sb.Append(" marker-end=\"url(#arrow-camera)\"/>\n");
                sb.Append("      <circle cx=\"").Append(Fmt(tx)).Append("\" cy=\"").Append(Fmt(ty))
                    .Append("\" r=\"2.2\" fill=\"#2563EB\" fill-opacity=\"0.65\"/>\n");
            }

            sb.Append("      <circle cx=\"").Append(Fmt(ex)).Append("\" cy=\"").Append(Fmt(ey))
                .Append("\" r=\"4.2\" fill=\"#2563EB\" stroke=\"#FFFFFF\" stroke-width=\"1.4\"/>\n");

            PlaceAndRenderLabel(sb, placer, ex, ey, labelText, "#1D4ED8", "10", "600");
            sb.Append("    </g>\n");
        }

        sb.Append("  </g>\n");
    }

    private static void RenderDoors(
        StringBuilder sb,
        RoomDataDocument room,
        LabelPlacer placer,
        Func<float, float> toX,
        Func<float, float> toY)
    {
        sb.Append("  <g id=\"layer-doors\">\n");
        var seenAnchors = new Dictionary<(int X, int Z), int>();
        foreach (var door in room.Doors)
        {
            var anchor = ResolveDoorAnchor(room, door);
            if (anchor == null)
                continue;

            var key = ((int)MathF.Round(anchor[0]), (int)MathF.Round(anchor[2]));
            seenAnchors.TryGetValue(key, out var dupCount);
            seenAnchors[key] = dupCount + 1;

            var dx = toX(anchor[0]);
            var dy = toY(anchor[2]) + dupCount * 11f;
            var suffix = "";
            if (door.Keys.Count > 0 || door.ItemsChecked.Count > 0)
                suffix += " [K]";
            if (string.Equals(door.Character, "rebecca", StringComparison.OrdinalIgnoreCase))
                suffix += " [R]";
            else if (string.Equals(door.Character, "billy", StringComparison.OrdinalIgnoreCase))
                suffix += " [B]";
            else if (string.Equals(door.Character, "conditional", StringComparison.OrdinalIgnoreCase))
                suffix += " [C]";

            var label = $"D{door.DoorId}→{door.Target}:{door.TargetEntry}{suffix}";
            var title = $"Door {door.DoorId} → {door.Target}:{door.TargetEntry} ({door.Opcode}), char={door.Character}, keys=[{string.Join(",", door.Keys)}], offsets=[{string.Join(",", door.Offsets)}]";

            sb.Append("    <g data-door=\"").Append(door.DoorId).Append("\">\n");
            sb.Append("      <title>").Append(EscapeXml(title)).Append("</title>\n");
            sb.Append("      <polygon points=\"")
                .Append(Fmt(dx)).Append(',').Append(Fmt(dy - 5.5f)).Append(' ')
                .Append(Fmt(dx + 5.5f)).Append(',').Append(Fmt(dy)).Append(' ')
                .Append(Fmt(dx)).Append(',').Append(Fmt(dy + 5.5f)).Append(' ')
                .Append(Fmt(dx - 5.5f)).Append(',').Append(Fmt(dy))
                .Append("\" fill=\"#10B981\" stroke=\"#064E3B\" stroke-width=\"1.4\"/>\n");
            PlaceAndRenderLabel(sb, placer, dx, dy, label, "#047857", "10", "700");
            sb.Append("    </g>\n");
        }
        sb.Append("  </g>\n");
    }

    private static void RenderPickups(
        StringBuilder sb,
        RoomDataDocument room,
        LabelPlacer placer,
        Func<float, float> toX,
        Func<float, float> toY)
    {
        sb.Append("  <g id=\"layer-pickups\">\n");
        var showItemNames = room.Pickups.Count <= 8;

        foreach (var p in room.Pickups)
        {
            if (p.Placeholder || p.Pos is not { Length: >= 3 })
                continue;

            var px = toX(p.Pos[0]);
            var py = toY(p.Pos[2]);
            var itemLabel = string.IsNullOrEmpty(p.ItemName) ? $"#{p.Item}" : Truncate(p.ItemName, 14);
            var label = showItemNames ? $"P{p.Id} {itemLabel}" : $"P{p.Id}";
            var title = $"Pickup P{p.Id}: {p.ItemName ?? p.Item.ToString(CultureInfo.InvariantCulture)} x{p.Amount}, pos=[{Fmt(p.Pos[0])}, {Fmt(p.Pos[1])}, {Fmt(p.Pos[2])}], onFloor={p.OnFloor}, snap={FmtNullable(p.SnapDistance)}, fixed={p.Fixed}, optional={p.Optional}";

            sb.Append("    <g data-pickup=\"").Append(p.Id).Append("\">\n");
            sb.Append("      <title>").Append(EscapeXml(title)).Append("</title>\n");

            if (p.SnappedPos is { Length: >= 3 } && (!p.OnFloor || (p.SnapDistance ?? 0f) > 0.5f))
            {
                var sx = toX(p.SnappedPos[0]);
                var sy = toY(p.SnappedPos[2]);
                sb.Append("      <line x1=\"").Append(Fmt(px)).Append("\" y1=\"").Append(Fmt(py))
                    .Append("\" x2=\"").Append(Fmt(sx)).Append("\" y2=\"").Append(Fmt(sy))
                    .Append("\" stroke=\"#EA580C\" stroke-width=\"1\" stroke-dasharray=\"2,2\" stroke-opacity=\"0.75\"/>\n");
                sb.Append("      <circle cx=\"").Append(Fmt(sx)).Append("\" cy=\"").Append(Fmt(sy))
                    .Append("\" r=\"2\" fill=\"#EA580C\" fill-opacity=\"0.7\"/>\n");
            }

            if (p.Approach is { Length: >= 3 })
            {
                var ax = toX(p.Approach[0]);
                var ay = toY(p.Approach[2]);
                sb.Append("      <line x1=\"").Append(Fmt(px)).Append("\" y1=\"").Append(Fmt(py))
                    .Append("\" x2=\"").Append(Fmt(ax)).Append("\" y2=\"").Append(Fmt(ay))
                    .Append("\" stroke=\"#C2410C\" stroke-width=\"1\" stroke-dasharray=\"3,2\"/>\n");
            }

            var stroke = p.Fixed ? "#7C2D12" : "#FFFFFF";
            sb.Append("      <polygon points=\"")
                .Append(Fmt(px)).Append(',').Append(Fmt(py - 5.5f)).Append(' ')
                .Append(Fmt(px + 5.5f)).Append(',').Append(Fmt(py)).Append(' ')
                .Append(Fmt(px)).Append(',').Append(Fmt(py + 5.5f)).Append(' ')
                .Append(Fmt(px - 5.5f)).Append(',').Append(Fmt(py))
                .Append("\" fill=\"#EA580C\" stroke=\"").Append(stroke).Append("\" stroke-width=\"1.4\"/>\n");

            PlaceAndRenderLabel(sb, placer, px, py, label, "#C2410C", "10", "600");
            sb.Append("    </g>\n");
        }

        // Script-granted pickups bound to a known zone (deduplicate shared trigger+zone)
        var seenScriptZones = new HashSet<(int Trigger, string? Layer, int? Zone)>();
        foreach (var sp in room.ScriptPickups)
        {
            if (!seenScriptZones.Add((sp.Trigger, sp.ZoneLayer, sp.Zone)))
                continue;

            var zone = FindZone(room, sp.ZoneLayer, sp.Zone);
            if (zone?.Center is not { Length: >= 3 })
                continue;

            var sx = toX(zone.Center[0]) + 7f;
            var sy = toY(zone.Center[2]) - 7f;
            var title = $"Script Pickup SP{sp.Trigger}: {sp.ItemName ?? sp.Item.ToString(CultureInfo.InvariantCulture)} x{sp.Count} ({sp.Opcode} @ {sp.Offset}), inMap={sp.InMap}";
            sb.Append("    <g data-script-pickup=\"").Append(sp.Trigger).Append("\">\n");
            sb.Append("      <title>").Append(EscapeXml(title)).Append("</title>\n");
            sb.Append("      <polygon points=\"")
                .Append(Fmt(sx)).Append(',').Append(Fmt(sy - 4.5f)).Append(' ')
                .Append(Fmt(sx + 4.5f)).Append(',').Append(Fmt(sy)).Append(' ')
                .Append(Fmt(sx)).Append(',').Append(Fmt(sy + 4.5f)).Append(' ')
                .Append(Fmt(sx - 4.5f)).Append(',').Append(Fmt(sy))
                .Append("\" fill=\"#9333EA\" stroke=\"#FFFFFF\" stroke-width=\"1.2\"/>\n");
            PlaceAndRenderLabel(sb, placer, sx, sy, $"SP{sp.Trigger}", "#7E22CE", "9", "600");
            sb.Append("    </g>\n");
        }

        sb.Append("  </g>\n");
    }

    private static void RenderEnemies(
        StringBuilder sb,
        RoomDataDocument room,
        LabelPlacer placer,
        Func<float, float> toX,
        Func<float, float> toY)
    {
        sb.Append("  <g id=\"layer-enemies\">\n");
        var showType = room.Enemies.Count <= 6;

        foreach (var enemy in room.Enemies)
        {
            if (enemy.Pos is not { Length: >= 3 })
                continue;

            var ex = toX(enemy.Pos[0]);
            var ey = toY(enemy.Pos[2]);
            var label = showType && !string.IsNullOrEmpty(enemy.TypeName)
                ? $"M{enemy.Id} {Truncate(enemy.TypeName, 12)}"
                : $"M{enemy.Id}";
            var title = $"Enemy M{enemy.Id}: {enemy.TypeName} (0x{enemy.Type:x2}), pos=[{Fmt(enemy.Pos[0])}, {Fmt(enemy.Pos[1])}, {Fmt(enemy.Pos[2])}], enemyFlag={enemy.EnemyFlag}, actFlag={enemy.ActFlag}, dispFlag={enemy.DisplayFlag}, state={enemy.State}";

            sb.Append("    <g data-enemy=\"").Append(enemy.Id).Append("\">\n");
            sb.Append("      <title>").Append(EscapeXml(title)).Append("</title>\n");
            sb.Append("      <polygon points=\"")
                .Append(Fmt(ex)).Append(',').Append(Fmt(ey - 5.5f)).Append(' ')
                .Append(Fmt(ex + 5f)).Append(',').Append(Fmt(ey + 4.5f)).Append(' ')
                .Append(Fmt(ex - 5f)).Append(',').Append(Fmt(ey + 4.5f))
                .Append("\" fill=\"#DC2626\" stroke=\"#FFFFFF\" stroke-width=\"1.3\"/>\n");

            PlaceAndRenderLabel(sb, placer, ex, ey, label, "#B91C1C", "10", "600");
            sb.Append("    </g>\n");
        }

        sb.Append("  </g>\n");
    }

    private static void RenderSave(
        StringBuilder sb,
        RoomDataDocument room,
        LabelPlacer placer,
        Func<float, float> toX,
        Func<float, float> toY)
    {
        sb.Append("  <g id=\"layer-save\">\n");
        var save = room.Save;
        if (save?.Pos is { Length: >= 3 })
        {
            var sx = toX(save.Pos[0]);
            var sy = toY(save.Pos[2]);
            var title = $"Save Typewriter #{save.Id} (trigger T{save.Trigger:D2}, zone {save.ZoneLayer}[{save.Zone}]): pos=[{Fmt(save.Pos[0])}, {Fmt(save.Pos[1])}, {Fmt(save.Pos[2])}], floor={save.FloorLevel}, snap={FmtNullable(save.SnapDistance)}";

            sb.Append("    <g data-save=\"").Append(save.Id).Append("\">\n");
            sb.Append("      <title>").Append(EscapeXml(title)).Append("</title>\n");

            if (save.SnappedPos is { Length: >= 3 } && (save.SnapDistance ?? 0f) > 0.5f)
            {
                var tx = toX(save.SnappedPos[0]);
                var ty = toY(save.SnappedPos[2]);
                sb.Append("      <line x1=\"").Append(Fmt(sx)).Append("\" y1=\"").Append(Fmt(sy))
                    .Append("\" x2=\"").Append(Fmt(tx)).Append("\" y2=\"").Append(Fmt(ty))
                    .Append("\" stroke=\"#D97706\" stroke-width=\"1.2\" stroke-dasharray=\"2,2\"/>\n");
            }

            AppendStarPolygon(sb, sx, sy, 8.5f, 4f, "#F59E0B", "#78350F");
            PlaceAndRenderLabel(sb, placer, sx, sy, $"SAVE #{save.Id}", "#B45309", "10.5", "700");
            sb.Append("    </g>\n");
        }
        sb.Append("  </g>\n");
    }

    private static void RenderItemBox(
        StringBuilder sb,
        RoomDataDocument room,
        LabelPlacer placer,
        Func<float, float> toX,
        Func<float, float> toY)
    {
        sb.Append("  <g id=\"layer-itembox\">\n");
        var box = room.ItemBox;
        if (box?.Pos is { Length: >= 3 })
        {
            var bx = toX(box.Pos[0]);
            var by = toY(box.Pos[2]);
            var label = string.IsNullOrWhiteSpace(box.Label) ? "BOX" : $"BOX ({Truncate(box.Label, 12)})";
            var title = $"Item Box: pos=[{Fmt(box.Pos[0])}, {Fmt(box.Pos[1])}, {Fmt(box.Pos[2])}]";

            sb.Append("    <g data-itembox=\"true\">\n");
            sb.Append("      <title>").Append(EscapeXml(title)).Append("</title>\n");
            sb.Append("      <rect x=\"").Append(Fmt(bx - 6f)).Append("\" y=\"").Append(Fmt(by - 5f))
                .Append("\" width=\"12\" height=\"10\" rx=\"2\" fill=\"#0D9488\" stroke=\"#134E4A\" stroke-width=\"1.5\"/>\n");
            PlaceAndRenderLabel(sb, placer, bx, by, label, "#0F766E", "10", "700");
            sb.Append("    </g>\n");
        }
        sb.Append("  </g>\n");
    }

    private static void RenderEntries(
        StringBuilder sb,
        RoomDataDocument room,
        LabelPlacer placer,
        Func<float, float> toX,
        Func<float, float> toY)
    {
        sb.Append("  <g id=\"layer-entries\">\n");
        foreach (var entry in room.Entries.OrderBy(e => e.Index))
        {
            if (entry.Pos is { Length: >= 3 })
            {
                var ex = toX(entry.Pos[0]);
                var ey = toY(entry.Pos[2]);
                var stagePos = RoomCoordinateMath.AddTranslation(entry.Pos, room.Translation);
                var hasForward = RoomCoordinateMath.TryGetEntryForwardXZ(entry, out var fdx, out var fdz, out var deg);

                var labelText = entry.DemoOnly
                    ? (hasForward ? $"E{entry.Index}* ({Fmt(deg)}°)" : $"E{entry.Index}*")
                    : (hasForward ? $"E{entry.Index} ({Fmt(deg)}°)" : $"E{entry.Index}");

                var title = $"Entry {entry.Index} ({(entry.DemoOnly ? "demo/partial" : "usable")}): localPos=[{Fmt(entry.Pos[0])}, {Fmt(entry.Pos[1])}, {Fmt(entry.Pos[2])}], stagePos=[{Fmt(stagePos[0])}, {Fmt(stagePos[1])}, {Fmt(stagePos[2])}], headingDeg={(hasForward ? Fmt(deg) : "n/a")}, floor={entry.FloorLevel}, walkable={entry.Walkable}, snap={FmtNullable(entry.SnapDistance)}";

                sb.Append("    <g data-entry=\"").Append(entry.Index).Append("\" data-demo=\"")
                    .Append(entry.DemoOnly ? "true" : "false").Append("\">\n");
                sb.Append("      <title>").Append(EscapeXml(title)).Append("</title>\n");

                if (entry.SnappedPos is { Length: >= 3 } && (!entry.Walkable || (entry.SnapDistance ?? 0f) > 0.5f))
                {
                    var sx = toX(entry.SnappedPos[0]);
                    var sy = toY(entry.SnappedPos[2]);
                    sb.Append("      <line x1=\"").Append(Fmt(ex)).Append("\" y1=\"").Append(Fmt(ey))
                        .Append("\" x2=\"").Append(Fmt(sx)).Append("\" y2=\"").Append(Fmt(sy))
                        .Append("\" stroke=\"#047857\" stroke-width=\"1.1\" stroke-dasharray=\"2,2\"/>\n");
                    sb.Append("      <circle cx=\"").Append(Fmt(sx)).Append("\" cy=\"").Append(Fmt(sy))
                        .Append("\" r=\"2.4\" fill=\"none\" stroke=\"#047857\" stroke-width=\"1.2\"/>\n");
                }

                if (entry.PartnerPos is { Length: >= 3 })
                {
                    var dpx = entry.PartnerPos[0] - entry.Pos[0];
                    var dpz = entry.PartnerPos[2] - entry.Pos[2];
                    if (dpx * dpx + dpz * dpz > 25f)
                    {
                        var px = toX(entry.PartnerPos[0]);
                        var py = toY(entry.PartnerPos[2]);
                        var partnerStroke = entry.DemoOnly ? "#D97706" : "#059669";
                        sb.Append("      <line x1=\"").Append(Fmt(ex)).Append("\" y1=\"").Append(Fmt(ey))
                            .Append("\" x2=\"").Append(Fmt(px)).Append("\" y2=\"").Append(Fmt(py))
                            .Append("\" stroke=\"").Append(partnerStroke).Append("\" stroke-width=\"1\" stroke-dasharray=\"2,2\" stroke-opacity=\"0.75\"/>\n");
                        sb.Append("      <circle cx=\"").Append(Fmt(px)).Append("\" cy=\"").Append(Fmt(py))
                            .Append("\" r=\"3.2\" fill=\"#FFFFFF\" stroke=\"").Append(partnerStroke).Append("\" stroke-width=\"1.3\"/>\n");
                    }
                }

                if (hasForward)
                {
                    var arrowLen = entry.DemoOnly ? 18f : 24f;
                    var ax = ex + fdx * arrowLen;
                    var ay = ey + fdz * arrowLen;
                    if (entry.DemoOnly)
                    {
                        sb.Append("      <line x1=\"").Append(Fmt(ex)).Append("\" y1=\"").Append(Fmt(ey))
                            .Append("\" x2=\"").Append(Fmt(ax)).Append("\" y2=\"").Append(Fmt(ay))
                            .Append("\" stroke=\"#D97706\" stroke-width=\"2\" stroke-dasharray=\"3,2\" marker-end=\"url(#arrow-entry-demo)\"/>\n");
                    }
                    else
                    {
                        sb.Append("      <line x1=\"").Append(Fmt(ex)).Append("\" y1=\"").Append(Fmt(ey))
                            .Append("\" x2=\"").Append(Fmt(ax)).Append("\" y2=\"").Append(Fmt(ay))
                            .Append("\" stroke=\"#059669\" stroke-width=\"2.4\" marker-end=\"url(#arrow-entry-usable)\"/>\n");
                    }
                }

                if (entry.DemoOnly)
                {
                    sb.Append("      <circle cx=\"").Append(Fmt(ex)).Append("\" cy=\"").Append(Fmt(ey))
                        .Append("\" r=\"5.5\" fill=\"#FEF3C7\" fill-opacity=\"0.85\" stroke=\"#D97706\" stroke-width=\"1.8\" stroke-dasharray=\"3,2\"/>\n");
                    PlaceAndRenderLabel(sb, placer, ex, ey, labelText, "#B45309", "10", "700");
                }
                else
                {
                    sb.Append("      <circle cx=\"").Append(Fmt(ex)).Append("\" cy=\"").Append(Fmt(ey))
                        .Append("\" r=\"6\" fill=\"#059669\" stroke=\"#FFFFFF\" stroke-width=\"2\"/>\n");
                    PlaceAndRenderLabel(sb, placer, ex, ey, labelText, "#065F46", "10.5", "700");
                }

                sb.Append("    </g>\n");
            }
            else if (entry.PartnerPos is { Length: >= 3 })
            {
                var px = toX(entry.PartnerPos[0]);
                var py = toY(entry.PartnerPos[2]);
                var title = $"Entry {entry.Index} (demo partner-only): partnerPos=[{Fmt(entry.PartnerPos[0])}, {Fmt(entry.PartnerPos[1])}, {Fmt(entry.PartnerPos[2])}]";
                sb.Append("    <g data-entry=\"").Append(entry.Index).Append("\" data-demo=\"true\">\n");
                sb.Append("      <title>").Append(EscapeXml(title)).Append("</title>\n");
                sb.Append("      <polygon points=\"")
                    .Append(Fmt(px)).Append(',').Append(Fmt(py - 5f)).Append(' ')
                    .Append(Fmt(px + 5f)).Append(',').Append(Fmt(py)).Append(' ')
                    .Append(Fmt(px)).Append(',').Append(Fmt(py + 5f)).Append(' ')
                    .Append(Fmt(px - 5f)).Append(',').Append(Fmt(py))
                    .Append("\" fill=\"#FEF3C7\" stroke=\"#D97706\" stroke-width=\"1.5\" stroke-dasharray=\"2,2\"/>\n");
                PlaceAndRenderLabel(sb, placer, px, py, $"E{entry.Index}* (prt)", "#B45309", "9.5", "700");
                sb.Append("    </g>\n");
            }
        }
        sb.Append("  </g>\n");
    }

    private static void RenderHud(
        StringBuilder sb,
        RoomDataDocument room,
        RoomFloorLevel[] orderedLevels,
        float scale,
        float svgHeight,
        string? excludedSummary)
    {
        sb.Append("<g id=\"layer-hud\">\n");

        // Header bar
        sb.Append("  <rect x=\"0\" y=\"0\" width=\"").Append(Fmt(SvgWidth)).Append("\" height=\"").Append(Fmt(HeaderHeight))
            .Append("\" fill=\"#1E293B\"/>\n");
        var headerTitle = $"{room.Id} — {room.Name}";
        sb.Append("  <text x=\"18\" y=\"25\" font-size=\"17\" font-weight=\"700\" fill=\"#F8FAFC\">")
            .Append(EscapeXml(headerTitle)).Append("</text>\n");

        if (!string.IsNullOrEmpty(room.Base))
        {
            var titleWidth = MathF.Min(650f, headerTitle.Length * 9.5f + 26f);
            var badgeText = room.VariantFlag.HasValue
                ? $"variant of {room.Base} · flag {room.VariantFlag}"
                : $"variant of {room.Base}";
            var badgeW = badgeText.Length * 6.4f + 16f;
            sb.Append("  <rect x=\"").Append(Fmt(18f + titleWidth)).Append("\" y=\"9\" width=\"").Append(Fmt(badgeW))
                .Append("\" height=\"20\" rx=\"10\" fill=\"#F59E0B\" fill-opacity=\"0.2\" stroke=\"#FBBF24\" stroke-width=\"1\"/>\n");
            sb.Append("  <text x=\"").Append(Fmt(18f + titleWidth + badgeW * 0.5f))
                .Append("\" y=\"22.5\" text-anchor=\"middle\" font-size=\"11\" font-weight=\"600\" fill=\"#FDE68A\">")
                .Append(EscapeXml(badgeText)).Append("</text>\n");
        }

        var trans = room.Translation is { Length: >= 3 }
            ? $"[{Fmt(room.Translation[0])}, {Fmt(room.Translation[1])}, {Fmt(room.Translation[2])}]"
            : "[0, 0, 0]";
        var usableEntries = room.Entries.Count(e => !e.DemoOnly);
        var boundsText = room.Bounds.Min.Length >= 3 && room.Bounds.Max.Length >= 3
            ? $"[{Fmt(room.Bounds.Min[0])}..{Fmt(room.Bounds.Max[0])}, {Fmt(room.Bounds.Min[2])}..{Fmt(room.Bounds.Max[2])}]"
            : "n/a";
        var subLine = $"roomId={room.RoomId}  |  mTrans={trans}  |  bounds={boundsText}  |  {room.Entries.Count} entries ({usableEntries} usable) · {room.Doors.Count} doors · {room.Pickups.Count} pickups · {room.Enemies.Count} enemies · {room.Cameras.Count} cams";
        if (!string.IsNullOrEmpty(excludedSummary))
            subLine += $"  ({excludedSummary})";

        sb.Append("  <text x=\"18\" y=\"46\" font-size=\"11.5\" fill=\"#CBD5E1\">")
            .Append(EscapeXml(subLine)).Append("</text>\n");

        // Right sidebar container
        var sx = SvgWidth - SidebarWidth;
        sb.Append("  <rect x=\"").Append(Fmt(sx)).Append("\" y=\"").Append(Fmt(HeaderHeight))
            .Append("\" width=\"").Append(Fmt(SidebarWidth)).Append("\" height=\"").Append(Fmt(svgHeight - HeaderHeight))
            .Append("\" fill=\"#F1F5F9\"/>\n");
        sb.Append("  <line x1=\"").Append(Fmt(sx)).Append("\" y1=\"").Append(Fmt(HeaderHeight))
            .Append("\" x2=\"").Append(Fmt(sx)).Append("\" y2=\"").Append(Fmt(svgHeight))
            .Append("\" stroke=\"#CBD5E1\" stroke-width=\"1\"/>\n");

        var cardX = sx + 12f;
        var cardW = SidebarWidth - 24f;
        var curY = HeaderHeight + 12f;

        // 1. Compass & Coordinate Convention card
        var compassCardH = 166f;
        AppendCardBackground(sb, cardX, curY, cardW, compassCardH, "COMPASS &amp; COORDINATE AXES");
        var cx = cardX + 54f;
        var cy = curY + 72f;
        sb.Append("  <circle cx=\"").Append(Fmt(cx)).Append("\" cy=\"").Append(Fmt(cy))
            .Append("\" r=\"26\" fill=\"#F8FAFC\" stroke=\"#CBD5E1\" stroke-width=\"1\"/>\n");
        // CCW arc from bottom (+Z, 0°) toward right (+X, +90°)
        sb.Append("  <path d=\"M ").Append(Fmt(cx + 2f)).Append(' ').Append(Fmt(cy + 16f))
            .Append(" A 16 16 0 0 0 ").Append(Fmt(cx + 16f)).Append(' ').Append(Fmt(cy - 2f))
            .Append("\" fill=\"none\" stroke=\"#0284C7\" stroke-width=\"1.4\" marker-end=\"url(#arrow-camera)\"/>\n");
        // Crosshairs
        sb.Append("  <line x1=\"").Append(Fmt(cx - 20f)).Append("\" y1=\"").Append(Fmt(cy))
            .Append("\" x2=\"").Append(Fmt(cx + 20f)).Append("\" y2=\"").Append(Fmt(cy))
            .Append("\" stroke=\"#475569\" stroke-width=\"1.3\" marker-end=\"url(#arrow-entry-usable)\"/>\n");
        sb.Append("  <line x1=\"").Append(Fmt(cx)).Append("\" y1=\"").Append(Fmt(cy - 20f))
            .Append("\" x2=\"").Append(Fmt(cx)).Append("\" y2=\"").Append(Fmt(cy + 20f))
            .Append("\" stroke=\"#475569\" stroke-width=\"1.3\" marker-end=\"url(#arrow-entry-usable)\"/>\n");
        sb.Append("  <text x=\"").Append(Fmt(cx)).Append("\" y=\"").Append(Fmt(cy - 30f)).Append("\" text-anchor=\"middle\" font-size=\"9\" font-weight=\"600\" fill=\"#475569\">-Z (±180°)</text>\n");
        sb.Append("  <text x=\"").Append(Fmt(cx)).Append("\" y=\"").Append(Fmt(cy + 39f)).Append("\" text-anchor=\"middle\" font-size=\"9\" font-weight=\"700\" fill=\"#059669\">+Z (0°)</text>\n");
        sb.Append("  <text x=\"").Append(Fmt(cx + 29f)).Append("\" y=\"").Append(Fmt(cy + 3f)).Append("\" font-size=\"9\" font-weight=\"700\" fill=\"#059669\">+X (+90°)</text>\n");
        sb.Append("  <text x=\"").Append(Fmt(cx - 29f)).Append("\" y=\"").Append(Fmt(cy + 3f)).Append("\" text-anchor=\"end\" font-size=\"9\" font-weight=\"600\" fill=\"#475569\">-X</text>\n");

        var noteX = cardX + 156f;
        sb.Append("  <text x=\"").Append(Fmt(noteX)).Append("\" y=\"").Append(Fmt(curY + 42f)).Append("\" font-size=\"9.5\" font-weight=\"600\" fill=\"#1E293B\">Top-down -Y view</text>\n");
        sb.Append("  <text x=\"").Append(Fmt(noteX)).Append("\" y=\"").Append(Fmt(curY + 57f)).Append("\" font-size=\"9\" fill=\"#475569\">+X right · +Z down · +Y up</text>\n");
        sb.Append("  <text x=\"").Append(Fmt(noteX)).Append("\" y=\"").Append(Fmt(curY + 75f)).Append("\" font-size=\"9\" fill=\"#475569\">0° = +Z, +90° = +X</text>\n");
        sb.Append("  <text x=\"").Append(Fmt(noteX)).Append("\" y=\"").Append(Fmt(curY + 90f)).Append("\" font-size=\"9\" fill=\"#475569\">fwd = (sin h, cos h)</text>\n");
        sb.Append("  <text x=\"").Append(Fmt(noteX)).Append("\" y=\"").Append(Fmt(curY + 105f)).Append("\" font-size=\"9\" fill=\"#475569\">+yaw CCW (A) / -yaw CW (D)</text>\n");
        sb.Append("  <text x=\"").Append(Fmt(cardX + 12f)).Append("\" y=\"").Append(Fmt(curY + 142f)).Append("\" font-size=\"9\" fill=\"#64748B\">Camera fwd ~ Rz(r2)·Ry(-r0)·Rx(r1)·(0,0,-1)</text>\n");
        sb.Append("  <text x=\"").Append(Fmt(cardX + 12f)).Append("\" y=\"").Append(Fmt(curY + 155f)).Append("\" font-size=\"9\" fill=\"#D97706\">Provisional axes &amp; cam math pending #94 live check</text>\n");
        curY += compassCardH + 10f;

        // 2. Scale Bar card
        var scaleCardH = 56f;
        AppendCardBackground(sb, cardX, curY, cardW, scaleCardH, "SCALE");
        var scaleWorld = ChooseScaleBarUnits(scale);
        var scalePx = scaleWorld * scale;
        var barX = cardX + 14f;
        var barY = curY + 37f;
        sb.Append("  <path d=\"M ").Append(Fmt(barX)).Append(' ').Append(Fmt(barY - 5f))
            .Append(" V ").Append(Fmt(barY)).Append(" H ").Append(Fmt(barX + scalePx))
            .Append(" V ").Append(Fmt(barY - 5f)).Append("\" fill=\"none\" stroke=\"#0F172A\" stroke-width=\"1.8\"/>\n");
        sb.Append("  <text x=\"").Append(Fmt(barX + scalePx * 0.5f)).Append("\" y=\"").Append(Fmt(barY - 8f))
            .Append("\" text-anchor=\"middle\" font-size=\"10\" font-weight=\"700\" fill=\"#0F172A\">")
            .Append(Fmt(scaleWorld)).Append(" u</text>\n");
        sb.Append("  <text x=\"").Append(Fmt(cardX + cardW - 12f)).Append("\" y=\"").Append(Fmt(barY - 2f))
            .Append("\" text-anchor=\"end\" font-size=\"9.5\" fill=\"#475569\">cell=")
            .Append(Fmt(room.Floor.CellSize)).Append("u · r=").Append(Fmt(room.Floor.PlayerRadius)).Append("u</text>\n");
        curY += scaleCardH + 10f;

        // 3. Floor Levels card
        var floorRows = Math.Max(1, orderedLevels.Length);
        var floorCardH = 34f + floorRows * 19f + 6f;
        AppendCardBackground(sb, cardX, curY, cardW, floorCardH, $"FLOOR LEVELS ({orderedLevels.Length})");
        for (var i = 0; i < orderedLevels.Length; i++)
        {
            var lvl = orderedLevels[i];
            var ry = curY + 34f + i * 19f;
            var fill = LevelFillPalette[i % LevelFillPalette.Length];
            var stroke = LevelStrokePalette[i % LevelStrokePalette.Length];

            sb.Append("  <rect x=\"").Append(Fmt(cardX + 12f)).Append("\" y=\"").Append(Fmt(ry - 10f))
                .Append("\" width=\"14\" height=\"11\" rx=\"2\" fill=\"").Append(fill)
                .Append("\" stroke=\"").Append(stroke).Append("\" stroke-width=\"1\"/>\n");
            if (lvl.HasStairs)
            {
                sb.Append("  <rect x=\"").Append(Fmt(cardX + 12f)).Append("\" y=\"").Append(Fmt(ry - 10f))
                    .Append("\" width=\"14\" height=\"11\" rx=\"2\" fill=\"url(#stair-hatch)\" stroke=\"#0369A1\" stroke-width=\"1\"/>\n");
            }

            var yDesc = MathF.Abs(lvl.MinY - lvl.MaxY) > 0.01f
                ? $"Y={Fmt(lvl.Y)} [{Fmt(lvl.MinY)}..{Fmt(lvl.MaxY)}]"
                : $"Y={Fmt(lvl.Y)}";
            var stairTag = lvl.HasStairs ? " [stairs]" : "";
            var rowText = $"L{lvl.Level}: {yDesc} · {lvl.WalkableCount}c{stairTag}";
            var textFill = lvl.WalkableCount == 0 ? "#94A3B8" : "#1E293B";
            sb.Append("  <text x=\"").Append(Fmt(cardX + 33f)).Append("\" y=\"").Append(Fmt(ry - 1f))
                .Append("\" font-size=\"10\" fill=\"").Append(textFill).Append("\">")
                .Append(EscapeXml(rowText)).Append("</text>\n");
        }
        curY += floorCardH + 10f;

        // 4. Symbol Legend card
        var showItemBoxRow = room.ItemBox?.Pos != null;
        var legendCardH = showItemBoxRow ? 228f : 210f;
        AppendCardBackground(sb, cardX, curY, cardW, legendCardH, "SYMBOL LEGEND");
        var ly = curY + 36f;

        // Row 1: Usable Entry
        sb.Append("  <circle cx=\"").Append(Fmt(cardX + 19f)).Append("\" cy=\"").Append(Fmt(ly - 3f))
            .Append("\" r=\"5\" fill=\"#059669\" stroke=\"#FFFFFF\" stroke-width=\"1.4\"/>\n");
        sb.Append("  <line x1=\"").Append(Fmt(cardX + 24f)).Append("\" y1=\"").Append(Fmt(ly - 3f))
            .Append("\" x2=\"").Append(Fmt(cardX + 36f)).Append("\" y2=\"").Append(Fmt(ly - 3f))
            .Append("\" stroke=\"#059669\" stroke-width=\"2\" marker-end=\"url(#arrow-entry-usable)\"/>\n");
        sb.Append("  <text x=\"").Append(Fmt(cardX + 44f)).Append("\" y=\"").Append(Fmt(ly)).Append("\" font-size=\"10\" fill=\"#1E293B\">Usable entry (E#) + facing</text>\n");
        ly += 19f;

        // Row 2: Demo Entry
        sb.Append("  <circle cx=\"").Append(Fmt(cardX + 19f)).Append("\" cy=\"").Append(Fmt(ly - 3f))
            .Append("\" r=\"5\" fill=\"#FEF3C7\" stroke=\"#D97706\" stroke-width=\"1.5\" stroke-dasharray=\"2,2\"/>\n");
        sb.Append("  <line x1=\"").Append(Fmt(cardX + 24f)).Append("\" y1=\"").Append(Fmt(ly - 3f))
            .Append("\" x2=\"").Append(Fmt(cardX + 36f)).Append("\" y2=\"").Append(Fmt(ly - 3f))
            .Append("\" stroke=\"#D97706\" stroke-width=\"1.6\" stroke-dasharray=\"2,2\" marker-end=\"url(#arrow-entry-demo)\"/>\n");
        sb.Append("  <text x=\"").Append(Fmt(cardX + 44f)).Append("\" y=\"").Append(Fmt(ly)).Append("\" font-size=\"10\" fill=\"#1E293B\">Demo / partial entry (E#*)</text>\n");
        ly += 19f;

        // Row 3: Door
        sb.Append("  <polygon points=\"").Append(Fmt(cardX + 19f)).Append(',').Append(Fmt(ly - 8f)).Append(' ')
            .Append(Fmt(cardX + 24f)).Append(',').Append(Fmt(ly - 3f)).Append(' ')
            .Append(Fmt(cardX + 19f)).Append(',').Append(Fmt(ly + 2f)).Append(' ')
            .Append(Fmt(cardX + 14f)).Append(',').Append(Fmt(ly - 3f))
            .Append("\" fill=\"#10B981\" stroke=\"#064E3B\" stroke-width=\"1.2\"/>\n");
        sb.Append("  <text x=\"").Append(Fmt(cardX + 44f)).Append("\" y=\"").Append(Fmt(ly)).Append("\" font-size=\"10\" fill=\"#1E293B\">Door (D#→room:entry)</text>\n");
        ly += 19f;

        // Row 4: Camera
        sb.Append("  <circle cx=\"").Append(Fmt(cardX + 17f)).Append("\" cy=\"").Append(Fmt(ly - 3f))
            .Append("\" r=\"4\" fill=\"#2563EB\" stroke=\"#FFFFFF\" stroke-width=\"1.2\"/>\n");
        sb.Append("  <line x1=\"").Append(Fmt(cardX + 21f)).Append("\" y1=\"").Append(Fmt(ly - 3f))
            .Append("\" x2=\"").Append(Fmt(cardX + 36f)).Append("\" y2=\"").Append(Fmt(ly - 3f))
            .Append("\" stroke=\"#2563EB\" stroke-width=\"1.4\" stroke-dasharray=\"3,2\" marker-end=\"url(#arrow-camera)\"/>\n");
        sb.Append("  <text x=\"").Append(Fmt(cardX + 44f)).Append("\" y=\"").Append(Fmt(ly)).Append("\" font-size=\"10\" fill=\"#1E293B\">Camera eye + ray (C#)</text>\n");
        ly += 19f;

        // Row 5: Zones b & c
        sb.Append("  <rect x=\"").Append(Fmt(cardX + 14f)).Append("\" y=\"").Append(Fmt(ly - 8f))
            .Append("\" width=\"12\" height=\"10\" fill=\"#059669\" fill-opacity=\"0.12\" stroke=\"#059669\" stroke-width=\"1.2\"/>\n");
        sb.Append("  <rect x=\"").Append(Fmt(cardX + 28f)).Append("\" y=\"").Append(Fmt(ly - 8f))
            .Append("\" width=\"12\" height=\"10\" fill=\"#3B82F6\" fill-opacity=\"0.05\" stroke=\"#3B82F6\" stroke-width=\"1\" stroke-dasharray=\"3,2\"/>\n");
        sb.Append("  <text x=\"").Append(Fmt(cardX + 44f)).Append("\" y=\"").Append(Fmt(ly)).Append("\" font-size=\"10\" fill=\"#1E293B\">Event zone (b#) / Cam zone (c#)</text>\n");
        ly += 19f;

        // Row 6: Zones d & f
        sb.Append("  <rect x=\"").Append(Fmt(cardX + 14f)).Append("\" y=\"").Append(Fmt(ly - 8f))
            .Append("\" width=\"12\" height=\"10\" fill=\"#64748B\" fill-opacity=\"0.08\" stroke=\"#64748B\" stroke-width=\"1\" stroke-dasharray=\"2,2\"/>\n");
        sb.Append("  <rect x=\"").Append(Fmt(cardX + 28f)).Append("\" y=\"").Append(Fmt(ly - 8f))
            .Append("\" width=\"12\" height=\"10\" fill=\"#E11D48\" fill-opacity=\"0.10\" stroke=\"#E11D48\" stroke-width=\"1\" stroke-dasharray=\"2,2\"/>\n");
        sb.Append("  <text x=\"").Append(Fmt(cardX + 44f)).Append("\" y=\"").Append(Fmt(ly)).Append("\" font-size=\"10\" fill=\"#1E293B\">Footstep (d#) / No-drop (f#)</text>\n");
        ly += 19f;

        // Row 7: Pickup & Enemy
        sb.Append("  <polygon points=\"").Append(Fmt(cardX + 19f)).Append(',').Append(Fmt(ly - 8f)).Append(' ')
            .Append(Fmt(cardX + 24f)).Append(',').Append(Fmt(ly - 3f)).Append(' ')
            .Append(Fmt(cardX + 19f)).Append(',').Append(Fmt(ly + 2f)).Append(' ')
            .Append(Fmt(cardX + 14f)).Append(',').Append(Fmt(ly - 3f))
            .Append("\" fill=\"#EA580C\" stroke=\"#FFFFFF\" stroke-width=\"1\"/>\n");
        sb.Append("  <polygon points=\"").Append(Fmt(cardX + 33f)).Append(',').Append(Fmt(ly - 8f)).Append(' ')
            .Append(Fmt(cardX + 38f)).Append(',').Append(Fmt(ly + 2f)).Append(' ')
            .Append(Fmt(cardX + 28f)).Append(',').Append(Fmt(ly + 2f))
            .Append("\" fill=\"#DC2626\" stroke=\"#FFFFFF\" stroke-width=\"1\"/>\n");
        sb.Append("  <text x=\"").Append(Fmt(cardX + 44f)).Append("\" y=\"").Append(Fmt(ly)).Append("\" font-size=\"10\" fill=\"#1E293B\">Pickup (P#) / Enemy (M#)</text>\n");
        ly += 19f;

        // Row 8: Save typewriter
        AppendStarPolygon(sb, cardX + 19f, ly - 3f, 6.5f, 3f, "#F59E0B", "#78350F");
        sb.Append("  <text x=\"").Append(Fmt(cardX + 44f)).Append("\" y=\"").Append(Fmt(ly)).Append("\" font-size=\"10\" fill=\"#1E293B\">Save typewriter (SAVE)</text>\n");
        ly += 19f;

        if (showItemBoxRow)
        {
            sb.Append("  <rect x=\"").Append(Fmt(cardX + 14f)).Append("\" y=\"").Append(Fmt(ly - 8f))
                .Append("\" width=\"10\" height=\"9\" rx=\"1.5\" fill=\"#0D9488\" stroke=\"#134E4A\" stroke-width=\"1.2\"/>\n");
            sb.Append("  <text x=\"").Append(Fmt(cardX + 44f)).Append("\" y=\"").Append(Fmt(ly)).Append("\" font-size=\"10\" fill=\"#1E293B\">Item box (BOX)</text>\n");
            ly += 19f;
        }

        // Row 9: Primary & Aux Walls
        sb.Append("  <line x1=\"").Append(Fmt(cardX + 14f)).Append("\" y1=\"").Append(Fmt(ly - 3f))
            .Append("\" x2=\"").Append(Fmt(cardX + 26f)).Append("\" y2=\"").Append(Fmt(ly - 3f))
            .Append("\" stroke=\"#0F172A\" stroke-width=\"2.2\" stroke-linecap=\"round\"/>\n");
        sb.Append("  <line x1=\"").Append(Fmt(cardX + 28f)).Append("\" y1=\"").Append(Fmt(ly - 3f))
            .Append("\" x2=\"").Append(Fmt(cardX + 40f)).Append("\" y2=\"").Append(Fmt(ly - 3f))
            .Append("\" stroke=\"#EF4444\" stroke-width=\"1.3\" stroke-dasharray=\"3,2\"/>\n");
        sb.Append("  <text x=\"").Append(Fmt(cardX + 44f)).Append("\" y=\"").Append(Fmt(ly)).Append("\" font-size=\"10\" fill=\"#1E293B\">Primary wall / Aux wall AABB</text>\n");

        sb.Append("</g>\n");
    }

    private static void AppendCardBackground(StringBuilder sb, float x, float y, float w, float h, string title)
    {
        sb.Append("  <rect x=\"").Append(Fmt(x)).Append("\" y=\"").Append(Fmt(y))
            .Append("\" width=\"").Append(Fmt(w)).Append("\" height=\"").Append(Fmt(h))
            .Append("\" rx=\"6\" fill=\"#FFFFFF\" stroke=\"#CBD5E1\" stroke-width=\"1\"/>\n");
        sb.Append("  <text x=\"").Append(Fmt(x + 12f)).Append("\" y=\"").Append(Fmt(y + 18f))
            .Append("\" font-size=\"10.5\" font-weight=\"700\" fill=\"#334155\" letter-spacing=\"0.4\">")
            .Append(title).Append("</text>\n");
    }

    private static float EstimateSidebarHeight(int floorLevelCount, bool hasItemBox)
    {
        var floorRows = Math.Max(1, floorLevelCount);
        var floorCardH = 34f + floorRows * 19f + 6f;
        var legendH = hasItemBox ? 228f : 210f;
        return 12f + 166f + 10f + 56f + 10f + floorCardH + 10f + legendH + 16f;
    }

    private static void PlaceAndRenderLabel(
        StringBuilder sb,
        LabelPlacer placer,
        float anchorX,
        float anchorY,
        string text,
        string color,
        string fontSize,
        string fontWeight)
    {
        var box = placer.Place(anchorX, anchorY, text, out var drawLeader, out var leaderTargetX, out var leaderTargetY);
        if (drawLeader)
        {
            sb.Append("      <line x1=\"").Append(Fmt(anchorX)).Append("\" y1=\"").Append(Fmt(anchorY))
                .Append("\" x2=\"").Append(Fmt(leaderTargetX)).Append("\" y2=\"").Append(Fmt(leaderTargetY))
                .Append("\" stroke=\"#94A3B8\" stroke-width=\"0.9\" stroke-opacity=\"0.8\"/>\n");
        }

        sb.Append("      <text x=\"").Append(Fmt(box.X + 2f)).Append("\" y=\"").Append(Fmt(box.Y + box.Height - 3f))
            .Append("\" font-size=\"").Append(fontSize).Append("\" font-weight=\"").Append(fontWeight)
            .Append("\" fill=\"").Append(color)
            .Append("\" stroke=\"#FFFFFF\" stroke-width=\"3\" stroke-linejoin=\"round\" paint-order=\"stroke\">")
            .Append(EscapeXml(text)).Append("</text>\n");
    }

    private static float[]? ResolveDoorAnchor(RoomDataDocument room, RoomDoorData door)
    {
        foreach (var b in door.Bindings)
        {
            var zone = FindZone(room, b.ZoneLayer, b.Zone);
            if (zone != null)
            {
                if (zone.Center is { Length: >= 3 })
                    return zone.Center;
                if (zone.Bounds != null && zone.Bounds.Min.Length >= 3 && zone.Bounds.Max.Length >= 3)
                {
                    return
                    [
                        (zone.Bounds.Min[0] + zone.Bounds.Max[0]) * 0.5f,
                        (zone.Bounds.Min[1] + zone.Bounds.Max[1]) * 0.5f,
                        (zone.Bounds.Min[2] + zone.Bounds.Max[2]) * 0.5f,
                    ];
                }
            }
        }

        foreach (var b in door.Bindings)
        {
            if (b.EntryIndex.HasValue)
            {
                var entry = room.Entries.FirstOrDefault(e => e.Index == b.EntryIndex.Value);
                if (entry?.Pos is { Length: >= 3 })
                    return entry.Pos;
            }
        }

        if (room.Bounds.Min.Length >= 3 && room.Bounds.Max.Length >= 3)
        {
            return
            [
                (room.Bounds.Min[0] + room.Bounds.Max[0]) * 0.5f,
                (room.Bounds.Min[1] + room.Bounds.Max[1]) * 0.5f,
                (room.Bounds.Min[2] + room.Bounds.Max[2]) * 0.5f,
            ];
        }

        return null;
    }

    private static RoomZoneData? FindZone(RoomDataDocument room, string? layer, int? index)
    {
        if (!index.HasValue)
            return null;

        IReadOnlyList<RoomZoneData>? list = layer switch
        {
            "b" => room.Zones,
            "c" => room.CameraZones,
            _ => null,
        };
        if (list == null)
            return null;

        var zone = list.FirstOrDefault(z => z.Index == index.Value);
        return zone is { Empty: false } ? zone : null;
    }

    private static float ResolveReferenceFloorY(RoomFloorLevel[] orderedLevels, float camY)
    {
        if (orderedLevels.Length == 0)
            return 0f;

        RoomFloorLevel? bestBelow = null;
        foreach (var lvl in orderedLevels)
        {
            if (lvl.Y <= camY - 20f)
                bestBelow = lvl;
        }
        return bestBelow?.Y ?? orderedLevels[0].Y;
    }

    private static string FormatZoneTooltip(string prefix, RoomZoneData z)
    {
        var sb = new StringBuilder();
        sb.Append("Zone ").Append(prefix).Append(z.Index);
        if (!string.IsNullOrEmpty(z.Label))
            sb.Append(" (").Append(z.Label).Append(')');
        if (z.Bounds != null && z.Bounds.Min.Length >= 3 && z.Bounds.Max.Length >= 3)
        {
            sb.Append(": [").Append(Fmt(z.Bounds.Min[0])).Append("..").Append(Fmt(z.Bounds.Max[0]))
                .Append(", ").Append(Fmt(z.Bounds.Min[2])).Append("..").Append(Fmt(z.Bounds.Max[2])).Append(']');
        }
        foreach (var t in z.Triggers)
        {
            sb.Append($" | T{t.Trigger:D2} {t.CondName ?? t.Cond.ToString(CultureInfo.InvariantCulture)} ({t.Kind})");
            if (t.Disabled)
                sb.Append(" [disabled]");
            if (t.Doors.Count > 0)
                sb.Append(" -> ").Append(string.Join(", ", t.Doors.Select(d => $"{d.Target}:{d.TargetEntry}")));
        }
        return sb.ToString();
    }

    private static string GetAuxWallColor(string name) => name switch
    {
        "enemy" or "specialEnemy" => "#EF4444",
        "ledge" => "#D97706",
        "wideStair" => "#0284C7",
        "pushBox" => "#8B5CF6",
        "spider" or "spiderUpper" => "#EC4899",
        _ => "#64748B",
    };

    private static float ChooseGridStep(float maxWorldSpan) => maxWorldSpan switch
    {
        <= 350f => 50f,
        <= 800f => 100f,
        <= 1800f => 200f,
        <= 3500f => 500f,
        _ => 1000f,
    };

    private static List<float> CollectTicks(float min, float max, float step)
    {
        var ticks = new List<float>();
        var first = MathF.Ceiling(min / step) * step;
        for (var v = first; v <= max + 0.001f; v += step)
        {
            ticks.Add(MathF.Abs(v) < 1e-3f ? 0f : v);
        }
        return ticks;
    }

    private static float ChooseScaleBarUnits(float scale)
    {
        float[] candidates = [50f, 100f, 200f, 250f, 500f, 1000f, 2000f];
        foreach (var u in candidates)
        {
            var px = u * scale;
            if (px >= 55f && px <= 140f)
                return u;
        }
        foreach (var u in candidates)
        {
            if (u * scale >= 35f)
                return u;
        }
        return 100f;
    }

    private static void AppendStarPolygon(
        StringBuilder sb,
        float cx,
        float cy,
        float outerR,
        float innerR,
        string fill,
        string stroke)
    {
        sb.Append("      <polygon points=\"");
        for (var i = 0; i < 10; i++)
        {
            if (i > 0)
                sb.Append(' ');
            var r = (i & 1) == 0 ? outerR : innerR;
            var angle = -MathF.PI * 0.5f + i * (MathF.PI / 5f);
            sb.Append(Fmt(cx + MathF.Cos(angle) * r)).Append(',').Append(Fmt(cy + MathF.Sin(angle) * r));
        }
        sb.Append("\" fill=\"").Append(fill).Append("\" stroke=\"").Append(stroke).Append("\" stroke-width=\"1.2\"/>\n");
    }

    private static string Truncate(string text, int maxLen) =>
        text.Length <= maxLen ? text : string.Concat(text.AsSpan(0, maxLen - 1), "…");

    private static float ModPositive(float value, float modulus)
    {
        var r = value % modulus;
        return r < 0f ? r + modulus : r;
    }

    private static string Fmt(float value)
    {
        var clean = MathF.Round(value, 2, MidpointRounding.AwayFromZero);
        if (clean == 0f)
            clean = 0f;
        return clean.ToString("0.##", CultureInfo.InvariantCulture);
    }

    private static string FmtNullable(float? value) =>
        value.HasValue ? Fmt(value.Value) : "null";

    private static string EscapeXml(string value) =>
        value
            .Replace("&", "&amp;", StringComparison.Ordinal)
            .Replace("<", "&lt;", StringComparison.Ordinal)
            .Replace(">", "&gt;", StringComparison.Ordinal)
            .Replace("\"", "&quot;", StringComparison.Ordinal)
            .Replace("'", "&apos;", StringComparison.Ordinal);

    private readonly record struct RectF(float X, float Y, float Width, float Height)
    {
        public float Right => X + Width;
        public float Bottom => Y + Height;

        public float OverlapArea(RectF other)
        {
            var ox = MathF.Min(Right, other.Right) - MathF.Max(X, other.X);
            if (ox <= 0f)
                return 0f;
            var oy = MathF.Min(Bottom, other.Bottom) - MathF.Max(Y, other.Y);
            return oy <= 0f ? 0f : ox * oy;
        }
    }

    private sealed class LabelPlacer
    {
        private readonly RectF _bounds;
        private readonly List<RectF> _placed = [];
        private readonly List<RectF> _obstacles = [];

        public LabelPlacer(RectF bounds)
        {
            _bounds = bounds;
        }

        public void AddObstacle(float x, float y, float width, float height)
        {
            _obstacles.Add(new RectF(x, y, width, height));
        }

        public RectF Place(
            float anchorX,
            float anchorY,
            string text,
            out bool drawLeader,
            out float leaderTargetX,
            out float leaderTargetY)
        {
            var w = MathF.Max(18f, text.Length * 6.2f + 6f);
            const float h = 14f;

            (float Dx, float Dy)[] offsets =
            [
                (9f, -15f),
                (9f, 4f),
                (-w - 9f, -15f),
                (-w - 9f, 4f),
                (-w * 0.5f, -21f),
                (-w * 0.5f, 10f),
                (18f, -24f),
                (18f, 12f),
                (-w - 18f, -24f),
                (-w - 18f, 12f),
                (-w * 0.5f, -34f),
                (-w * 0.5f, 22f),
            ];

            var bestRect = default(RectF);
            var bestScore = float.PositiveInfinity;

            foreach (var (dx, dy) in offsets)
            {
                var cx = Math.Clamp(anchorX + dx, _bounds.X + 4f, MathF.Max(_bounds.X + 4f, _bounds.Right - w - 4f));
                var cy = Math.Clamp(anchorY + dy, _bounds.Y + 4f, MathF.Max(_bounds.Y + 4f, _bounds.Bottom - h - 4f));
                var candidate = new RectF(cx, cy, w, h);

                var labelOverlap = 0f;
                foreach (var p in _placed)
                    labelOverlap += candidate.OverlapArea(p);

                var obstacleOverlap = 0f;
                foreach (var o in _obstacles)
                    obstacleOverlap += candidate.OverlapArea(o);

                var dist = MathF.Sqrt((cx + w * 0.5f - anchorX) * (cx + w * 0.5f - anchorX) +
                                      (cy + h * 0.5f - anchorY) * (cy + h * 0.5f - anchorY));
                var score = labelOverlap * 100f + obstacleOverlap * 12f + dist * 0.05f;
                if (score < bestScore)
                {
                    bestScore = score;
                    bestRect = candidate;
                    if (labelOverlap == 0f && obstacleOverlap == 0f)
                        break;
                }
            }

            _placed.Add(bestRect);

            leaderTargetX = Math.Clamp(anchorX, bestRect.X, bestRect.Right);
            leaderTargetY = Math.Clamp(anchorY, bestRect.Y, bestRect.Bottom);
            var ldx = leaderTargetX - anchorX;
            var ldy = leaderTargetY - anchorY;
            drawLeader = ldx * ldx + ldy * ldy > 18f * 18f;
            return bestRect;
        }
    }
}
