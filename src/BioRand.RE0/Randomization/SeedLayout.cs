using System.Collections.Immutable;
using System.Text.Json;
using IntelOrca.Biohazard.BioRand.RE0.Doors;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;

namespace IntelOrca.Biohazard.BioRand.RE0.Randomization;

/// <summary>
/// What a playthrough of a seed needs: the seed's map (its rooms and door targets), where it starts,
/// and the item placements. Built from a spoiler JSON (<see cref="Mod.SpoilerJson"/>) or from a seed.
/// </summary>
public sealed record SeedLayout(
    Map Map,
    string StartRoom,
    int StartEntry,
    ImmutableArray<ItemPlacement> Placements,
    ImmutableArray<SeedDoorTarget> Doors)
{
    public PlaythroughResult Play() => PlaythroughChecker.RunDetailed(Map, Placements);

    /// <summary>
    /// Rebuilds the seed's map from the spoiler: the vanilla map, the rooms in the seed, the start room
    /// and the door changes. A randomizable door side of a seed room that the spoiler does not list is
    /// connected to its vanilla target (see <see cref="DoorRandomizer.BuildSeedMap"/>).
    /// </summary>
    public static SeedLayout FromSpoiler(string spoilerJson, Map vanilla, DoorTable? table = null)
    {
        using var doc = JsonDocument.Parse(spoilerJson);
        var root = doc.RootElement;
        var placements = ReadPlacements(root);
        if (!root.TryGetProperty("rooms", out var roomsJson) || !root.TryGetProperty("start", out var startJson))
        {
            var begin = vanilla.BeginRoom ?? throw new MapException("The map has no begin room.");
            return new SeedLayout(vanilla, begin.Key, 0, placements, []);
        }

        var rooms = roomsJson.EnumerateArray().Select(x => x.GetString()!).ToHashSet(StringComparer.Ordinal);
        var startRoom = startJson.GetProperty("room").GetString()!;
        var startEntry = startJson.GetProperty("entry").GetInt32();
        var pool = DoorRules.GetPool(vanilla, table ?? DoorTable.LoadEmbedded());
        var keyByCode = pool.Rooms.ToDictionary(x => x.GameId, x => x.Key, StringComparer.OrdinalIgnoreCase);
        var changes = new Dictionary<(string Room, int Door), string?>();
        var targets = ImmutableArray.CreateBuilder<SeedDoorTarget>();
        if (root.TryGetProperty("doors", out var doorsJson))
        {
            foreach (var d in doorsJson.EnumerateArray())
            {
                var room = d.GetProperty("room").GetString()!;
                var door = d.GetProperty("door").GetInt32();
                var sealedDoor = d.TryGetProperty("sealed", out var s) && s.ValueKind == JsonValueKind.True;
                string? target = null;
                if (!sealedDoor)
                {
                    var code = d.GetProperty("newTarget").GetString()!;
                    target = keyByCode.TryGetValue(code, out var key)
                        ? key
                        : throw new MapException($"Spoiler door {room}/{door} leads to {code}, which is not a door randomizer room.");
                }
                changes[(keyByCode.GetValueOrDefault(room, room), door)] = target;
                targets.Add(new SeedDoorTarget(room, door,
                    sealedDoor ? null : d.GetProperty("newTarget").GetString(),
                    sealedDoor ? null : d.GetProperty("newTargetEntry").GetInt32()));
            }
        }

        var seedDoors = pool.Slots.Values
            .Where(x => rooms.Contains(x.Room.Key))
            .OrderBy(x => x.Room.Key, StringComparer.Ordinal)
            .ThenBy(x => x.DoorId)
            .Select(x => new DoorRandomizer.SeedDoor(
                x.Room.Key,
                x.DoorId,
                x.Door.Target,
                changes.TryGetValue((x.Room.Key, x.DoorId), out var target) ? target : x.Door.Target))
            .ToList();
        // Solo (biorand/re0#164): the room where the partner joins.
        var partnerJoinRoom = root.TryGetProperty("partnerJoin", out var joinJson)
            ? joinJson.GetProperty("room").GetString()
            : null;
        var map = DoorRandomizer.BuildSeedMap(vanilla, rooms, startRoom, seedDoors, partnerJoinRoom);
        return new SeedLayout(map, startRoom, startEntry, placements, targets.ToImmutable());
    }

    /// <summary>
    /// The layout of a seed generated with <paramref name="doors"/> (the door and key stages of
    /// <see cref="Re0Generator.Generate"/>).
    /// </summary>
    public static SeedLayout FromSeed(Map vanilla, DoorRandomizerOptions doors, int seed)
    {
        if (doors.Enabled)
        {
            var (layout, keys) = Re0Generator.RandomizeDoorsAndKeys(vanilla, doors, seed);
            var targets = layout.Changes.Select(x => new SeedDoorTarget(x.ScriptRoom, x.DoorId,
                x.IsSealed ? null : RoomIds.GetCode(x.NewTargetRoomId), x.IsSealed ? null : x.NewTargetEntry));
            return new SeedLayout(layout.Map, layout.Start.Room, layout.Start.Entry, keys.Placements, [.. targets]);
        }
        var vanillaKeys = new KeyRandomizer().Randomize(vanilla, Re0Generator.CreateRng(seed, "key"));
        return new SeedLayout(vanilla, vanilla.BeginRoom!.Key, 0, vanillaKeys.Placements, []);
    }

    private static ImmutableArray<ItemPlacement> ReadPlacements(JsonElement root)
    {
        if (!root.TryGetProperty("items", out var items))
            return [];
        var result = ImmutableArray.CreateBuilder<ItemPlacement>();
        foreach (var x in items.EnumerateArray())
        {
            if (x.TryGetProperty("empty", out var empty) && empty.ValueKind == JsonValueKind.True)
                continue;
            var location = x.GetProperty("location").GetString()!;
            var slash = location.LastIndexOf('/');
            result.Add(new ItemPlacement(
                location,
                location[..slash],
                x.GetProperty("index").GetInt32(),
                x.GetProperty("item").GetInt32(),
                x.GetProperty("count").GetInt32(),
                x.TryGetProperty("key", out var key) && key.ValueKind == JsonValueKind.True));
        }
        return result.ToImmutable();
    }
}

/// <summary>
/// A door whose script target changed in the seed: the room's scene code, the door id, and the new
/// target scene code and entry, or null for a sealed door.
/// </summary>
public sealed record SeedDoorTarget(string Room, int DoorId, string? Target, int? Entry)
{
    public bool IsSealed => Target is null;
}
