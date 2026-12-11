using System.Globalization;
using System.Text;
using System.Text.Encodings.Web;
using System.Text.Json;

namespace IntelOrca.Biohazard.BioRand.RE0.Rooms;

public sealed class RoomViewerBundle
{
    public required string IndexHtml { get; init; }
    public required IReadOnlyList<(string Id, string Svg)> RoomSvgs { get; init; }
    public int RoomCount => RoomSvgs.Count;
}

/// <summary>
/// Generates deterministic offline per-room <c>.svg</c> maps and an interactive <c>index.html</c>
/// gallery/inspector from <c>data/rooms/</c>.
/// </summary>
public sealed class RoomViewerGenerator
{
    private static readonly UTF8Encoding Utf8NoBom = new(encoderShouldEmitUTF8Identifier: false);

    private static readonly JsonSerializerOptions MetadataJsonOptions = new()
    {
        PropertyNamingPolicy = JsonNamingPolicy.CamelCase,
        Encoder = JavaScriptEncoder.UnsafeRelaxedJsonEscaping,
    };

    public RoomViewerBundle Generate(string roomsDirectory, IReadOnlyCollection<string>? roomFilter = null)
    {
        if (string.IsNullOrWhiteSpace(roomsDirectory))
            throw new ArgumentException("Rooms directory is required.", nameof(roomsDirectory));
        if (!Directory.Exists(roomsDirectory))
            throw new DirectoryNotFoundException($"Rooms directory not found: {roomsDirectory}");

        var indexPath = Path.Combine(roomsDirectory, "index.json");
        if (!File.Exists(indexPath))
            throw new FileNotFoundException($"Room index not found: {indexPath}", indexPath);

        var index = RoomDataJson.DeserializeIndex(File.ReadAllText(indexPath, Utf8NoBom));
        var entriesById = index.Rooms.ToDictionary(r => r.Id, StringComparer.Ordinal);

        if (roomFilter != null && roomFilter.Count > 0)
        {
            foreach (var requested in roomFilter.OrderBy(x => x, StringComparer.Ordinal))
            {
                if (!entriesById.ContainsKey(requested))
                    throw new ArgumentException($"Unknown room code '{requested}'.", nameof(roomFilter));
            }
        }

        var selectedEntries = index.Rooms
            .OrderBy(r => r.RoomId)
            .Where(r => roomFilter == null || roomFilter.Count == 0 || roomFilter.Contains(r.Id))
            .ToArray();

        var svgs = new List<(string Id, string Svg)>(selectedEntries.Length);
        var metadata = new List<ViewerRoomMeta>(selectedEntries.Length);

        foreach (var entry in selectedEntries)
        {
            var roomPath = Path.Combine(roomsDirectory, entry.File);
            if (!File.Exists(roomPath))
                throw new FileNotFoundException($"Room JSON file not found: {roomPath}", roomPath);

            var doc = RoomDataJson.DeserializeRoom(File.ReadAllText(roomPath, Utf8NoBom));
            var svg = RoomSvgRenderer.Render(doc);
            svgs.Add((doc.Id, svg));
            metadata.Add(BuildRoomMeta(doc));
        }

        var indexHtml = BuildIndexHtml(metadata);
        return new RoomViewerBundle
        {
            IndexHtml = indexHtml,
            RoomSvgs = svgs,
        };
    }

    public static void WriteOutput(RoomViewerBundle bundle, string outputDirectory)
    {
        ArgumentNullException.ThrowIfNull(bundle);
        if (string.IsNullOrWhiteSpace(outputDirectory))
            throw new ArgumentException("Output directory is required.", nameof(outputDirectory));

        Directory.CreateDirectory(outputDirectory);
        foreach (var (id, svg) in bundle.RoomSvgs)
        {
            var svgPath = Path.Combine(outputDirectory, $"{id}.svg");
            File.WriteAllText(svgPath, svg, Utf8NoBom);
        }

        var htmlPath = Path.Combine(outputDirectory, "index.html");
        File.WriteAllText(htmlPath, bundle.IndexHtml, Utf8NoBom);
    }

    public static IReadOnlyList<string> CheckOutput(RoomViewerBundle bundle, string outputDirectory)
    {
        ArgumentNullException.ThrowIfNull(bundle);
        var mismatches = new List<string>();

        foreach (var (id, expectedSvg) in bundle.RoomSvgs)
        {
            var svgPath = Path.Combine(outputDirectory, $"{id}.svg");
            if (!File.Exists(svgPath))
            {
                mismatches.Add($"Missing {svgPath}");
                continue;
            }
            var actualSvg = File.ReadAllText(svgPath, Utf8NoBom);
            if (!TextCompare.SameText(actualSvg, expectedSvg))
                mismatches.Add($"Differs: {svgPath}");
        }

        var htmlPath = Path.Combine(outputDirectory, "index.html");
        if (!File.Exists(htmlPath))
        {
            mismatches.Add($"Missing {htmlPath}");
        }
        else
        {
            var actualHtml = File.ReadAllText(htmlPath, Utf8NoBom);
            if (!TextCompare.SameText(actualHtml, bundle.IndexHtml))
                mismatches.Add($"Differs: {htmlPath}");
        }

        return mismatches;
    }

    private static ViewerRoomMeta BuildRoomMeta(RoomDataDocument doc)
    {
        var orderedLevels = doc.Floor.Levels
            .OrderBy(l => l.Y)
            .ThenBy(l => l.Level)
            .Select(l => new ViewerFloorMeta(
                l.Level,
                Round(l.Y),
                Round(l.MinY),
                Round(l.MaxY),
                l.HasStairs,
                l.WalkableCount))
            .ToArray();

        var entries = doc.Entries
            .OrderBy(e => e.Index)
            .Select(e =>
            {
                var hasFwd = RoomCoordinateMath.TryGetEntryForwardXZ(e, out _, out _, out var deg);
                float[]? stagePos = e.Pos is { Length: >= 3 }
                    ? RoundCoords(RoomCoordinateMath.AddTranslation(e.Pos, doc.Translation))
                    : null;
                float? rotY = e.Rot is { Length: >= 2 } ? RoundAngle(e.Rot[1]) : null;
                return new ViewerEntryMeta(
                    e.Index,
                    e.DemoOnly,
                    e.Pos != null ? RoundCoords(e.Pos) : null,
                    stagePos,
                    rotY,
                    hasFwd ? deg : null,
                    e.Walkable,
                    e.FloorLevel,
                    e.SnapDistance.HasValue ? Round(e.SnapDistance.Value) : null,
                    e.Label);
            })
            .ToArray();

        var doors = doc.Doors
            .OrderBy(d => d.DoorId)
            .Select(d => new ViewerDoorMeta(
                d.DoorId,
                d.Target,
                d.TargetEntry,
                d.Opcode,
                d.Keys,
                d.Character,
                d.Label))
            .ToArray();

        var cameras = doc.Cameras
            .OrderBy(c => c.Index)
            .Select(c =>
            {
                var dummy = RoomCoordinateMath.IsDummyCamera(c);
                float[]? fwdVec = null;
                if (!dummy && RoomCoordinateMath.ComputeCameraForward(c, out var fwd, out _, out _))
                    fwdVec = [RoundAngle(fwd.X), RoundAngle(fwd.Y), RoundAngle(fwd.Z)];
                var rotDeg = c.Rot is { Length: >= 3 }
                    ? new[]
                    {
                        Round(c.Rot[0] * (180f / MathF.PI)),
                        Round(c.Rot[1] * (180f / MathF.PI)),
                        Round(c.Rot[2] * (180f / MathF.PI)),
                    }
                    : [];
                return new ViewerCameraMeta(
                    c.Index,
                    c.FloorLabel,
                    RoundCoords(c.Pos),
                    rotDeg,
                    Round(c.Dist),
                    c.Scrolling,
                    dummy,
                    fwdVec);
            })
            .ToArray();

        var pickups = doc.Pickups
            .OrderBy(p => p.Id)
            .Select(p => new ViewerPickupMeta(
                p.Id,
                p.Item,
                p.ItemName,
                p.Amount,
                RoundCoords(p.Pos),
                p.OnFloor,
                p.Placeholder,
                p.SnapDistance.HasValue ? Round(p.SnapDistance.Value) : null))
            .ToArray();

        var enemies = doc.Enemies
            .OrderBy(e => e.Id)
            .Select(e => new ViewerEnemyMeta(
                e.Id,
                e.TypeName,
                RoundCoords(e.Pos),
                e.EnemyFlag,
                e.ActFlag,
                e.DisplayFlag))
            .ToArray();

        var save = doc.Save != null
            ? new ViewerSaveMeta(
                doc.Save.Id,
                doc.Save.Pos != null ? RoundCoords(doc.Save.Pos) : null,
                doc.Save.FloorLevel,
                doc.Save.SnapDistance.HasValue ? Round(doc.Save.SnapDistance.Value) : null)
            : null;

        return new ViewerRoomMeta(
            doc.Id,
            doc.RoomId,
            $"{doc.Id}.svg",
            doc.Name,
            doc.Base,
            doc.VariantFlag,
            doc.Variants.Select(v => new ViewerVariantRef(v.Scene, v.Flag, v.HasSceneArc)).ToArray(),
            RoundCoords(doc.Translation),
            RoundCoords(doc.Bounds.Min),
            RoundCoords(doc.Bounds.Max),
            doc.Tags,
            doc.Notes,
            orderedLevels,
            entries,
            doors,
            cameras,
            pickups,
            enemies,
            save);
    }

    private static string BuildIndexHtml(IReadOnlyList<ViewerRoomMeta> rooms)
    {
        var json = JsonSerializer.Serialize(rooms, MetadataJsonOptions)
            .Replace("</", "<\\/", StringComparison.Ordinal);

        // The template takes the line endings of this file as checked out; the output always uses LF.
        var html = HtmlTemplate.ReplaceLineEndings("\n").Replace("__ROOMS_JSON__", json, StringComparison.Ordinal);
        return html.Replace("\r\n", "\n", StringComparison.Ordinal);
    }

    private static float Round(float value)
    {
        var r = MathF.Round(value, 2, MidpointRounding.AwayFromZero);
        return r == 0f ? 0f : r;
    }

    private static float RoundAngle(float value)
    {
        var r = MathF.Round(value, 3, MidpointRounding.AwayFromZero);
        return r == 0f ? 0f : r;
    }

    private static float[] RoundCoords(float[] values) =>
        values.Select(Round).ToArray();

    private sealed record ViewerRoomMeta(
        string Id,
        int RoomId,
        string SvgFile,
        string Name,
        string? Base,
        int? VariantFlag,
        IReadOnlyList<ViewerVariantRef> Variants,
        float[] Translation,
        float[] BoundsMin,
        float[] BoundsMax,
        IReadOnlyList<string> Tags,
        IReadOnlyList<string> Notes,
        IReadOnlyList<ViewerFloorMeta> FloorLevels,
        IReadOnlyList<ViewerEntryMeta> Entries,
        IReadOnlyList<ViewerDoorMeta> Doors,
        IReadOnlyList<ViewerCameraMeta> Cameras,
        IReadOnlyList<ViewerPickupMeta> Pickups,
        IReadOnlyList<ViewerEnemyMeta> Enemies,
        ViewerSaveMeta? Save);

    private sealed record ViewerVariantRef(string Scene, int Flag, bool HasSceneArc);

    private sealed record ViewerFloorMeta(
        int Level,
        float Y,
        float MinY,
        float MaxY,
        bool HasStairs,
        int WalkableCount);

    private sealed record ViewerEntryMeta(
        int Index,
        bool DemoOnly,
        float[]? Pos,
        float[]? StagePos,
        float? RotY,
        float? HeadingDeg,
        bool Walkable,
        int? FloorLevel,
        float? SnapDistance,
        string? Label);

    private sealed record ViewerDoorMeta(
        int DoorId,
        string Target,
        int TargetEntry,
        string Opcode,
        IReadOnlyList<int> Keys,
        string Character,
        string? Label);

    private sealed record ViewerCameraMeta(
        int Index,
        string FloorLabel,
        float[] Pos,
        float[] RotDeg,
        float Dist,
        bool Scrolling,
        bool Dummy,
        float[]? Fwd);

    private sealed record ViewerPickupMeta(
        int Id,
        int Item,
        string? ItemName,
        int Amount,
        float[] Pos,
        bool OnFloor,
        bool Placeholder,
        float? SnapDistance);

    private sealed record ViewerEnemyMeta(
        int Id,
        string TypeName,
        float[] Pos,
        int EnemyFlag,
        int ActFlag,
        int DisplayFlag);

    private sealed record ViewerSaveMeta(
        int Id,
        float[]? Pos,
        int? FloorLevel,
        float? SnapDistance);

    private const string HtmlTemplate = """
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>RE0 Room SVG Viewer</title>
<style>
  :root {
    --bg: #f8fafc;
    --panel: #ffffff;
    --panel-alt: #f1f5f9;
    --border: #cbd5e1;
    --ink: #0f172a;
    --muted: #475569;
    --accent: #059669;
    --accent-bg: #ecfdf5;
    --blue: #2563eb;
    --amber: #d97706;
    --dark: #1e293b;
  }
  * { box-sizing: border-box; }
  html, body { margin: 0; padding: 0; height: 100%; font-family: ui-sans-serif, -apple-system, BlinkMacSystemFont, 'Segoe UI', Roboto, Helvetica, Arial, sans-serif; color: var(--ink); background: var(--bg); }
  .app { display: grid; grid-template-columns: 310px 1fr; height: 100vh; overflow: hidden; }
  .sidebar { display: flex; flex-direction: column; background: var(--panel); border-right: 1px solid var(--border); min-height: 0; }
  .sb-head { padding: 12px 14px; background: var(--dark); color: #f8fafc; }
  .sb-title { font-size: 15px; font-weight: 700; margin: 0 0 2px; }
  .sb-sub { font-size: 11px; color: #cbd5e1; }
  .sb-controls { padding: 10px 12px; border-bottom: 1px solid var(--border); display: flex; flex-direction: column; gap: 8px; background: var(--panel-alt); }
  .search-input { width: 100%; padding: 6px 9px; border: 1px solid var(--border); border-radius: 6px; font-size: 13px; background: #fff; }
  .chip-row { display: flex; flex-wrap: wrap; gap: 4px; }
  .chip { padding: 3px 8px; border: 1px solid var(--border); border-radius: 999px; font-size: 11px; font-weight: 600; background: #fff; color: var(--muted); cursor: pointer; user-select: none; }
  .chip.active { background: var(--dark); color: #fff; border-color: var(--dark); }
  .chip.stage-active { background: var(--accent); color: #fff; border-color: var(--accent); }
  .room-list { flex: 1; overflow-y: auto; padding: 6px; min-height: 0; }
  .room-item { display: flex; flex-direction: column; gap: 2px; padding: 7px 9px; border-radius: 6px; cursor: pointer; border: 1px solid transparent; margin-bottom: 3px; }
  .room-item:hover { background: var(--panel-alt); }
  .room-item.active { background: var(--accent-bg); border-color: #6ee7b7; }
  .room-item-top { display: flex; align-items: center; justify-content: space-between; gap: 6px; }
  .room-code { font-weight: 700; font-size: 13px; color: var(--ink); font-family: ui-monospace, SFMono-Regular, Menlo, monospace; }
  .room-badges { display: flex; gap: 4px; font-size: 10px; }
  .badge { padding: 1px 5px; border-radius: 4px; background: #e2e8f0; color: #334155; font-weight: 600; }
  .badge-var { background: #fef3c7; color: #92400e; }
  .badge-save { background: #fef08a; color: #854d0e; }
  .room-name { font-size: 12px; color: var(--muted); white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }

  .main { display: flex; flex-direction: column; min-width: 0; min-height: 0; }
  .toolbar { display: flex; align-items: center; justify-content: space-between; gap: 10px; padding: 8px 14px; background: var(--panel); border-bottom: 1px solid var(--border); flex-wrap: wrap; }
  .tb-left { display: flex; align-items: center; gap: 8px; flex-wrap: wrap; }
  .tb-title { font-size: 15px; font-weight: 700; }
  .tb-right { display: flex; align-items: center; gap: 6px; flex-wrap: wrap; }
  .btn { padding: 5px 10px; border: 1px solid var(--border); border-radius: 6px; background: #fff; color: var(--ink); font-size: 12px; font-weight: 600; cursor: pointer; text-decoration: none; display: inline-flex; align-items: center; gap: 4px; }
  .btn:hover { background: var(--panel-alt); }
  .btn.active { background: var(--dark); color: #fff; border-color: var(--dark); }

  .layers-bar { display: flex; align-items: center; gap: 10px; padding: 6px 14px; background: var(--panel-alt); border-bottom: 1px solid var(--border); flex-wrap: wrap; font-size: 11.5px; }
  .layers-bar label { display: inline-flex; align-items: center; gap: 4px; cursor: pointer; user-select: none; color: var(--ink); }
  .layers-bar.disabled label { opacity: 0.5; cursor: default; }
  .layers-note { color: var(--muted); font-style: italic; margin-left: auto; }

  .detail-pane { flex: 1; display: flex; flex-direction: column; min-height: 0; overflow: hidden; }
  .svg-stage { flex: 1; overflow: auto; background: #e2e8f0; padding: 14px; cursor: grab; position: relative; min-height: 240px; }
  .svg-stage.panning { cursor: grabbing; user-select: none; }
  .svg-frame { display: inline-block; background: #fff; border-radius: 6px; box-shadow: 0 2px 10px rgba(15, 23, 42, 0.10); overflow: hidden; }
  .svg-frame img, .svg-frame svg { display: block; }

  .inspector { height: 240px; border-top: 1px solid var(--border); background: var(--panel); display: flex; flex-direction: column; min-height: 150px; }
  .insp-tabs { display: flex; align-items: center; gap: 4px; padding: 6px 12px; background: var(--panel-alt); border-bottom: 1px solid var(--border); flex-wrap: wrap; }
  .insp-tab { padding: 4px 10px; border: 1px solid transparent; border-radius: 5px; font-size: 12px; font-weight: 600; background: transparent; color: var(--muted); cursor: pointer; }
  .insp-tab.active { background: #fff; color: var(--ink); border-color: var(--border); }
  .insp-meta { margin-left: auto; font-size: 11px; color: var(--muted); font-family: ui-monospace, SFMono-Regular, Menlo, monospace; }
  .insp-body { flex: 1; overflow: auto; padding: 8px 12px; }
  table.data { width: 100%; border-collapse: collapse; font-size: 12px; }
  table.data th, table.data td { text-align: left; padding: 4px 8px; border-bottom: 1px solid #e2e8f0; white-space: nowrap; }
  table.data th { font-size: 11px; text-transform: uppercase; letter-spacing: 0.3px; color: var(--muted); position: sticky; top: 0; background: #fff; }
  .mono { font-family: ui-monospace, SFMono-Regular, Menlo, monospace; }
  .jump-link { color: var(--blue); text-decoration: none; font-weight: 600; cursor: pointer; }
  .jump-link:hover { text-decoration: underline; }

  .gallery-pane { flex: 1; min-height: 0; overflow-y: auto; padding: 14px; }
  .gallery-grid { display: grid; grid-template-columns: repeat(auto-fill, minmax(300px, 1fr)); gap: 14px; align-items: start; }
  .card { background: var(--panel); border: 1px solid var(--border); border-radius: 8px; overflow: hidden; cursor: pointer; transition: box-shadow 0.15s ease, border-color 0.15s ease; display: flex; flex-direction: column; }
  .card:hover { border-color: var(--accent); box-shadow: 0 4px 14px rgba(15, 23, 42, 0.10); }
  .card-thumb { width: 100%; height: 195px; object-fit: contain; background: #f8fafc; border-bottom: 1px solid #e2e8f0; display: block; flex: 0 0 auto; }
  .card-body { padding: 8px 10px; display: flex; flex-direction: column; gap: 3px; }
  .card-head { display: flex; align-items: center; justify-content: space-between; gap: 6px; }
  .card-stats { font-size: 11px; color: var(--muted); }
  .hidden { display: none !important; }
</style>
</head>
<body>
<div class="app">
  <aside class="sidebar">
    <div class="sb-head">
      <div class="sb-title">RE0 Room SVG Viewer</div>
      <div class="sb-sub" id="sb-count">Loading rooms…</div>
    </div>
    <div class="sb-controls">
      <input type="search" id="search-box" class="search-input" placeholder="Filter by code, name, door target…">
      <div class="chip-row" id="stage-chips"></div>
      <div class="chip-row" id="flag-chips"></div>
    </div>
    <div class="room-list" id="room-list"></div>
  </aside>

  <main class="main">
    <div class="toolbar">
      <div class="tb-left">
        <span class="tb-title" id="toolbar-title">—</span>
        <span id="toolbar-links"></span>
      </div>
      <div class="tb-right">
        <button class="btn" id="zoom-out" title="Zoom out">−</button>
        <button class="btn" id="zoom-reset" title="Reset 100%">100%</button>
        <button class="btn" id="zoom-in" title="Zoom in">+</button>
        <button class="btn active" id="zoom-fit" title="Fit to viewport">Fit</button>
        <span class="mono" id="zoom-label" style="font-size:11.5px;min-width:44px;text-align:center;">Fit</span>
        <a class="btn" id="open-svg" href="#" target="_blank" rel="noopener">Open SVG</a>
        <button class="btn active" id="mode-detail">Detail</button>
        <button class="btn" id="mode-gallery">Gallery</button>
      </div>
    </div>

    <div class="layers-bar" id="layers-bar"></div>

    <section class="detail-pane" id="detail-pane">
      <div class="svg-stage" id="svg-stage">
        <div class="svg-frame" id="svg-frame"></div>
      </div>
      <div class="inspector">
        <div class="insp-tabs" id="insp-tabs">
          <button class="insp-tab active" data-tab="entries">Entries</button>
          <button class="insp-tab" data-tab="doors">Doors</button>
          <button class="insp-tab" data-tab="cameras">Cameras</button>
          <button class="insp-tab" data-tab="pickups">Pickups</button>
          <button class="insp-tab" data-tab="enemies">Enemies</button>
          <button class="insp-tab" data-tab="notes">Meta &amp; Notes</button>
          <span class="insp-meta" id="insp-meta"></span>
        </div>
        <div class="insp-body" id="insp-body"></div>
      </div>
    </section>

    <section class="gallery-pane hidden" id="gallery-pane">
      <div class="gallery-grid" id="gallery-grid"></div>
    </section>
  </main>
</div>

<script id="rooms-data" type="application/json">__ROOMS_JSON__</script>
<script>
(() => {
  const ROOMS = JSON.parse(document.getElementById('rooms-data').textContent);
  const BY_ID = new Map(ROOMS.map(r => [r.id, r]));

  const LAYERS = [
    ['layer-floors', 'Floors'],
    ['layer-walls', 'Walls'],
    ['layer-wall-bounds', 'Wall Bounds'],
    ['layer-zones-camera', 'Cam Zones'],
    ['layer-zones-event', 'Event Zones'],
    ['layer-zones-aux', 'Aux Zones'],
    ['layer-doors', 'Doors'],
    ['layer-cameras', 'Cameras'],
    ['layer-pickups', 'Pickups'],
    ['layer-enemies', 'Enemies'],
    ['layer-save', 'Save'],
    ['layer-entries', 'Entries'],
    ['layer-hud', 'HUD'],
  ];

  const state = {
    search: '',
    stage: 'all',
    flags: new Set(),
    mode: 'detail',
    selectedId: ROOMS.length ? ROOMS[0].id : null,
    tab: 'entries',
    fit: true,
    zoom: 1,
    inlineSvg: null,
    naturalW: 1260,
    naturalH: 740,
    layerVis: Object.fromEntries(LAYERS.map(([id]) => [id, true])),
  };

  const els = {
    sbCount: document.getElementById('sb-count'),
    searchBox: document.getElementById('search-box'),
    stageChips: document.getElementById('stage-chips'),
    flagChips: document.getElementById('flag-chips'),
    roomList: document.getElementById('room-list'),
    toolbarTitle: document.getElementById('toolbar-title'),
    toolbarLinks: document.getElementById('toolbar-links'),
    openSvg: document.getElementById('open-svg'),
    modeDetail: document.getElementById('mode-detail'),
    modeGallery: document.getElementById('mode-gallery'),
    zoomOut: document.getElementById('zoom-out'),
    zoomReset: document.getElementById('zoom-reset'),
    zoomIn: document.getElementById('zoom-in'),
    zoomFit: document.getElementById('zoom-fit'),
    zoomLabel: document.getElementById('zoom-label'),
    layersBar: document.getElementById('layers-bar'),
    detailPane: document.getElementById('detail-pane'),
    galleryPane: document.getElementById('gallery-pane'),
    galleryGrid: document.getElementById('gallery-grid'),
    svgStage: document.getElementById('svg-stage'),
    svgFrame: document.getElementById('svg-frame'),
    inspTabs: document.getElementById('insp-tabs'),
    inspMeta: document.getElementById('insp-meta'),
    inspBody: document.getElementById('insp-body'),
  };

  function esc(s) {
    return String(s ?? '').replace(/[&<>"']/g, c => ({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
  }
  function fmtVec(v) {
    return Array.isArray(v) ? '[' + v.join(', ') + ']' : '—';
  }

  function filteredRooms() {
    const q = state.search.trim().toLowerCase();
    return ROOMS.filter(r => {
      if (state.stage !== 'all' && !r.id.startsWith(state.stage)) return false;
      if (state.flags.has('canonical') && r.base !== null) return false;
      if (state.flags.has('variant') && r.base === null) return false;
      if (state.flags.has('multifloor') && r.floorLevels.length < 2) return false;
      if (state.flags.has('stairs') && !r.floorLevels.some(l => l.hasStairs)) return false;
      if (state.flags.has('save') && !r.save) return false;
      if (state.flags.has('enemies') && r.enemies.length === 0) return false;
      if (state.flags.has('pickups') && r.pickups.length === 0) return false;
      if (!q) return true;
      if (r.id.toLowerCase().includes(q) || r.name.toLowerCase().includes(q)) return true;
      if (r.base && r.base.toLowerCase().includes(q)) return true;
      if (r.doors.some(d => d.target.toLowerCase().includes(q))) return true;
      return false;
    });
  }

  function renderFilters() {
    const stages = ['all', 'tr', 'sh', 'dm', 'ch', 'bt', 'pl'];
    els.stageChips.innerHTML = stages.map(st =>
      `<span class="chip ${state.stage === st ? 'stage-active' : ''}" data-stage="${st}">${st === 'all' ? 'All' : st}</span>`
    ).join('');
    const flags = [
      ['canonical', 'Canonical'],
      ['variant', 'Variants'],
      ['multifloor', 'Multi-floor'],
      ['stairs', 'Stairs'],
      ['save', 'Save'],
      ['enemies', 'Enemies'],
      ['pickups', 'Pickups'],
    ];
    els.flagChips.innerHTML = flags.map(([k, label]) =>
      `<span class="chip ${state.flags.has(k) ? 'active' : ''}" data-flag="${k}">${label}</span>`
    ).join('');
  }

  function renderSidebar() {
    const list = filteredRooms();
    els.sbCount.textContent = `${list.length} / ${ROOMS.length} rooms`;
    els.roomList.innerHTML = list.map(r => {
      const active = r.id === state.selectedId ? 'active' : '';
      const varBadge = r.base ? `<span class="badge badge-var">var:${esc(r.base)}</span>` : '';
      const saveBadge = r.save ? `<span class="badge badge-save">save</span>` : '';
      return `<div class="room-item ${active}" data-id="${esc(r.id)}">
        <div class="room-item-top">
          <span class="room-code">${esc(r.id)}</span>
          <div class="room-badges">
            ${varBadge}${saveBadge}
            <span class="badge">${r.floorLevels.length}F</span>
            <span class="badge">${r.entries.length}E</span>
            <span class="badge">${r.doors.length}D</span>
          </div>
        </div>
        <div class="room-name" title="${esc(r.name)}">${esc(r.name)}</div>
      </div>`;
    }).join('');
    const activeEl = els.roomList.querySelector('.room-item.active');
    if (activeEl) activeEl.scrollIntoView({ block: 'nearest' });
  }

  function renderLayersBar(httpEnhanced) {
    const checkboxes = LAYERS.map(([id, label]) =>
      `<label><input type="checkbox" data-layer="${id}" ${state.layerVis[id] ? 'checked' : ''} ${httpEnhanced ? '' : 'disabled'}> ${esc(label)}</label>`
    ).join('');
    const note = httpEnhanced
      ? ''
      : '<span class="layers-note">Layer toggles require HTTP; open SVG directly or serve via python3 -m http.server</span>';
    els.layersBar.className = 'layers-bar' + (httpEnhanced ? '' : ' disabled');
    els.layersBar.innerHTML = checkboxes + note;
  }

  function applyZoom() {
    els.zoomFit.classList.toggle('active', state.fit);
    els.zoomLabel.textContent = state.fit ? 'Fit' : `${Math.round(state.zoom * 100)}%`;
    const target = state.inlineSvg || els.svgFrame.querySelector('img');
    if (!target) return;

    if (state.fit) {
      const availW = Math.max(300, els.svgStage.clientWidth - 32);
      const availH = Math.max(240, els.svgStage.clientHeight - 32);
      const scale = Math.min(availW / state.naturalW, availH / state.naturalH);
      target.style.width = `${Math.round(state.naturalW * scale)}px`;
      target.style.height = `${Math.round(state.naturalH * scale)}px`;
    } else {
      target.style.width = `${Math.round(state.naturalW * state.zoom)}px`;
      target.style.height = `${Math.round(state.naturalH * state.zoom)}px`;
    }
  }

  function applyLayerVisibility() {
    if (!state.inlineSvg) return;
    for (const [id] of LAYERS) {
      const g = state.inlineSvg.getElementById(id);
      if (g) g.style.display = state.layerVis[id] ? '' : 'none';
    }
  }

  async function loadRoomVisual(room) {
    state.inlineSvg = null;
    if (location.protocol !== 'file:') {
      try {
        const resp = await fetch(room.svgFile);
        if (resp.ok) {
          const text = await resp.text();
          if (state.selectedId !== room.id) return;
          const doc = new DOMParser().parseFromString(text, 'image/svg+xml');
          const svg = doc.documentElement;
          if (svg && svg.nodeName.toLowerCase() === 'svg') {
            const vb = (svg.getAttribute('viewBox') || '0 0 1260 740').trim().split(/\s+/).map(Number);
            state.naturalW = vb[2] || 1260;
            state.naturalH = vb[3] || 740;
            els.svgFrame.innerHTML = '';
            els.svgFrame.appendChild(svg);
            state.inlineSvg = svg;
            renderLayersBar(true);
            applyLayerVisibility();
            applyZoom();
            return;
          }
        }
      } catch (_) {}
    }

    renderLayersBar(false);
    els.svgFrame.innerHTML = '';
    const img = document.createElement('img');
    img.src = room.svgFile;
    img.alt = `${room.id} — ${room.name}`;
    img.onload = () => {
      state.naturalW = img.naturalWidth || 1260;
      state.naturalH = img.naturalHeight || 740;
      applyZoom();
    };
    state.naturalW = 1260;
    state.naturalH = 740;
    els.svgFrame.appendChild(img);
    applyZoom();
  }

  function renderInspector(room) {
    els.inspMeta.textContent = `roomId=${room.roomId} · mTrans=${fmtVec(room.translation)} · bounds=${fmtVec(room.boundsMin)}..${fmtVec(room.boundsMax)}`;
    if (state.tab === 'entries') {
      els.inspBody.innerHTML = room.entries.length === 0 ? '<p>No entries.</p>' : `<table class="data">
        <thead><tr><th>Entry</th><th>Status</th><th>Room-Local Pos (X, Y, Z)</th><th>Stage Pos (Pos + mTrans)</th><th>rot.Y</th><th>HeadingDeg</th><th>Floor</th><th>Snap</th></tr></thead>
        <tbody>${room.entries.map(e => `<tr>
          <td class="mono">E${e.index}</td>
          <td>${e.demoOnly ? '<span class="badge badge-var">demo/partial</span>' : '<span class="badge" style="background:#d1fae5;color:#065f46;">usable</span>'}</td>
          <td class="mono">${fmtVec(e.pos)}</td>
          <td class="mono">${fmtVec(e.stagePos)}</td>
          <td class="mono">${e.rotY ?? '—'}</td>
          <td class="mono">${e.headingDeg !== null ? e.headingDeg + '°' : '—'}</td>
          <td class="mono">${e.floorLevel ?? '—'}</td>
          <td class="mono">${e.walkable ? 'direct (0)' : (e.snapDistance ?? '—')}</td>
        </tr>`).join('')}</tbody></table>`;
    } else if (state.tab === 'doors') {
      els.inspBody.innerHTML = room.doors.length === 0 ? '<p>No doors.</p>' : `<table class="data">
        <thead><tr><th>Door</th><th>Target</th><th>Entry</th><th>Opcode</th><th>Keys</th><th>Character</th><th>Label</th></tr></thead>
        <tbody>${room.doors.map(d => `<tr>
          <td class="mono">D${d.doorId}</td>
          <td><a class="jump-link mono" data-jump="${esc(d.target)}">${esc(d.target)}</a></td>
          <td class="mono">${d.targetEntry}</td>
          <td class="mono">${esc(d.opcode)}</td>
          <td class="mono">${d.keys.length ? d.keys.join(', ') : '—'}</td>
          <td>${esc(d.character)}</td>
          <td>${esc(d.label || '—')}</td>
        </tr>`).join('')}</tbody></table>`;
    } else if (state.tab === 'cameras') {
      els.inspBody.innerHTML = room.cameras.length === 0 ? '<p>No cameras.</p>' : `<table class="data">
        <thead><tr><th>Cut</th><th>Floor</th><th>Pos (X, Y, Z)</th><th>Rot (deg)</th><th>Dist</th><th>Scroll</th><th>Provisional Fwd</th></tr></thead>
        <tbody>${room.cameras.map(c => `<tr>
          <td class="mono">C${c.index}${c.dummy ? ' (dummy)' : ''}</td>
          <td>${esc(c.floorLabel)}</td>
          <td class="mono">${fmtVec(c.pos)}</td>
          <td class="mono">${fmtVec(c.rotDeg)}</td>
          <td class="mono">${c.dist}</td>
          <td>${c.scrolling ? 'yes' : 'no'}</td>
          <td class="mono">${c.fwd ? fmtVec(c.fwd) : '—'}</td>
        </tr>`).join('')}</tbody></table>`;
    } else if (state.tab === 'pickups') {
      els.inspBody.innerHTML = room.pickups.length === 0 ? '<p>No pickups.</p>' : `<table class="data">
        <thead><tr><th>Id</th><th>Item</th><th>Qty</th><th>Pos (X, Y, Z)</th><th>OnFloor</th><th>Snap</th></tr></thead>
        <tbody>${room.pickups.map(p => `<tr>
          <td class="mono">P${p.id}${p.placeholder ? ' (placeholder)' : ''}</td>
          <td>${esc(p.itemName || '#' + p.item)}</td>
          <td class="mono">${p.amount}</td>
          <td class="mono">${fmtVec(p.pos)}</td>
          <td>${p.onFloor ? 'yes' : 'no'}</td>
          <td class="mono">${p.snapDistance ?? '—'}</td>
        </tr>`).join('')}</tbody></table>`;
    } else if (state.tab === 'enemies') {
      els.inspBody.innerHTML = room.enemies.length === 0 ? '<p>No enemies.</p>' : `<table class="data">
        <thead><tr><th>Id</th><th>Type</th><th>Pos (X, Y, Z)</th><th>EnemyFlag</th><th>ActFlag</th><th>DisplayFlag</th></tr></thead>
        <tbody>${room.enemies.map(e => `<tr>
          <td class="mono">M${e.id}</td>
          <td>${esc(e.typeName)}</td>
          <td class="mono">${fmtVec(e.pos)}</td>
          <td class="mono">${e.enemyFlag}</td>
          <td class="mono">${e.actFlag}</td>
          <td class="mono">${e.displayFlag}</td>
        </tr>`).join('')}</tbody></table>`;
    } else {
      const notes = room.notes.length ? room.notes.map(n => `<li>${esc(n)}</li>`).join('') : '<li>None</li>';
      const saveText = room.save ? `Save #${room.save.id} at ${fmtVec(room.save.pos)} (floor L${room.save.floorLevel ?? '?'}, snap ${room.save.snapDistance ?? '—'})` : 'None';
      const variantsText = room.variants.length
        ? room.variants.map(v => v.hasSceneArc ? `<a class="jump-link mono" data-jump="${esc(v.scene)}">${esc(v.scene)}</a> (flag ${v.flag})` : `${esc(v.scene)} (flag ${v.flag}, no arc)`).join(', ')
        : 'None';
      els.inspBody.innerHTML = `<div style="font-size:12px;line-height:1.6;">
        <div><strong>Tags:</strong> ${room.tags.length ? room.tags.map(esc).join(', ') : '—'}</div>
        <div><strong>Variants:</strong> ${variantsText}</div>
        <div><strong>Save Typewriter:</strong> <span class="mono">${esc(saveText)}</span></div>
        <div><strong>Notes:</strong><ul style="margin:4px 0 0 18px;padding:0;">${notes}</ul></div>
      </div>`;
    }
  }

  function renderGallery() {
    const list = filteredRooms();
    els.galleryGrid.innerHTML = list.map(r => `<div class="card" data-id="${esc(r.id)}">
      <img class="card-thumb" loading="lazy" src="${esc(r.svgFile)}" alt="${esc(r.id)}">
      <div class="card-body">
        <div class="card-head">
          <span class="room-code">${esc(r.id)}</span>
          ${r.base ? `<span class="badge badge-var">var of ${esc(r.base)}</span>` : ''}
        </div>
        <div class="room-name" title="${esc(r.name)}">${esc(r.name)}</div>
        <div class="card-stats">${r.floorLevels.length}F · ${r.entries.length} entries · ${r.doors.length} doors · ${r.pickups.length} pickups · ${r.enemies.length} enemies</div>
      </div>
    </div>`).join('');
  }

  function renderMain() {
    const isGallery = state.mode === 'gallery';
    els.modeDetail.classList.toggle('active', !isGallery);
    els.modeGallery.classList.toggle('active', isGallery);
    els.detailPane.classList.toggle('hidden', isGallery);
    els.galleryPane.classList.toggle('hidden', !isGallery);
    els.layersBar.classList.toggle('hidden', isGallery);

    if (isGallery) {
      els.toolbarTitle.textContent = `Gallery (${filteredRooms().length} rooms)`;
      els.toolbarLinks.innerHTML = '';
      els.openSvg.classList.add('hidden');
      renderGallery();
      return;
    }

    els.openSvg.classList.remove('hidden');
    const room = BY_ID.get(state.selectedId) || ROOMS[0];
    if (!room) return;
    state.selectedId = room.id;
    els.toolbarTitle.textContent = `${room.id} — ${room.name}`;
    els.openSvg.href = room.svgFile;
    els.openSvg.textContent = `Open ${room.id}.svg`;

    let linksHtml = '';
    if (room.base) {
      linksHtml += `<span class="badge badge-var">variant of <a class="jump-link" data-jump="${esc(room.base)}">${esc(room.base)}</a> (flag ${room.variantFlag ?? '?'})</span> `;
    } else if (room.variants.length) {
      linksHtml += room.variants.filter(v => v.hasSceneArc).map(v =>
        `<span class="badge"><a class="jump-link" data-jump="${esc(v.scene)}">${esc(v.scene)}</a> (f${v.flag})</span>`
      ).join(' ');
    }
    els.toolbarLinks.innerHTML = linksHtml;

    loadRoomVisual(room);
    renderInspector(room);
  }

  function selectRoom(id, pushHash = true) {
    if (!BY_ID.has(id)) return;
    state.selectedId = id;
    state.mode = 'detail';
    if (pushHash && location.hash !== `#room=${id}`) {
      history.replaceState(null, '', `#room=${id}`);
    }
    renderSidebar();
    renderMain();
  }

  function applyHash() {
    const m = /^#room=([a-z0-9]+)$/i.exec(location.hash || '');
    if (m && BY_ID.has(m[1].toLowerCase())) {
      state.selectedId = m[1].toLowerCase();
      state.mode = 'detail';
    }
  }

  // Event wiring
  els.searchBox.addEventListener('input', e => {
    state.search = e.target.value;
    renderSidebar();
    if (state.mode === 'gallery') renderGallery();
  });
  els.stageChips.addEventListener('click', e => {
    const el = e.target.closest('[data-stage]');
    if (!el) return;
    state.stage = el.dataset.stage;
    renderFilters();
    renderSidebar();
    if (state.mode === 'gallery') renderGallery();
  });
  els.flagChips.addEventListener('click', e => {
    const el = e.target.closest('[data-flag]');
    if (!el) return;
    const f = el.dataset.flag;
    if (state.flags.has(f)) state.flags.delete(f);
    else state.flags.add(f);
    renderFilters();
    renderSidebar();
    if (state.mode === 'gallery') renderGallery();
  });
  els.roomList.addEventListener('click', e => {
    const item = e.target.closest('.room-item');
    if (item) selectRoom(item.dataset.id);
  });
  els.galleryPane.addEventListener('click', e => {
    const card = e.target.closest('.card');
    if (card) selectRoom(card.dataset.id);
  });
  document.addEventListener('click', e => {
    const link = e.target.closest('[data-jump]');
    if (link) {
      e.preventDefault();
      selectRoom(link.dataset.jump);
    }
  });
  els.modeDetail.addEventListener('click', () => { state.mode = 'detail'; renderMain(); });
  els.modeGallery.addEventListener('click', () => { state.mode = 'gallery'; renderMain(); });

  els.zoomOut.addEventListener('click', () => { state.fit = false; state.zoom = Math.max(0.25, +(state.zoom / 1.25).toFixed(2)); applyZoom(); });
  els.zoomIn.addEventListener('click', () => { state.fit = false; state.zoom = Math.min(4.0, +(state.zoom * 1.25).toFixed(2)); applyZoom(); });
  els.zoomReset.addEventListener('click', () => { state.fit = false; state.zoom = 1; applyZoom(); });
  els.zoomFit.addEventListener('click', () => { state.fit = true; applyZoom(); });

  els.svgStage.addEventListener('wheel', e => {
    if (state.mode !== 'detail') return;
    e.preventDefault();
    if (state.fit) {
      const availW = Math.max(300, els.svgStage.clientWidth - 32);
      const availH = Math.max(240, els.svgStage.clientHeight - 32);
      state.zoom = Math.min(availW / state.naturalW, availH / state.naturalH);
      state.fit = false;
    }
    const factor = e.deltaY < 0 ? 1.15 : 1 / 1.15;
    state.zoom = Math.min(4.0, Math.max(0.25, +(state.zoom * factor).toFixed(2)));
    applyZoom();
  }, { passive: false });

  let pan = null;
  els.svgStage.addEventListener('mousedown', e => {
    if (e.button !== 0) return;
    pan = { x: e.clientX, y: e.clientY, sl: els.svgStage.scrollLeft, st: els.svgStage.scrollTop };
    els.svgStage.classList.add('panning');
  });
  window.addEventListener('mousemove', e => {
    if (!pan) return;
    els.svgStage.scrollLeft = pan.sl - (e.clientX - pan.x);
    els.svgStage.scrollTop = pan.st - (e.clientY - pan.y);
  });
  window.addEventListener('mouseup', () => {
    if (!pan) return;
    pan = null;
    els.svgStage.classList.remove('panning');
  });

  els.layersBar.addEventListener('change', e => {
    const cb = e.target.closest('input[data-layer]');
    if (!cb) return;
    state.layerVis[cb.dataset.layer] = cb.checked;
    applyLayerVisibility();
  });

  els.inspTabs.addEventListener('click', e => {
    const tab = e.target.closest('.insp-tab');
    if (!tab) return;
    state.tab = tab.dataset.tab;
    for (const btn of els.inspTabs.querySelectorAll('.insp-tab')) {
      btn.classList.toggle('active', btn.dataset.tab === state.tab);
    }
    const room = BY_ID.get(state.selectedId);
    if (room) renderInspector(room);
  });

  window.addEventListener('resize', () => { if (state.mode === 'detail' && state.fit) applyZoom(); });
  window.addEventListener('hashchange', () => { applyHash(); renderSidebar(); renderMain(); });

  applyHash();
  renderFilters();
  renderSidebar();
  renderMain();
})();
</script>
</body>
</html>
""";
}
