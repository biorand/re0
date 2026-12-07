using IntelOrca.Biohazard.BioRand.RE0.Doors;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>
/// Graph checks for door randomizer layouts that do not depend on key placement, written
/// independently of the randomizer: each layout is the vanilla map plus the door changes.
/// </summary>
[Collection(SeedTestCollection.Name)]
public sealed class DoorSoundnessTests
{
    private const int SeedCount = 500;

    private static readonly Map RealMap = Map.LoadEmbedded();

    private static DoorRandomizerOptions Options(DoorMode mode, int seed) => new() { Enabled = true, Mode = mode, RoomFraction = seed % 4 / 3.0 };

    private static string[] GetSegmentStarts(DoorMode mode) =>
        [.. DoorNodes.Create(RealMap, DoorTable.LoadEmbedded(), mode).Segments.Select(x => x.StartRoom)];

    /// <summary>
    /// With every key, a room that can be reached from a segment start can still get back to that
    /// start, unless it could not in vanilla either. So shuffled doors never strand the player behind a
    /// one-way door.
    /// </summary>
    [Theory]
    [InlineData(DoorMode.Coop)]
    [InlineData(DoorMode.Solo)]
    public void Seeds_NoNewOneWayTraps(DoorMode mode)
    {
        var starts = GetSegmentStarts(mode);
        var vanilla = starts.ToDictionary(x => x, x => GetTraps(RealMap, x, null));
        SeedParallel.For(SeedCount, seed =>
        {
            var doors = new DoorRandomizer().Randomize(RealMap, Options(mode, seed), new Rng(seed));
            var targets = doors.Changes.ToDictionary(x => (x.Room, x.DoorId), x => x.NewTarget);
            foreach (var start in starts)
            {
                var traps = GetTraps(RealMap, start, targets);
                traps.ExceptWith(vanilla[start]);
                Assert.True(traps.Count == 0, $"Seed {seed} ({mode}): from {start}, no way back from {string.Join(", ", traps)}.\n{string.Join("\n", doors.Changes)}");
            }
        });
    }

    /// <summary>
    /// In solo mode, every room a changed door is in, used to lead to or now leads to can be reached
    /// by Rebecca without Billy: no <c>character(billy)</c> edge and no room only Billy can be in.
    /// </summary>
    [Fact]
    public void Solo_ChangedRoomsReachableAsRebecca()
    {
        SeedParallel.For(SeedCount, seed =>
        {
            var doors = new DoorRandomizer().Randomize(RealMap, Options(DoorMode.Solo, seed), new Rng(seed));
            var targets = doors.Changes.ToDictionary(x => (x.Room, x.DoorId), x => x.NewTarget);
            var vanilla = GetRebeccaRooms(RealMap, null);
            var randomized = GetRebeccaRooms(RealMap, targets);
            foreach (var change in doors.Changes.Where(x => !x.IsSealed))
            {
                // The old target may be left out of the seed; it was Rebecca's in vanilla.
                Assert.True(vanilla.Contains(change.OldTarget), $"Seed {seed}: {change} uses {change.OldTarget}, which Rebecca can not reach alone in vanilla.");
                foreach (var room in new[] { change.Room, change.NewTarget! })
                {
                    Assert.True(vanilla.Contains(room), $"Seed {seed}: {change} uses {room}, which Rebecca can not reach alone in vanilla.");
                    Assert.True(randomized.Contains(room), $"Seed {seed}: {change} uses {room}, which Rebecca can not reach alone in this layout.");
                }
            }
        });
    }

    private static string? Target(MapRoom room, MapDoor door, IReadOnlyDictionary<(string, int), string?>? targets) =>
        door.Id is int id && targets != null && targets.TryGetValue((room.Key, id), out var t) ? t : door.Target;

    /// <summary>
    /// Walkable edges with every key: everything except blocked, locked (from this side) and
    /// no-return doors. Plain doors also lead back from their target, and so do doors unlocked or
    /// unblocked from this side once they are open.
    /// </summary>
    private static Dictionary<string, HashSet<string>> GetEdges(Map map, IReadOnlyDictionary<(string, int), string?>? targets)
    {
        var edges = map.Rooms.Keys.ToDictionary(x => x, _ => new HashSet<string>());
        foreach (var room in map.Rooms.Values)
        {
            foreach (var door in room.Doors)
            {
                if (door.Kind is DoorKinds.Blocked or DoorKinds.Locked or DoorKinds.NoReturn)
                    continue;
                if (Target(room, door, targets) is not string target || !edges.ContainsKey(target))
                    continue;
                edges[room.Key].Add(target);
                if ((door.Kind is null or DoorKinds.Unlock or DoorKinds.Unblock) && !HasPlainDoorBack(map, target, room.Key, targets))
                    edges[target].Add(room.Key);
            }
        }
        return edges;
    }

    /// <summary>
    /// Whether <paramref name="room"/> has its own plain door to <paramref name="target"/>, in vanilla
    /// or now. A plain door listed on one side only can also be walked from its target.
    /// </summary>
    private static bool HasPlainDoorBack(Map map, string room, string target, IReadOnlyDictionary<(string, int), string?>? targets)
    {
        var r = map.GetRoom(room)!;
        return r.Doors.Any(x => x.Kind == null && (x.Target == target || Target(r, x, targets) == target));
    }

    private static HashSet<string> Reach(Dictionary<string, HashSet<string>> edges, string start)
    {
        var visited = new HashSet<string>();
        var queue = new Queue<string>([start]);
        while (queue.TryDequeue(out var key))
        {
            if (visited.Add(key))
            {
                foreach (var next in edges[key])
                    queue.Enqueue(next);
            }
        }
        return visited;
    }

    /// <summary>
    /// Rooms reachable from <paramref name="start"/> (without no-return doors) that can not get back to it.
    /// </summary>
    private static HashSet<string> GetTraps(Map map, string start, IReadOnlyDictionary<(string, int), string?>? targets)
    {
        var edges = GetEdges(map, targets);
        var reverse = edges.Keys.ToDictionary(x => x, _ => new HashSet<string>());
        foreach (var (from, tos) in edges)
        {
            foreach (var to in tos)
                reverse[to].Add(from);
        }
        var forward = Reach(edges, start);
        forward.ExceptWith(Reach(reverse, start));
        return forward;
    }

    /// <summary>
    /// Rooms Rebecca can reach on her own from the start of a story segment, through any door except
    /// blocked and locked ones (no-return doors included) and into her side of each split, never
    /// through an edge that needs Billy or into a room only Billy can be in. Segment starts are used
    /// rather than the begin room because the story itself needs Billy at fixed points (e.g. leaving
    /// the train), which door randomization does not change.
    /// </summary>
    private static HashSet<string> GetRebeccaRooms(Map map, IReadOnlyDictionary<(string, int), string?>? targets)
    {
        bool IsBillyRoom(MapRoom room) =>
            room.Character == Characters.Billy || (map.GetSplitSide(room) is SplitSide side && side.Character == Characters.Billy);

        var edges = map.Rooms.Keys.ToDictionary(x => x, _ => new HashSet<string>());
        foreach (var room in map.Rooms.Values)
        {
            foreach (var door in room.Doors)
            {
                if (door.Kind is DoorKinds.Blocked or DoorKinds.Locked)
                    continue;
                if (door.Requirements.Any(r => r.Kind == MapRequirementKind.Character && r.Value != Characters.Rebecca))
                    continue;
                if (Target(room, door, targets) is not string target || !edges.ContainsKey(target))
                    continue;
                edges[room.Key].Add(target);
                if (door.Kind == null && !HasPlainDoorBack(map, target, room.Key, targets))
                    edges[target].Add(room.Key);
            }
        }
        foreach (var split in map.Splits.Values)
        {
            if (split.Sides.TryGetValue(Characters.Rebecca, out var side))
                edges[split.From].Add(side.Begin);
        }

        var visited = new HashSet<string>();
        var queue = new Queue<string>(GetSegmentStarts(DoorMode.Coop));
        while (queue.TryDequeue(out var key))
        {
            if (IsBillyRoom(map.GetRoom(key)!) || !visited.Add(key))
                continue;
            foreach (var next in edges[key])
                queue.Enqueue(next);
        }
        return visited;
    }
}
