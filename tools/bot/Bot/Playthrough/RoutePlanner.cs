using System.Text.Json;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;

namespace IntelOrca.Biohazard.BioRand.RE0.Bot.Playthrough;

public sealed class RoutePlan
{
    public required SeedLayout Layout { get; init; }
    public required PlaythroughResult Playthrough { get; init; }
    public required List<RouteStep> Steps { get; init; }

    /// <summary>Rooms in the order the route first stands in them (scene codes).</summary>
    public IReadOnlyList<string> RoomOrder()
    {
        var result = new List<string>();
        if (Steps.Count > 0)
            result.Add(Steps[0].Room);
        foreach (var step in Steps)
        {
            if (step.Target is string t && step.Kind != RouteStepKind.Pickup && !result.Contains(t, StringComparer.OrdinalIgnoreCase))
                result.Add(t);
        }
        return result;
    }

    public IEnumerable<RouteStep> Unplannable => Steps.Where(s => s.Unplannable is not null);

    public string ToJson() => JsonSerializer.Serialize(new
    {
        start = new { room = Layout.StartRoom, entry = Layout.StartEntry },
        completed = Playthrough.Completed,
        steps = Steps,
    }, RouteStep.JsonOptions);
}

/// <summary>
/// Turns a <see cref="PlaythroughChecker"/> run into steps the bot can walk. Rooms are entered in the
/// checker's order, each through the door the checker used. Between them the bot walks the shortest way
/// over doors already opened. A key is picked up as soon as the bot stands in its room and can take it,
/// into the bag of the character the bot controls; a door's key is used by the character carrying it
/// (a SwitchPartner step first when that is the partner, who is in the room with the bot).
/// </summary>
public sealed class RoutePlanner
{
    public const string StartCharacter = "rebecca";

    private readonly SeedLayout _layout;
    private readonly Map _map;
    private readonly RoomCatalog _catalog;
    private readonly Dictionary<string, List<ExpectedDoor>> _doorsByRoom;
    private readonly Dictionary<(string From, string To), Edge> _edges = [];
    private readonly HashSet<(string, string)> _opened = [];
    /// <summary>Keys each character carries: item id to count.</summary>
    private readonly Dictionary<string, Dictionary<int, int>> _bags = new(StringComparer.Ordinal);
    private readonly HashSet<string> _flags = [];
    private readonly HashSet<string> _entered = [];
    private readonly HashSet<string> _everEntered = [];
    private readonly List<PlaythroughEvent> _pending = [];
    private readonly HashSet<string> _picked = [];
    private readonly List<RouteStep> _steps = [];
    private HashSet<int> _neededItems = [];
    private HashSet<string> _neededFlags = [];
    private string? _current;
    private int? _entry;
    private string _character = StartCharacter;

    private sealed record Edge(string From, string To, MapRequirement[] Requirements, ExpectedDoor? Door, string? Problem);

    private RoutePlanner(SeedLayout layout, RoomCatalog catalog)
    {
        _layout = layout;
        _map = layout.Map;
        _catalog = catalog;
        var changes = layout.Doors.Select(x => new SpoilerDoorChange(x.Room, x.DoorId, x.Target, x.Entry, x.IsSealed)).ToList();
        var rooms = _map.Rooms.Values.Select(x => x.GameId).Where(x => catalog.Get(x) is not null).Distinct(StringComparer.OrdinalIgnoreCase);
        _doorsByRoom = ExpectedDoors.Build(catalog, rooms, changes)
            .GroupBy(x => x.Room.Id, StringComparer.OrdinalIgnoreCase)
            .ToDictionary(g => g.Key, g => g.ToList(), StringComparer.OrdinalIgnoreCase);
    }

    public static RoutePlan FromSpoiler(string spoilerJson, RoomCatalog catalog, Map? vanilla = null) =>
        Build(SeedLayout.FromSpoiler(spoilerJson, vanilla ?? Map.LoadEmbedded()), catalog);

    public static RoutePlan Build(SeedLayout layout, RoomCatalog catalog)
    {
        var playthrough = layout.Play();
        var planner = new RoutePlanner(layout, catalog);
        planner.Plan(playthrough.Events);
        var steps = planner._steps;
        for (int i = 0; i < steps.Count; i++)
            steps[i].Index = i;
        CheckPlans(steps, catalog);
        return new RoutePlan { Layout = layout, Playthrough = playthrough, Steps = steps };
    }

    private void Plan(IReadOnlyList<PlaythroughEvent> events)
    {
        FindNeeded(events);
        _pending.AddRange(events.Where(e => e.Kind == PlaythroughEventKind.PickUp && (!IsFixed(e) || _neededItems.Contains(e.ItemId))));

        foreach (var e in events)
        {
            switch (e.Kind)
            {
                case PlaythroughEventKind.Enter:
                    Enter(e);
                    break;
                case PlaythroughEventKind.PickUp:
                    if (_pending.Contains(e) && !_picked.Contains(e.Location!))
                    {
                        // Walking into the room picks up what can be taken there (PickUpHere).
                        MoveTo(e.Room);
                        if (!_picked.Contains(e.Location!))
                            PickUp(e);
                    }
                    break;
                case PlaythroughEventKind.Flag:
                    if (_neededFlags.Contains(e.Flag!))
                        Puzzle(e);
                    _flags.Add(e.Flag!);
                    break;
                case PlaythroughEventKind.NoReturn:
                    NoReturn(e);
                    break;
                case PlaythroughEventKind.Split:
                case PlaythroughEventKind.Drop:
                    if (e.From is string from)
                        MoveTo(from);
                    Add(new RouteStep
                    {
                        Kind = RouteStepKind.NoReturn,
                        Room = Code(_current ?? e.Room),
                        FromEntry = _entry,
                        Target = Code(e.Room),
                        Character = e.Character,
                        Unplannable = e.Kind == PlaythroughEventKind.Split
                            ? $"story split {e.Split}: the bot does not play splits"
                            : $"one-way drop into {e.Room}: the bot does not script drops",
                    });
                    Leave(e.Room, null);
                    break;
            }
        }
    }

    private void Enter(PlaythroughEvent e)
    {
        _entered.Add(e.Room);
        _everEntered.Add(e.Room);
        if (e.From is not string from)
        {
            if (_current is null)
            {
                _current = e.Room;
                _entry = _layout.StartEntry;
            }
            ConnectOpenDoors(e.Room);
            PickUpHere();
            return;
        }

        if (e.Reversed)
        {
            AddEdge(from, e.Room, null, e.Requirements);
            AddEdge(e.Room, from, e.DoorId, e.Requirements);
        }
        else
        {
            AddEdge(from, e.Room, e.DoorId, e.Requirements);
            var forward = _map.GetRoom(from)?.Doors.FirstOrDefault(d => d.Id == e.DoorId && d.Target == e.Room);
            var back = _map.GetRoom(e.Room)?.Doors.FirstOrDefault(d => d.Target == from && d.Kind == null);
            if (back is not null)
                AddEdge(e.Room, from, back.Id, back.Requirements);
            else if (forward is { Kind: null })
                AddEdge(e.Room, from, null, e.Requirements);
        }
        ConnectOpenDoors(e.Room);
        MoveTo(from);
        Traverse(_edges[(from, e.Room)], RouteStepKind.Walk);
    }

    private void NoReturn(PlaythroughEvent e)
    {
        var from = e.From!;
        MoveTo(from);
        var edge = MakeEdge(from, e.Room, e.DoorId, e.Requirements);
        Traverse(edge, RouteStepKind.NoReturn);
        Leave(e.Room, _entry);
    }

    private void Leave(string room, int? entry)
    {
        _edges.Clear();
        _entered.Clear();
        _current = room;
        _entry = entry;
    }

    /// <summary>
    /// Doors without requirements between the new room and rooms already entered: plain doors both ways,
    /// and unlock or unblock doors from the side that opens them (<see cref="Traverse"/> adds the way back).
    /// </summary>
    private void ConnectOpenDoors(string room)
    {
        foreach (var door in _map.GetRoom(room)?.Doors ?? [])
        {
            if (IsWalkableFromHere(door) && door.Requires.Length == 0 && _entered.Contains(door.Target) && door.Target != room)
            {
                AddEdge(room, door.Target, door.Id, []);
                if (door.Kind == null && !_map.GetRoom(door.Target)!.Doors.Any(d => d.Target == room))
                    AddEdge(door.Target, room, null, []);
            }
        }
        foreach (var other in _entered)
        {
            if (other == room)
                continue;
            foreach (var door in _map.GetRoom(other)?.Doors ?? [])
            {
                if (door.Target == room && IsWalkableFromHere(door) && door.Requires.Length == 0)
                    AddEdge(other, room, door.Id, []);
            }
        }
    }

    private static bool IsWalkableFromHere(MapDoor door) => door.Kind is null or DoorKinds.Unlock or DoorKinds.Unblock;

    private static bool OpensBothWays(MapDoor door) => door.Kind is DoorKinds.Unlock or DoorKinds.Unblock;

    /// <summary>
    /// After the bot goes through an unlock or unblock door, the door is open from both sides: the way
    /// back goes through the other side's locked or blocked door, with no requirements.
    /// </summary>
    private void AddWayBack(Edge edge)
    {
        var from = _map.GetRoom(edge.From);
        if (from is null || !from.Doors.Any(d => d.Target == edge.To && OpensBothWays(d)))
            return;
        var back = _map.GetRoom(edge.To)?.Doors.FirstOrDefault(d => d.Target == edge.From);
        AddEdge(edge.To, edge.From, back?.Id, []);
    }

    private void AddEdge(string from, string to, int? doorId, MapRequirement[] requirements)
    {
        var edge = MakeEdge(from, to, doorId, requirements);
        if (!_edges.TryGetValue((from, to), out var existing) || existing.Problem is not null && edge.Problem is null)
            _edges[(from, to)] = edge;
    }

    private Edge MakeEdge(string from, string to, int? doorId, MapRequirement[] requirements)
    {
        var (door, problem) = ResolveDoor(from, to, doorId);
        return new Edge(from, to, requirements, door, problem);
    }

    /// <summary>
    /// The room-data door of <paramref name="from"/> that leads to <paramref name="to"/>: the map door id
    /// when it is given and leads there, otherwise the lowest door id that does.
    /// </summary>
    private (ExpectedDoor? Door, string? Problem) ResolveDoor(string from, string to, int? doorId)
    {
        var fromCode = Code(from);
        var toCode = Code(to);
        if (!_doorsByRoom.TryGetValue(fromCode, out var doors))
            return (null, $"room {fromCode} is not in the room data");
        if (doorId is int id && doors.FirstOrDefault(d => d.Door.DoorId == id) is { Sealed: false } byId && SameRoom(byId.Target, toCode))
            return (byId, null);
        var match = doors.Where(d => !d.Sealed && SameRoom(d.Target, toCode)).OrderBy(d => d.Door.DoorId).FirstOrDefault();
        return match is null
            ? (null, $"no door from {fromCode} to {toCode} in the room data{(doorId is int m ? $" (map door {m})" : "")}")
            : (match, null);
    }

    private bool SameRoom(string? target, string code) =>
        target is not null && string.Equals(_catalog.Get(target)?.CanonicalId ?? target, _catalog.Get(code)?.CanonicalId ?? code, StringComparison.OrdinalIgnoreCase);

    private void MoveTo(string room)
    {
        if (_current is null || _current == room)
        {
            _current ??= room;
            return;
        }
        var path = FindPath(_current, room);
        if (path is null)
        {
            Add(new RouteStep
            {
                Kind = RouteStepKind.Walk,
                Room = Code(_current),
                FromEntry = _entry,
                Target = Code(room),
                Unplannable = $"no open way from {_current} to {room}",
            });
            _current = room;
            _entry = null;
            return;
        }
        foreach (var edge in path)
            Traverse(edge, RouteStepKind.Walk);
    }

    private List<Edge>? FindPath(string from, string to)
    {
        var previous = new Dictionary<string, Edge>();
        var queue = new Queue<string>([from]);
        var seen = new HashSet<string> { from };
        while (queue.TryDequeue(out var room))
        {
            if (room == to)
            {
                var path = new List<Edge>();
                for (var at = to; at != from; at = previous[at].From)
                    path.Add(previous[at]);
                path.Reverse();
                return path;
            }
            foreach (var edge in _edges.Values.Where(x => x.From == room).OrderBy(x => x.To, StringComparer.Ordinal))
            {
                if (seen.Contains(edge.To) || !IsOpen(edge))
                    continue;
                seen.Add(edge.To);
                previous[edge.To] = edge;
                queue.Enqueue(edge.To);
            }
        }
        return null;
    }

    private bool IsOpen(Edge edge) => _opened.Contains(Pair(edge.From, edge.To)) || IsSatisfied(edge.Requirements);

    private bool IsSatisfied(MapRequirement[] requirements)
    {
        foreach (var g in requirements.GroupBy(x => x))
        {
            var r = g.Key;
            var ok = r.Kind switch
            {
                MapRequirementKind.Item => _bags.Values.Sum(b => b.GetValueOrDefault(r.ItemId)) >= g.Count(),
                MapRequirementKind.Flag => _flags.Contains(r.Value),
                MapRequirementKind.Room => _everEntered.Contains(r.Value),
                MapRequirementKind.Character => _map.Characters.TryGetValue(r.Value, out var c) && (c.Join is null || _everEntered.Contains(c.Join)),
                _ => true,
            };
            if (!ok)
                return false;
        }
        return true;
    }

    private void Traverse(Edge edge, RouteStepKind kind)
    {
        var doorCharacter = edge.Door?.Door.Character;
        string? joinProblem = null;
        if (doorCharacter is "rebecca" or "billy" && doorCharacter != _character)
        {
            if (HasJoined(doorCharacter))
            {
                Add(new RouteStep { Kind = RouteStepKind.SwitchPartner, Room = Code(edge.From), FromEntry = _entry, Character = doorCharacter });
                _character = doorCharacter;
            }
            else
            {
                joinProblem = NotJoined(doorCharacter);
            }
        }
        var pair = Pair(edge.From, edge.To);
        var items = edge.Requirements.Where(r => r.Kind == MapRequirementKind.Item).Select(r => r.ItemId).ToList();
        bool useKey = items.Count > 0 && !_opened.Contains(pair);
        var used = useKey ? items.Where(IsConsumable).ToList() : [];
        string? carrierProblem = null;
        if (useKey)
        {
            // The key is used by whoever is controlled: switch to the partner when only they carry it.
            var other = Partner(_character);
            if (!Carries(_character, items) && doorCharacter is not ("rebecca" or "billy") && Carries(other, items))
            {
                if (HasJoined(other))
                {
                    Add(new RouteStep { Kind = RouteStepKind.SwitchPartner, Room = Code(edge.From), FromEntry = _entry, Character = other });
                    _character = other;
                }
                else
                {
                    joinProblem ??= NotJoined(other);
                }
            }
            if (joinProblem is null && !Carries(_character, items))
            {
                carrierProblem = doorCharacter is "rebecca" or "billy"
                    ? $"the door is {_character}'s and item {string.Join(", ", items.Where(i => !Carries(_character, [i])))} is in {other}'s bag; the bot does not trade items"
                    : $"items {string.Join(", ", items)} are split between rebecca's and billy's bags; the bot does not trade items";
            }
        }
        Add(new RouteStep
        {
            Kind = kind == RouteStepKind.NoReturn ? kind : useKey ? RouteStepKind.UseKey : RouteStepKind.Walk,
            Room = Code(edge.From),
            FromEntry = _entry,
            Door = edge.Door?.Door.DoorId,
            Target = edge.Door?.Target ?? Code(edge.To),
            TargetEntry = edge.Door?.TargetEntry,
            Needs = useKey ? items : [],
            BagRemove = used,
            Character = doorCharacter is "rebecca" or "billy" or "both" ? doorCharacter : null,
            Unplannable = edge.Problem ?? joinProblem ?? carrierProblem,
        });
        if (useKey)
        {
            foreach (var item in used)
                Use(item);
            _opened.Add(pair);
        }
        if (kind != RouteStepKind.NoReturn)
            AddWayBack(edge);
        _current = edge.To;
        _entry = edge.Door?.TargetEntry;
        PickUpHere();
    }

    private void PickUpHere()
    {
        foreach (var e in _pending.Where(x => x.Room == _current && !_picked.Contains(x.Location!)).ToList())
        {
            if (IsSatisfied(e.Requirements))
                PickUp(e);
        }
    }

    private void PickUp(PlaythroughEvent e)
    {
        _picked.Add(e.Location!);
        // A pickup goes into the bag of whoever is controlled.
        var bag = Bag(_character);
        bag[e.ItemId] = bag.GetValueOrDefault(e.ItemId) + Math.Max(1, e.Count);
        Add(new RouteStep
        {
            Kind = RouteStepKind.Pickup,
            Room = Code(e.Room),
            FromEntry = _entry,
            Location = e.Location,
            LocationId = e.LocationId,
            ItemId = e.ItemId,
            BagAdd = [e.ItemId],
        });
    }

    private void Puzzle(PlaythroughEvent e)
    {
        MoveTo(e.Room);
        var items = e.Requirements.Where(r => r.Kind == MapRequirementKind.Item).Select(r => r.ItemId).ToList();
        var used = items.Where(IsConsumable).ToList();
        foreach (var item in used)
            Use(item);
        Add(new RouteStep
        {
            Kind = RouteStepKind.Puzzle,
            Room = Code(e.Room),
            FromEntry = _entry,
            Flag = e.Flag,
            Needs = items,
            BagRemove = used,
            Unplannable = items.Count > 0 ? null : $"puzzle {e.Flag}: how to set the flag is not in the room data",
        });
    }

    /// <summary>
    /// Items and flags the route needs: what the doors it goes through, the keys it takes and (in turn)
    /// those flags and needed fixed keys require. Fixed key locations are only visited for a needed
    /// item, and puzzles only for a needed flag.
    /// </summary>
    private void FindNeeded(IReadOnlyList<PlaythroughEvent> events)
    {
        var queue = new Queue<MapRequirement>(events
            .Where(e => e.Kind is PlaythroughEventKind.Enter or PlaythroughEventKind.NoReturn or PlaythroughEventKind.Drop
                || e.Kind == PlaythroughEventKind.PickUp && !IsFixed(e))
            .SelectMany(e => e.Requirements));
        var flagEvents = events.Where(e => e.Kind == PlaythroughEventKind.Flag).ToDictionary(e => e.Flag!, e => e);
        var fixedPickups = events.Where(e => e.Kind == PlaythroughEventKind.PickUp && IsFixed(e)).ToLookup(e => e.ItemId);
        var flags = new HashSet<string>();
        var items = new HashSet<int>();
        while (queue.TryDequeue(out var r))
        {
            IEnumerable<MapRequirement> more = r.Kind switch
            {
                MapRequirementKind.Flag when flags.Add(r.Value) && flagEvents.TryGetValue(r.Value, out var flag) => flag.Requirements,
                MapRequirementKind.Item when items.Add(r.ItemId) => fixedPickups[r.ItemId].SelectMany(e => e.Requirements),
                _ => [],
            };
            foreach (var x in more)
                queue.Enqueue(x);
        }
        _neededFlags = flags;
        _neededItems = items;
    }

    private bool IsFixed(PlaythroughEvent e)
    {
        var room = _map.GetRoom(e.Room);
        return room?.Items.FirstOrDefault(x => x.Id == e.LocationId)?.Fixed == true;
    }

    private Dictionary<int, int> Bag(string character)
    {
        if (!_bags.TryGetValue(character, out var bag))
            _bags[character] = bag = [];
        return bag;
    }

    /// <summary>The same rule as <see cref="MapRequirementKind.Character"/>: a partner can be switched to once their join room has been entered.</summary>
    private bool HasJoined(string character) =>
        _map.Characters.TryGetValue(character, out var c) && (c.Join is null || _everEntered.Contains(c.Join));

    private string NotJoined(string character) =>
        _map.Characters.TryGetValue(character, out var c) && c.Join is not null
            ? $"{character} has not joined yet (joins in {c.Join}); SwitchCharacter would fail"
            : $"{character} is not in the map's characters; SwitchCharacter would fail";

    private static string Partner(string character) => character == "billy" ? "rebecca" : "billy";

    private bool Carries(string character, IEnumerable<int> items) =>
        items.GroupBy(x => x).All(g => Bag(character).GetValueOrDefault(g.Key) >= g.Count());

    /// <summary>Takes one of the item from the controlled character's bag, or the partner's when they do not carry it.</summary>
    private void Use(int item)
    {
        var bag = Bag(_character).GetValueOrDefault(item) > 0 ? Bag(_character) : Bag(Partner(_character));
        bag[item] = bag.GetValueOrDefault(item) - 1;
    }

    private bool IsConsumable(int item) => _map.GetItem(item)?.Kind == "key/consumable";

    private string Code(string mapRoom) => _map.GetRoom(mapRoom)?.GameId ?? mapRoom;

    private static (string, string) Pair(string a, string b) => string.CompareOrdinal(a, b) < 0 ? (a, b) : (b, a);

    private void Add(RouteStep step) => _steps.Add(step);

    /// <summary>
    /// Marks steps the room data has no plan for: a door the planner can not walk to from the entry the
    /// bot comes in by, an item with no standing cell next to it, or a puzzle item with no use-item
    /// zone the bot can walk to. Every puzzle that needs items is marked: the runner can not use them.
    /// </summary>
    public static void CheckPlans(IEnumerable<RouteStep> steps, RoomCatalog catalog)
    {
        foreach (var step in steps.Where(s => s.Unplannable is null))
        {
            var scene = catalog.Get(step.Room);
            if (scene is null)
            {
                if (step.Kind != RouteStepKind.SwitchPartner)
                    step.Unplannable = $"room {step.Room} is not in the room data";
                continue;
            }
            var entry = step.FromEntry is int e ? scene.GetEntry(e) : null;
            if (step.IsDoor)
            {
                var door = scene.Doors.FirstOrDefault(d => d.DoorId == step.Door);
                if (door is null)
                {
                    step.Unplannable = $"door {step.Key} is not in the room data";
                    continue;
                }
                var grid = new WalkGrid(scene.Floor);
                var plan = DoorPlanner.Plan(scene, door, grid);
                if (!plan.IsPlayable)
                    step.Unplannable = plan.Problem ?? "no plan for the door";
                else if (entry is { Pos: not null } from && plan.Routes.All(r => r.Entry.Index != from.Index) && !PathPlanner.CanReachFromEntry(grid, from, plan.ToNavGoal()))
                    step.Unplannable = $"no walkable path from entry {from.Index} to door {step.Key}";
            }
            else if (step.Kind == RouteStepKind.Pickup)
            {
                var grid = new WalkGrid(scene.Floor);
                var plan = PickupPlanner.Plan(scene, step.LocationId ?? -1, grid);
                step.Unplannable = PickupPlanner.CheckReachable(plan, grid, entry);
            }
            else if (step.Kind == RouteStepKind.Puzzle)
            {
                var grid = new WalkGrid(scene.Floor);
                var plans = step.Needs.Select(item => UseItemPlanner.Plan(scene, item, grid)).ToList();
                var problem = plans
                    .Select(plan => UseItemPlanner.CheckReachable(plan, grid, entry))
                    .FirstOrDefault(p => p is not null);
                // The zone is known, but using an item takes the inventory menu, which the bot can not drive.
                step.Unplannable = problem is not null
                    ? $"puzzle {step.Flag}: {problem}"
                    : $"puzzle {step.Flag}: the bot can not use items from the inventory yet ({step.Room} {string.Join(", ", plans.Select(p => $"item {p.ItemId} at b[{p.Zone?.Index}]"))})";
            }
        }
    }
}
