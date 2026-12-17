using System.Globalization;
using System.Net;
using System.Text;
using IntelOrca.Biohazard.BioRand.RE0.Doors;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;

namespace IntelOrca.Biohazard.BioRand.RE0.Mod;

/// <summary>
/// The HTML spoiler log: the key route, key placements and every location's item.
/// </summary>
public static class SpoilerLogHtml
{
    private const string Style = """
        :root { color-scheme: light dark; --fg: #1d1d1f; --bg: #fafafa; --muted: #6b6b70; --line: #d8d8dc; --head: #ececf0; --key: #8a5a00; }
        @media (prefers-color-scheme: dark) { :root { --fg: #e6e6e9; --bg: #17171a; --muted: #9a9aa2; --line: #34343a; --head: #232328; --key: #f0b54a; } }
        body { font: 14px/1.45 system-ui, sans-serif; color: var(--fg); background: var(--bg); margin: 0 auto; padding: 16px; max-width: 980px; }
        h1 { font-size: 1.5em; margin: 0 0 4px; }
        h2 { font-size: 1.15em; margin: 28px 0 8px; border-bottom: 1px solid var(--line); padding-bottom: 4px; }
        .meta { color: var(--muted); margin: 0; }
        table { border-collapse: collapse; width: 100%; }
        th, td { text-align: left; padding: 3px 8px; border-bottom: 1px solid var(--line); vertical-align: top; }
        th { background: var(--head); font-weight: 600; }
        td.n { text-align: right; font-variant-numeric: tabular-nums; }
        tr.room th { background: transparent; padding-top: 14px; font-size: 1.02em; }
        .key { color: var(--key); font-weight: 600; }
        .tag { color: var(--muted); font-size: 0.9em; }
        .empty { color: var(--muted); font-style: italic; }
        ol { padding-left: 2.2em; }
        """;

    public static string Create(Map map, int seed, Re0Generation generation, string version)
    {
        var sb = new StringBuilder();
        sb.AppendLine("<!DOCTYPE html>");
        sb.AppendLine("<html lang=\"en\"><head><meta charset=\"utf-8\">");
        sb.AppendLine("<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">");
        sb.AppendLine($"<title>BioRand RE0 seed {seed}</title>");
        sb.AppendLine($"<style>{Style}</style></head><body>");
        sb.AppendLine($"<h1>BioRand RE0 spoiler log</h1>");
        sb.AppendLine($"<p class=\"meta\">Seed {seed} · Normal difficulty" + (string.IsNullOrEmpty(version) ? "" : $" · build {E(version)}") + "</p>");

        // Doors (only with door randomization on)
        if (generation.DoorResult is DoorRandomizerResult doors)
        {
            sb.AppendLine("<h2>Rooms</h2>");
            sb.AppendLine($"<p>Start: {E(GetRoomLabel(map, doors.Start.Room))}, entry {doors.Start.Entry}. {doors.Rooms.Length} rooms: {E(string.Join(", ", doors.Rooms))}.</p>");
            if (doors.Start.PartnerJoin is var (joinRoom, joinEntry))
                sb.AppendLine($"<p>Mode: Solo. Rebecca plays alone; Billy joins at {E(GetRoomLabel(map, joinRoom))}, entry {joinEntry}.</p>");

            sb.AppendLine("<h2>Doors</h2>");
            sb.AppendLine("<p class=\"meta\">Doors that lead somewhere new, and sealed doors (\"It is locked.\"). Every other door is vanilla.</p>");
            if (doors.Changes.IsEmpty)
            {
                sb.AppendLine("<p class=\"empty\">No door changes.</p>");
            }
            else
            {
                sb.AppendLine("<table><thead><tr><th>Room</th><th class=\"n\">Door</th><th>Vanilla target</th><th>Now leads to</th></tr></thead><tbody>");
                foreach (var change in doors.Changes)
                {
                    sb.AppendLine($"<tr><td>{E(GetRoomLabel(map, change.Room))}</td><td class=\"n\">{change.DoorId}</td><td>{E(GetRoomLabel(map, change.OldTarget))}</td><td>{(change.NewTarget is string target ? $"{E(GetRoomLabel(map, target))}, entry {change.NewTargetEntry}" : "<span class=\"empty\">sealed</span>")}</td></tr>");
                }
                sb.AppendLine("</tbody></table>");
            }
        }

        // Route
        sb.AppendLine("<h2>Route</h2>");
        sb.AppendLine("<p class=\"meta\">Key items in the order the route needs them.</p>");
        if (generation.Keys.RouteOrder.IsEmpty)
        {
            // Keys off (biorand/re0#161): every key is at its vanilla location, so there is no route.
            sb.AppendLine(generation.Keys.Placements.IsEmpty
                ? "<p class=\"empty\">No key items.</p>"
                : "<p class=\"empty\">Keys are not randomized: every key is at its vanilla location.</p>");
        }
        else
        {
            sb.AppendLine("<ol>");
            foreach (var placement in generation.Keys.RouteOrder)
                sb.AppendLine($"<li><span class=\"key\">{E(GetItemName(map, placement))}</span> at {E(GetLocationLabel(map, placement))}</li>");
            sb.AppendLine("</ol>");
        }

        // Key placements
        sb.AppendLine("<h2>Key placements</h2>");
        sb.AppendLine("<table><thead><tr><th>Key item</th><th>Location</th><th>Vanilla item there</th></tr></thead><tbody>");
        foreach (var placement in generation.Keys.Placements.OrderBy(x => GetItemName(map, x), StringComparer.Ordinal).ThenBy(x => x.Location, StringComparer.Ordinal))
        {
            var location = GetLocation(map, placement);
            sb.AppendLine($"<tr><td class=\"key\">{E(GetItemName(map, placement))}</td><td>{E(GetLocationLabel(map, placement))}</td><td>{E(GetVanillaName(map, location))}</td></tr>");
        }
        sb.AppendLine("</tbody></table>");

        // Every location
        sb.AppendLine("<h2>All locations</h2>");
        sb.AppendLine("<table><thead><tr><th>Location</th><th>Item</th><th class=\"n\">Count</th><th>Vanilla</th><th>Notes</th></tr></thead><tbody>");
        var byLocation = generation.Placements.ToDictionary(x => x.Location, StringComparer.Ordinal);
        foreach (var room in map.Rooms.Values)
        {
            // Rooms left out of the seed by the door randomizer keep their vanilla items.
            if (room.Items.Length == 0 || generation.Map.GetRoom(room.Key) == null)
                continue;
            sb.AppendLine($"<tr class=\"room\"><th colspan=\"5\">{E(room.Label + GetSideSuffix(map, room))}</th></tr>");
            foreach (var location in room.Items.OrderBy(x => x.Id))
            {
                byLocation.TryGetValue(location.GetLocationId(room), out var placement);
                var item = placement is null || placement.IsEmpty
                    ? "<span class=\"empty\">(empty)</span>"
                    : placement.IsKey
                        ? $"<span class=\"key\">{E(GetItemDefinitionName(map, placement.ItemId))}</span>"
                        : E(GetItemDefinitionName(map, placement.ItemId));
                var count = placement is null || placement.IsEmpty ? "" : placement.Count.ToString(System.Globalization.CultureInfo.InvariantCulture);
                var notes = new List<string>();
                if (location.Fixed)
                    notes.Add("fixed");
                if (location.Optional)
                    notes.Add("optional");
                if (location.Id >= 100)
                    notes.Add("script");
                if (location.Name is string name)
                    notes.Add(name);
                sb.AppendLine($"<tr><td>{E(location.GetLocationId(room))}</td><td>{item}</td><td class=\"n\">{count}</td><td>{E(GetVanillaName(map, location))}</td><td class=\"tag\">{E(string.Join(", ", notes))}</td></tr>");
            }
        }
        sb.AppendLine("</tbody></table>");

        // Enemies
        sb.AppendLine("<h2>Enemies</h2>");
        if (generation.Enemies.IsEmpty)
        {
            sb.AppendLine("<p class=\"empty\">No enemy changes.</p>");
        }
        else
        {
            sb.AppendLine("<table><thead><tr><th>Room</th><th class=\"n\">Record</th><th>Vanilla</th><th>Now</th></tr></thead><tbody>");
            foreach (var edit in generation.Enemies.OrderBy(x => x.RoomId).ThenBy(x => x.EntryIndex))
            {
                var room = map.GetRoom(edit.Room) ?? map.Rooms.Values.FirstOrDefault(x => x.GameId == edit.Room);
                var label = room?.Name is string roomName ? $"{edit.Room} ({roomName})" : edit.Room;
                sb.AppendLine($"<tr><td>{E(label)}</td><td class=\"n\">{edit.EntryIndex}</td><td>{E(EnemyTypes.GetName(edit.OldType))}</td><td>{E(EnemyTypes.GetName(edit.NewType))}</td></tr>");
            }
            sb.AppendLine("</tbody></table>");
        }
        // Enemy Count (only when it is on)
        if (!generation.EnemyCount.IsEmpty)
        {
            var count = generation.EnemyCount;
            sb.AppendLine("<h2>Enemy Count</h2>");
            sb.AppendLine($"<p>{count.Added.Length} enemies added, {count.Removed.Length} removed.</p>");
            sb.AppendLine("<table><thead><tr><th>Room</th><th class=\"n\">Record</th><th>Change</th><th>Enemy</th><th>Position</th></tr></thead><tbody>");
            var rows = count.Removed.Select(x => (x.RoomId, x.Room, x.EntryIndex, Change: "removed", x.Type, Position: ""))
                .Concat(count.Added.Select(x => (x.RoomId, x.Room, x.EntryIndex, Change: "added", x.Type,
                    Position: string.Create(System.Globalization.CultureInfo.InvariantCulture, $"{x.Position.X:0}, {x.Position.Y:0}, {x.Position.Z:0}"))))
                .OrderBy(x => x.RoomId)
                .ThenBy(x => x.EntryIndex);
            foreach (var row in rows)
            {
                var room = map.GetRoom(row.Room) ?? map.Rooms.Values.FirstOrDefault(x => x.GameId == row.Room);
                var label = room?.Name is string roomName ? $"{row.Room} ({roomName})" : row.Room;
                sb.AppendLine($"<tr><td>{E(label)}</td><td class=\"n\">{row.EntryIndex}</td><td>{row.Change}</td><td>{E(EnemyTypes.GetName(row.Type))}</td><td>{row.Position}</td></tr>");
            }
            sb.AppendLine("</tbody></table>");
        }
        // Health (only when custom enemy or boss HP is on)
        if (generation.Health is { IsEmpty: false } health)
        {
            sb.AppendLine("<h2>Health</h2>");
            sb.AppendLine("<p class=\"meta\">Normal difficulty baseline (scaled 0.4x Easy, 1.2x Hard in game).</p>");
            sb.AppendLine("<table><thead><tr><th>Target</th><th class=\"n\">HP</th><th class=\"n\">Configured range</th></tr></thead><tbody>");
            AppendHealthRows(sb, "Enemies", health.Entries.Where(x => !x.IsBoss));
            AppendHealthRows(sb, "Bosses", health.Entries.Where(x => x.IsBoss));
            sb.AppendLine("</tbody></table>");
        }
        sb.AppendLine("</body></html>");
        // LF on every platform, whatever line endings this file (Style) was checked out with, so a
        // seed's files are the same on every machine.
        return sb.ToString().ReplaceLineEndings("\n");
    }

    private static void AppendHealthRows(StringBuilder sb, string heading, IEnumerable<EnemyHealthEntry> entries)
    {
        var list = entries.ToArray();
        if (list.Length == 0)
            return;

        sb.AppendLine($"<tr class=\"room\"><th colspan=\"3\">{E(heading)}</th></tr>");
        foreach (var entry in list)
        {
            var hpText = entry.IsBoss
                ? entry.SingleRolled.ToString(CultureInfo.InvariantCulture)
                : entry.MinRolled == entry.MaxRolled
                    ? entry.MinRolled.ToString(CultureInfo.InvariantCulture)
                    : string.Create(CultureInfo.InvariantCulture, $"{entry.MinRolled}–{entry.MaxRolled} (avg {entry.MeanRolled:0.0})");
            var rangeText = $"{entry.ConfiguredMin}–{entry.ConfiguredMax}";
            sb.AppendLine($"<tr><td>{E(entry.Target.Name)}</td><td class=\"n\">{E(hpText)}</td><td class=\"n\">{E(rangeText)}</td></tr>");
        }
    }

    private static string E(string s) => WebUtility.HtmlEncode(s);

    private static string GetRoomLabel(Map map, string key) => map.GetRoom(key)?.Label ?? key;

    private static MapItemLocation? GetLocation(Map map, ItemPlacement placement) =>
        map.GetRoom(placement.Room)?.Items.FirstOrDefault(x => x.Id == placement.LocationId);

    private static string GetLocationLabel(Map map, ItemPlacement placement)
    {
        var room = map.GetRoom(placement.Room);
        if (room is null)
            return placement.Location;
        var name = GetLocation(map, placement)?.Name;
        return $"{room.Label} / {placement.LocationId}" + (name is null ? "" : $" ({name})") + GetSideSuffix(map, room);
    }

    private static string GetItemName(Map map, ItemPlacement placement)
    {
        if (placement.IsEmpty)
            return "(empty)";
        var name = GetItemDefinitionName(map, placement.ItemId);
        return placement.Count > 1 ? $"{name} x{placement.Count}" : name;
    }

    private static string GetItemDefinitionName(Map map, int itemId) => map.GetItem(itemId)?.Name ?? $"item {itemId}";

    private static string GetVanillaName(Map map, MapItemLocation? location)
    {
        if (location?.Item is not int itemId || itemId == 0)
            return "";
        var name = GetItemDefinitionName(map, itemId);
        return location.Count is int count and > 1 ? $"{name} x{count}" : name;
    }

    private static string GetSideSuffix(Map map, MapRoom room)
    {
        if (map.GetSplitSide(room) is SplitSide side)
            return $" [{side.Character} only, split {side.Split}]";
        if (room.Character != null)
            return $" [{room.Character} only]";
        return "";
    }
}
