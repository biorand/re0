using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;
using IntelOrca.Biohazard.Mt.Arrange;

namespace IntelOrca.Biohazard.BioRand.RE0.Mod;

public static class SpoilerJson
{
    public const int FormatVersion = 1;

    public static string Create(Map map, int seed, Re0Generation generation, string version, IReadOnlyCollection<string>? removedEnemyRooms = null)
    {
        removedEnemyRooms ??= [];
        var byLocation = generation.Placements.ToDictionary(x => x.Location, StringComparer.Ordinal);
        var items = new JsonArray();
        foreach (var room in map.Rooms.Values)
        {
            if (generation.Map.GetRoom(room.Key) == null)
                continue;
            foreach (var location in room.Items.OrderBy(x => x.Id))
            {
                var locationId = location.GetLocationId(room);
                byLocation.TryGetValue(locationId, out var placement);
                var empty = placement is null || placement.IsEmpty;
                items.Add(new JsonObject
                {
                    ["location"] = locationId,
                    ["room"] = room.GameId,
                    ["index"] = location.Id,
                    ["script"] = location.Id >= 100,
                    ["fixed"] = location.Fixed,
                    ["key"] = placement?.IsKey ?? false,
                    ["empty"] = empty,
                    ["item"] = empty ? 0 : placement!.ItemId,
                    ["count"] = empty ? 0 : placement!.Count,
                    ["name"] = empty ? null : map.GetItem(placement!.ItemId)?.Name,
                    ["vanillaItem"] = location.Item,
                    ["vanillaCount"] = location.Count,
                });
            }
        }

        var enemies = new JsonArray();
        foreach (var edit in generation.Enemies.OrderBy(x => x.RoomId).ThenBy(x => x.EntryIndex))
        {
            if (removedEnemyRooms.Contains(edit.Room, StringComparer.OrdinalIgnoreCase))
                continue;
            enemies.Add(new JsonObject
            {
                ["room"] = edit.Room,
                ["index"] = edit.EntryIndex,
                ["oldType"] = edit.OldType,
                ["newType"] = edit.NewType,
                ["oldState"] = edit.OldState,
                ["newState"] = edit.NewState,
                ["oldParam"] = edit.OldParam,
                ["newParam"] = edit.NewParam,
                ["name"] = EnemyTypes.GetName(edit.NewType),
            });
        }

        var doors = new JsonArray();
        foreach (var change in generation.Doors.OrderBy(x => x.Room, StringComparer.Ordinal).ThenBy(x => x.DoorId))
        {
            doors.Add(new JsonObject
            {
                ["room"] = change.ScriptRoom,
                ["door"] = change.DoorId,
                ["oldTarget"] = RoomIds.GetCode(change.OldTargetRoomId),
                ["oldTargetEntry"] = change.OldTargetEntry,
                ["newTarget"] = change.IsSealed ? null : RoomIds.GetCode(change.NewTargetRoomId),
                ["newTargetEntry"] = change.IsSealed ? null : change.NewTargetEntry,
                ["sealed"] = change.IsSealed,
                ["offsets"] = new JsonArray([.. change.Offsets.Select(x => JsonValue.Create(x))]),
            });
        }

        var json = new JsonObject
        {
            ["format"] = FormatVersion,
            ["seed"] = seed,
            ["version"] = version,
            ["table"] = LocTbl.Normal,
            ["items"] = items,
            ["enemies"] = enemies,
            ["doors"] = doors,
            ["removedEnemyRooms"] = new JsonArray([.. removedEnemyRooms.Select(x => JsonValue.Create(x))]),
        };
        if (generation.DoorResult is { } doorResult)
        {
            json["start"] = new JsonObject { ["room"] = doorResult.Start.Room, ["entry"] = doorResult.Start.Entry };
            json["rooms"] = new JsonArray([.. doorResult.Rooms.Select(x => JsonValue.Create(x))]);
        }
        if (!generation.EnemyCount.IsEmpty)
            json["enemyCount"] = CreateEnemyCount(generation.EnemyCount, generation.TypeEdits, removedEnemyRooms);
        if (generation.Health is { IsEmpty: false } health)
        {
            var healthEntries = new JsonArray();
            foreach (var entry in health.Entries)
            {
                var item = new JsonObject
                {
                    ["key"] = entry.Target.Key,
                    ["name"] = entry.Target.Name,
                    ["boss"] = entry.IsBoss,
                    ["emTblNo"] = entry.Target.EmTblNo,
                    ["address"] = $"0x{entry.Target.TableAddress:X8}",
                    ["tiers"] = entry.Target.TierCount,
                    ["configuredMin"] = entry.ConfiguredMin,
                    ["configuredMax"] = entry.ConfiguredMax,
                    ["min"] = entry.MinRolled,
                    ["max"] = entry.MaxRolled,
                };
                if (entry.IsBoss)
                    item["hp"] = entry.SingleRolled;
                else
                    item["slots"] = new JsonArray([.. entry.RolledSlots.Select(x => JsonValue.Create((int)x))]);
                healthEntries.Add(item);
            }
            json["health"] = new JsonObject
            {
                ["enemies"] = health.RandomizeEnemies,
                ["bosses"] = health.RandomizeBosses,
                ["entries"] = healthEntries,
            };
        }
        return json.ToJsonString(new JsonSerializerOptions { WriteIndented = true });
    }

    private static JsonObject CreateEnemyCount(EnemyCountResult count, IEnumerable<EnemyEdit> typeEdits, IReadOnlyCollection<string> removedEnemyRooms)
    {
        var editsByRecord = typeEdits.ToDictionary(x => (x.RoomId, x.EntryIndex));
        var removed = new JsonArray();
        foreach (var removal in count.Removed)
        {
            if (removedEnemyRooms.Contains(removal.Room, StringComparer.OrdinalIgnoreCase))
                continue;
            var item = new JsonObject
            {
                ["room"] = removal.Room,
                ["index"] = removal.EntryIndex,
                ["oldType"] = removal.Type,
                ["oldState"] = removal.State,
                ["oldParam"] = removal.Param,
                ["name"] = EnemyTypes.GetName(removal.Type),
            };
            // The removal is Normal only. Without easyHard, Easy and Hard keep the vanilla enemy.
            if (editsByRecord.TryGetValue((removal.RoomId, removal.EntryIndex), out var edit))
            {
                item["easyHard"] = new JsonObject
                {
                    ["newType"] = edit.NewType,
                    ["newState"] = edit.NewState,
                    ["newParam"] = edit.NewParam,
                    ["name"] = EnemyTypes.GetName(edit.NewType),
                };
            }
            removed.Add(item);
        }
        var added = new JsonArray();
        foreach (var addition in count.Added)
        {
            if (removedEnemyRooms.Contains(addition.Room, StringComparer.OrdinalIgnoreCase))
                continue;
            added.Add(new JsonObject
            {
                ["room"] = addition.Room,
                ["index"] = addition.EntryIndex,
                ["type"] = addition.Type,
                ["state"] = addition.State,
                ["param"] = addition.Param,
                ["pos"] = new JsonArray(addition.Position.X, addition.Position.Y, addition.Position.Z),
                ["rotY"] = addition.RotationY,
                ["name"] = EnemyTypes.GetName(addition.Type),
            });
        }
        return new JsonObject { ["removed"] = removed, ["added"] = added };
    }

    public static byte[] CreateBytes(Map map, int seed, Re0Generation generation, string version, IReadOnlyCollection<string>? removedEnemyRooms = null) =>
        Encoding.UTF8.GetBytes(Create(map, seed, generation, version, removedEnemyRooms));
}
