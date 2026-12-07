using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>
/// Plays through a map with a set of placements, independently of the route
/// solver, to check a seed can be completed.
/// </summary>
/// <remarks>
/// Rules:
/// <list type="bullet">
/// <item>Keys found while together can be used anywhere together.</item>
/// <item>During a split, a character can only use keys found on their own side of
/// that split (worst case: anything found earlier may be held by the partner).</item>
/// <item>Keys found on a split side can be used together once the partners rejoin.</item>
/// <item>A no-return door or split leaves every room behind.</item>
/// <item>A key at a location with <see cref="MapItemLocation.AllowedKeys"/> that are not
/// met (e.g. it does not fit the dumbwaiter) can not be taken out of the room.</item>
/// </list>
/// </remarks>
internal sealed class PlaythroughChecker
{
    private readonly Map _map;
    private readonly Dictionary<string, ItemPlacement> _placements;
    private readonly HashSet<string> _reached = [];
    private readonly HashSet<string> _everReached = [];
    private readonly HashSet<string> _flags = [];
    private readonly HashSet<string> _collected = [];
    private readonly HashSet<string> _exitsTaken = [];
    private readonly List<(int ItemId, int Count, SplitSide? Side)> _keys = [];
    private readonly Dictionary<int, int> _consumed = [];

    public List<string> Log { get; } = [];

    private PlaythroughChecker(Map map, IEnumerable<ItemPlacement> placements)
    {
        _map = map;
        _placements = placements.ToDictionary(x => x.Location);
    }

    public static (bool Completed, List<string> Log) Run(Map map, IEnumerable<ItemPlacement> placements)
    {
        var checker = new PlaythroughChecker(map, placements);
        var completed = checker.Run();
        return (completed, checker.Log);
    }

    private bool Run()
    {
        var endRoom = _map.EndRoom!.Key;
        Reach(_map.BeginRoom!.Key);
        while (true)
        {
            var exits = Explore();
            if (_everReached.Contains(endRoom))
                return true;

            var exit = exits.FirstOrDefault(x => !_exitsTaken.Contains(x.Name));
            if (exit.Name == null)
            {
                Log.Add("Stuck.");
                return false;
            }

            _exitsTaken.Add(exit.Name);
            Log.Add($"Take no-return exit {exit.Name}");
            _reached.Clear();
            foreach (var room in exit.Rooms)
                Reach(room);
        }
    }

    private List<(string Name, string[] Rooms)> Explore()
    {
        var exits = new List<(string, string[])>();
        bool changed;
        do
        {
            changed = false;
            foreach (var roomKey in _reached.ToArray())
            {
                var room = _map.GetRoom(roomKey)!;
                var side = _map.GetSplitSide(room);
                foreach (var door in room.Doors)
                {
                    if (door.Kind is DoorKinds.Blocked or DoorKinds.Locked)
                        continue;
                    if (_reached.Contains(door.Target) || !IsSatisfied(door.Requirements, side))
                        continue;
                    if (door.Kind == DoorKinds.NoReturn)
                    {
                        exits.Add(($"{room.Key}->{door.Target}", [door.Target]));
                        continue;
                    }
                    Consume(door.Requirements);
                    Reach(door.Target);
                    changed = true;
                }
                foreach (var location in room.Items)
                {
                    var id = location.GetLocationId(room);
                    if (_collected.Contains(id) || !IsSatisfied(location.Requirements, side))
                        continue;
                    Consume(location.Requirements);
                    _collected.Add(id);
                    if (_placements.TryGetValue(id, out var placement) && placement.IsKey
                        && location.AllowedKeys is int[] allowed && !allowed.Contains(placement.ItemId))
                    {
                        Log.Add($"{_map.GetItem(placement.ItemId)!.Name} at {id} can not leave the room");
                    }
                    else if (placement != null && placement.IsKey)
                    {
                        _keys.Add((placement.ItemId, placement.Count, side));
                        Log.Add($"Pick up {_map.GetItem(placement.ItemId)!.Name} at {id}{(side is SplitSide s ? $" as {s.Character}" : "")}");
                    }
                    changed = true;
                }
                foreach (var flag in room.Flags)
                {
                    if (_flags.Contains(flag.Name!) || !IsSatisfied(flag.Requirements, side))
                        continue;
                    Consume(flag.Requirements);
                    _flags.Add(flag.Name!);
                    changed = true;
                }
            }

            // Plain two-way doors listed only on the other side
            foreach (var room in _map.Rooms.Values)
            {
                if (_reached.Contains(room.Key))
                    continue;
                foreach (var door in room.Doors)
                {
                    if (door.Kind != null || !_reached.Contains(door.Target))
                        continue;
                    var side = _map.GetSplitSide(_map.GetRoom(door.Target)!);
                    if (!IsSatisfied(door.Requirements, side))
                        continue;
                    Consume(door.Requirements);
                    Reach(room.Key);
                    changed = true;
                    break;
                }
            }

            foreach (var (name, character) in _map.Characters)
            {
                if (_everReached.Contains(character.Join!) && _flags.Add($"character({name})"))
                    changed = true;
            }

            foreach (var (name, split) in _map.Splits)
            {
                if (split.Sides.Values.All(x => _everReached.Contains(x.End)) && _flags.Add($"together({name})"))
                    changed = true;
                // The split event needs both characters.
                var bothJoined = _map.Characters.Keys.All(x => _flags.Contains($"character({x})"));
                if (bothJoined && _reached.Contains(split.From) && IsSatisfied(split.Requires.Select(MapRequirement.Parse).ToArray(), null))
                    exits.Add(($"split({name})", split.Sides.Values.Select(x => x.Begin).ToArray()));
            }
        } while (changed);
        return exits;
    }

    private void Reach(string room)
    {
        if (_reached.Add(room))
            Log.Add($"Enter {room}");
        _everReached.Add(room);
    }

    private bool IsSatisfied(MapRequirement[] requirements, SplitSide? side)
    {
        foreach (var g in requirements.GroupBy(x => x))
        {
            var r = g.Key;
            var ok = r.Kind switch
            {
                MapRequirementKind.Item => GetAvailable(r.ItemId, side) >= g.Count(),
                MapRequirementKind.Flag => _flags.Contains(r.Value),
                MapRequirementKind.Room => _everReached.Contains(r.Value),
                MapRequirementKind.Character => _flags.Contains(r.ToString()),
                MapRequirementKind.Together => _flags.Contains(r.ToString()),
                _ => false,
            };
            if (!ok)
                return false;
        }
        return true;
    }

    private int GetAvailable(int itemId, SplitSide? side)
    {
        var total = _keys
            .Where(x => x.ItemId == itemId)
            .Where(x => side == null
                ? x.Side == null || _flags.Contains($"together({x.Side.Value.Split})")
                : x.Side == side)
            .Sum(x => x.Count);
        return total - _consumed.GetValueOrDefault(itemId);
    }

    private void Consume(MapRequirement[] requirements)
    {
        foreach (var r in requirements)
        {
            if (r.Kind == MapRequirementKind.Item && _map.GetItem(r.ItemId)!.Kind == "key/consumable")
                _consumed[r.ItemId] = _consumed.GetValueOrDefault(r.ItemId) + 1;
        }
    }
}
