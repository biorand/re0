using IntelOrca.Biohazard.BioRand.RE0.Mapping;

namespace IntelOrca.Biohazard.BioRand.RE0.Randomization;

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
/// <item>A <see cref="Drop"/> is one way and happens once. If the room it leads to can not be left
/// straight away, the character who dropped is trapped there: requirements on that character
/// fail and no-return exits are not taken until a way out opens. Keys found outside only reach
/// them if the room's <see cref="MapItemLocation.AllowedKeys"/> list (the service lift) has them.
/// Every character is tried as the one who drops. A drop on a split side is taken by that side's
/// character, who leaves the rest of the side behind. A flag set in the room they are trapped in
/// only counts its keys if they were found in that room, because they may not have been carried
/// down.</item>
/// </list>
/// Door targets can be given separately from the map (door randomizer), so a randomized layout is
/// checked against the vanilla map plus the door changes, not against the randomizer's own copy.
/// The bot's playthrough route is built from <see cref="Events"/>, so the checker and the bot share one model.
/// </remarks>
public sealed class PlaythroughChecker
{
    /// <summary>
    /// A one-way, one-time drop from one room into another, written as a plain door in the map
    /// because the route finder needs a way back it can see.
    /// </summary>
    public sealed record Drop(string From, string To);

    /// <summary>
    /// Drops in the real map: tr11 T3 (flag 92) drops whoever reconnects the cable from the train
    /// roof into the pantry, which only opens from inside with the Ice Pick (T6, flag 6). bt02 T5
    /// lowers the turntable with Rebecca on it to B4F (flags 242 and 282); it doesn't go back up,
    /// and B4F is only left by the elevator once the Elevator Key is used there (T12, flag 412).
    /// </summary>
    public static readonly Drop[] KnownDrops = [new("tr11", "tr11-pantry"), new("bt02", "bt02-b4f")];

    private readonly Map _map;
    private readonly Dictionary<string, ItemPlacement> _placements;
    private readonly Drop[] _drops;
    private readonly string _dropper;
    private readonly HashSet<Drop> _dropsTaken = [];
    private Drop? _trappedIn;
    private string? _trappedCharacter;
    private readonly HashSet<string> _reached = [];
    private readonly HashSet<string> _everReached = [];
    private readonly HashSet<string> _flags = [];
    private readonly HashSet<string> _collected = [];
    private readonly HashSet<string> _exitsTaken = [];
    private readonly List<(int ItemId, int Count, SplitSide? Side, string Room)> _keys = [];
    private readonly Dictionary<int, int> _consumed = [];
    private readonly IReadOnlyDictionary<(string Room, int DoorId), string> _doorTargets;

    public List<string> Log { get; } = [];

    /// <summary>
    /// What <see cref="Log"/> says, as data, in the order it happened.
    /// </summary>
    public List<PlaythroughEvent> Events { get; } = [];

    private PlaythroughChecker(Map map, IEnumerable<ItemPlacement> placements, Drop[] drops, string dropper, IReadOnlyDictionary<(string Room, int DoorId), string>? doorTargets)
    {
        _doorTargets = doorTargets ?? new Dictionary<(string, int), string>();
        _map = map;
        _placements = placements.ToDictionary(x => x.Location);
        _drops = drops;
        _dropper = dropper;
    }

    /// <summary>
    /// Plays through the map. <paramref name="drops"/> defaults to the <see cref="KnownDrops"/>
    /// whose rooms are in the map. With drops, the run is repeated with each character as the
    /// one who drops, and it only completes if every run does. <paramref name="doorTargets"/> gives
    /// the new target room of doors, by room and door id; other doors keep the map's target.
    /// </summary>
    public static (bool Completed, List<string> Log) Run(
        Map map,
        IEnumerable<ItemPlacement> placements,
        IEnumerable<Drop>? drops = null,
        IReadOnlyDictionary<(string Room, int DoorId), string>? doorTargets = null)
    {
        var result = RunDetailed(map, placements, drops, doorTargets);
        return (result.Completed, [.. result.Log]);
    }

    /// <summary>
    /// <see cref="Run"/>, with the events of the run the log comes from: the first run that fails, or the last run.
    /// </summary>
    public static PlaythroughResult RunDetailed(
        Map map,
        IEnumerable<ItemPlacement> placements,
        IEnumerable<Drop>? drops = null,
        IReadOnlyDictionary<(string Room, int DoorId), string>? doorTargets = null)
    {
        var list = placements.ToList();
        var dropList = (drops ?? KnownDrops.Where(x => map.GetRoom(x.From) != null && map.GetRoom(x.To) != null)).ToArray();
        string[] droppers = dropList.Length == 0 ? [""] : [.. map.Characters.Keys];
        PlaythroughChecker? checker = null;
        foreach (var dropper in droppers)
        {
            checker = new PlaythroughChecker(map, list, dropList, dropper, doorTargets);
            if (!checker.Run())
                return new PlaythroughResult(false, checker.Log, checker.Events);
        }
        return new PlaythroughResult(true, checker!.Log, checker.Events);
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
            if (exit.Name == null || _trappedIn != null)
            {
                Log.Add(_trappedIn is Drop trap ? $"Stuck: {_trappedCharacter} is trapped in {trap.To}." : "Stuck.");
                return false;
            }

            _exitsTaken.Add(exit.Name);
            Log.Add($"Take no-return exit {exit.Name}");
            Events.Add(new PlaythroughEvent(exit.IsSplit ? PlaythroughEventKind.Split : PlaythroughEventKind.NoReturn, exit.Rooms[0])
            {
                From = exit.From,
                DoorId = exit.DoorId,
                Requirements = exit.Requirements,
                Split = exit.IsSplit ? exit.Name : null,
            });
            _reached.Clear();
            foreach (var room in exit.Rooms)
                Reach(room);
        }
    }

    private List<Exit> Explore()
    {
        var exits = new List<Exit>();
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
                    var target = GetTarget(room, door);
                    if (door.Kind is DoorKinds.Blocked or DoorKinds.Locked || IsDropEdge(room.Key, target))
                        continue;
                    if (_trappedIn?.To == room.Key)
                        continue;
                    if (_reached.Contains(target) || !IsSatisfied(door.Requirements, side))
                        continue;
                    if (door.Kind == DoorKinds.NoReturn)
                    {
                        exits.Add(new Exit($"{room.Key}->{target}", [target], room.Key, door.Id, door.Requirements, IsSplit: false));
                        continue;
                    }
                    Consume(door.Requirements);
                    Reach(target, new PlaythroughEvent(PlaythroughEventKind.Enter, target)
                    {
                        From = room.Key,
                        DoorId = door.Id,
                        Requirements = door.Requirements,
                    });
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
                        Events.Add(PickUpEvent(PlaythroughEventKind.KeyStuckInRoom, room, location, placement, side));
                    }
                    else if (placement != null && placement.IsKey)
                    {
                        _keys.Add((placement.ItemId, placement.Count, side, room.Key));
                        Log.Add($"Pick up {_map.GetItem(placement.ItemId)!.Name} at {id}{(side is SplitSide s ? $" as {s.Character}" : "")}");
                        Events.Add(PickUpEvent(PlaythroughEventKind.PickUp, room, location, placement, side));
                    }
                    changed = true;
                }
                foreach (var flag in room.Flags)
                {
                    if (_flags.Contains(flag.Name!) || !IsSatisfied(flag.Requirements, side))
                        continue;
                    Consume(flag.Requirements);
                    _flags.Add(flag.Name!);
                    Events.Add(new PlaythroughEvent(PlaythroughEventKind.Flag, room.Key) { Flag = flag.Name, Requirements = flag.Requirements });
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
                    var target = GetTarget(room, door);
                    if (door.Kind != null || !_reached.Contains(target) || IsDropEdge(room.Key, target) || _trappedIn?.To == target)
                        continue;
                    var side = _map.GetSplitSide(_map.GetRoom(target)!);
                    if (!IsSatisfied(door.Requirements, side))
                        continue;
                    Consume(door.Requirements);
                    // The door is listed on the entered room's side only: DoorId is a door of Room.
                    Reach(room.Key, new PlaythroughEvent(PlaythroughEventKind.Enter, room.Key)
                    {
                        From = target,
                        DoorId = door.Id,
                        Reversed = true,
                        Requirements = door.Requirements,
                    });
                    changed = true;
                    break;
                }
            }

            foreach (var drop in _drops)
            {
                if (_dropsTaken.Contains(drop) || !_reached.Contains(drop.From))
                    continue;
                var door = _map.GetRoom(drop.From)!.Doors.First(x => x.Target == drop.To);
                var side = _map.GetSplitSide(_map.GetRoom(drop.From)!);
                if (!IsSatisfied(door.Requirements, side))
                    continue;
                // On a split side the side's character is alone, so they drop and nobody stays behind.
                var dropper = side is SplitSide alone
                    ? alone.Character
                    : _flags.Contains($"character({_dropper})")
                        ? _dropper
                        : _map.Characters.Keys.FirstOrDefault(x => _flags.Contains($"character({x})"));
                if (dropper == null)
                    continue;
                Consume(door.Requirements);
                _dropsTaken.Add(drop);
                if (side != null)
                    _reached.RemoveWhere(x => _map.GetSplitSide(_map.GetRoom(x)!) == side);
                Events.Add(new PlaythroughEvent(PlaythroughEventKind.Drop, drop.To)
                {
                    From = drop.From,
                    DoorId = door.Id,
                    Requirements = door.Requirements,
                    Character = dropper,
                });
                Reach(drop.To);
                Log.Add($"{dropper} drops into {drop.To}");
                if (!CanLeave(drop))
                {
                    _trappedIn = drop;
                    _trappedCharacter = dropper;
                    _flags.Remove($"character({dropper})");
                    Log.Add($"{dropper} is trapped in {drop.To}");
                    Events.Add(new PlaythroughEvent(PlaythroughEventKind.Trapped, drop.To) { Character = dropper });
                }
                changed = true;
            }
            if (_trappedIn is Drop trapped && CanLeave(trapped))
            {
                Log.Add($"{_trappedCharacter} gets out of {trapped.To}");
                Events.Add(new PlaythroughEvent(PlaythroughEventKind.Escaped, trapped.To) { Character = _trappedCharacter });
                _trappedIn = null;
                _trappedCharacter = null;
                changed = true;
            }

            foreach (var (name, character) in _map.Characters)
            {
                if (_trappedIn != null && name == _trappedCharacter)
                    continue;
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
                    exits.Add(new Exit($"split({name})", split.Sides.Values.Select(x => x.Begin).ToArray(), split.From, null, [], IsSplit: true));
            }
        } while (changed);
        return exits;
    }

    private string GetTarget(MapRoom room, MapDoor door) =>
        door.Id is int id && _doorTargets.TryGetValue((room.Key, id), out var target) ? target : door.Target;

    private bool IsDropEdge(string from, string to) =>
        _drops.Any(x => (x.From == from && x.To == to) || (x.From == to && x.To == from));

    /// <summary>
    /// Whether a character who dropped can leave the room through one of its other doors, with
    /// the keys found in the room and the keys the room's service lift lets in. The keys of a
    /// flag set in the room (the Elevator Key in bt02-b4f) count the same way.
    /// </summary>
    private bool CanLeave(Drop drop)
    {
        var room = _map.GetRoom(drop.To)!;
        var side = _map.GetSplitSide(room);
        var lift = room.Items.SelectMany(x => x.AllowedKeys ?? []).ToHashSet();
        var roomFlags = room.Flags.ToDictionary(x => x.Name!, x => x.Requirements);
        foreach (var door in room.Doors)
        {
            if (door.Kind is DoorKinds.Blocked or DoorKinds.Locked || IsDropEdge(room.Key, GetTarget(room, door)))
                continue;
            if (!IsSatisfied(door.Requirements, side))
                continue;
            var itemsReachRoom = door.Requirements
                .SelectMany(x => x.Kind == MapRequirementKind.Flag && roomFlags.TryGetValue(x.Value, out var flagRequires) ? [x, .. flagRequires] : new[] { x })
                .Where(x => x.Kind == MapRequirementKind.Item)
                .All(x => lift.Contains(x.ItemId) || _keys.Any(k => k.ItemId == x.ItemId && k.Room == room.Key));
            if (itemsReachRoom)
                return true;
        }
        return false;
    }

    private void Reach(string room, PlaythroughEvent? how = null)
    {
        if (_reached.Add(room))
        {
            Log.Add($"Enter {room}");
            Events.Add(how ?? new PlaythroughEvent(PlaythroughEventKind.Enter, room));
        }
        _everReached.Add(room);
    }

    private PlaythroughEvent PickUpEvent(PlaythroughEventKind kind, MapRoom room, MapItemLocation location, ItemPlacement placement, SplitSide? side) =>
        new(kind, room.Key)
        {
            Location = location.GetLocationId(room),
            LocationId = location.Id,
            ItemId = placement.ItemId,
            Count = placement.Count,
            Requirements = location.Requirements,
            Character = side?.Character,
        };

    private readonly record struct Exit(string Name, string[] Rooms, string From, int? DoorId, MapRequirement[] Requirements, bool IsSplit);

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
