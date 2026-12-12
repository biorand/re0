using System.Numerics;
using IntelOrca.Biohazard.BioRand.RE0.Bot;
using IntelOrca.Biohazard.BioRand.RE0.BotChannel;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests.Bot;

internal sealed class SimulatedGame : IBotGame
{
    private const float ProbeDistance = DoorPlanner.PressReach;
    private const int DoorFrames = 30;
    private const int WarpFrames = 20;

    private readonly RoomCatalog _catalog;
    private readonly Dictionary<RoomMap, WalkGrid> _grids = [];
    private RoomMap _room;
    private Vector3 _local;
    private float _yaw;
    private int _entry;
    private uint _frame = 100;
    private BotKeys _held;
    private int _ttl;
    private bool _interactWasDown;
    private int _turnHeld;
    private BotKeys _previousKeys;
    private int _quickTurnLeft;
    private bool _wasMoving;
    public int QuickTurns { get; private set; }
    public int RunFrames { get; private set; }
    private bool _frozen;
    public HashSet<string> NoControlEntries { get; } = new(StringComparer.OrdinalIgnoreCase);
    public HashSet<string> LoseControlAfter { get; } = new(StringComparer.OrdinalIgnoreCase);
    public HashSet<string> EventDoors { get; } = new(StringComparer.OrdinalIgnoreCase);
    public HashSet<string> CrashDoors { get; } = new(StringComparer.OrdinalIgnoreCase);
    public Dictionary<string, Vector3> MoveAfterArrival { get; } = new(StringComparer.OrdinalIgnoreCase);
    private Vector3? _moveOnArrival;
    private Vector3? _scriptedMove;
    private bool _crashed;
    public const int EventRoomId = 0xB2;
    public const int EventFrames = 400;
    private int _eventFrames;
    private bool _eventUnskippable;
    private bool _eventInRoom;
    public const int ArrivalEventDelayFrames = 6;
    public record struct SimEvent(int Frames, bool Skippable = false, int Delay = ArrivalEventDelayFrames, bool ThenNoControl = false);
    public const int UnknownRoomId = 0xEE;
    public record struct SimExamine(int Pages, int ChoiceCount = 0);
    public Dictionary<string, SimExamine> ExamineDoors { get; } = new(StringComparer.OrdinalIgnoreCase);
    private const int ExamineFadeFrames = 100;
    private const int PageTypingFrames = 90;
    private const int ExamineCloseFrames = 40;
    private SimExamine? _examine;
    private int _pagesLeft;
    private int _pageFrames;
    private bool _examineClosing;
    public int EventMessagePhase { get; set; } = 7;
    // The game keeps ChoiceCount from the last yes/no prompt until the next one (Jan 28 2025).
    public int StaleChoiceCount { get; set; }
    public int InteractPressesDuringEvent { get; private set; }
    public Dictionary<string, SimEvent> WarpEvents { get; } = new(StringComparer.OrdinalIgnoreCase);
    public Dictionary<string, int> WalkEvents { get; } = new(StringComparer.OrdinalIgnoreCase);
    public bool RearmWalkEvents { get; set; }
    public HashSet<string> WalkStalls { get; } = new(StringComparer.OrdinalIgnoreCase);
    // Frames until a walk stall ends and the room is playable again; null: it never ends.
    public int? WalkStallFrames { get; set; }
    private int _stallFramesLeft;
    // Doors whose press freezes the game: no frame arrives after it.
    public HashSet<string> FreezeDoors { get; } = new(StringComparer.OrdinalIgnoreCase);
    private bool _gameFrozen;
    // The next forward frames move off the facing by WallSlideDeg, as along a wall the character walks into.
    public int WallSlideFrames { get; set; }
    public float WallSlideDeg { get; set; } = 50f;
    // A corner: facing within 45° of this heading the forward frames slide WallSlideDeg off the facing; facing
    // within 45° of the opposite heading they do not move at all. Other headings are free.
    public float? CornerHeadingDeg { get; set; }
    // A plain message that reads this MessagePhase from open to close, instead of 0 then 4.
    public int? PlainMessagePhase { get; set; }
    public Dictionary<string, (int EventFrames, int DoorFrames)> DoorDuringEventRoom { get; } = new(StringComparer.OrdinalIgnoreCase);
    private int _framesUntilEventDoor;
    private int _eventDoorFrames;
    private (RoomMap Room, int Entry)? _eventDoorArrival;
    public Dictionary<string, int> EventRoomInsteadOfDoor { get; } = new(StringComparer.OrdinalIgnoreCase);
    public HashSet<string> StallDoors { get; } = new(StringComparer.OrdinalIgnoreCase);
    public HashSet<string> UnknownRoomDoors { get; } = new(StringComparer.OrdinalIgnoreCase);
    private bool _stalled;
    private bool _inUnknownRoom;
    private bool _noControlAfterEvent;
    public Dictionary<string, SimEvent> ArrivalEvents { get; } = new(StringComparer.OrdinalIgnoreCase);
    public Dictionary<string, int> EventInsteadOfDoor { get; } = new(StringComparer.OrdinalIgnoreCase);
    private SimEvent? _eventOnArrival;
    private SimEvent? _pendingEvent;
    public int CancelPresses { get; private set; }
    private bool _lostControl;
    private bool _loseControlOnArrival;
    private int _transitionFrames;
    private (RoomMap Room, int Entry)? _arrival;
    private (int RoomId, int Entry)? _pendingWarp;
    private bool _softlocked;
    private bool _message;
    private int _messageFrames;
    private int _closingFrames;
    private bool _reopenPending;
    private RoomDoor? _messageDoor;
    public const int MessageCloseFrames = 4;
    public int Reopened { get; private set; }
    public bool NeverClosingMessages { get; set; }
    private int _movieFrames;
    public const int MessageInputDelayFrames = 6;
    public const int MovieFrames = 900;
    public int CinematicFramesPlayed { get; private set; }
    public HashSet<string> MovieArrivals { get; } = new(StringComparer.OrdinalIgnoreCase);

    public SimulatedGame(RoomCatalog catalog, string room, int entry)
    {
        _catalog = catalog;
        _room = catalog.Get(room)!;
        Place(_room, entry);
    }

    public Dictionary<string, (string Room, int Entry)> Redirects { get; } = new(StringComparer.OrdinalIgnoreCase);
    public HashSet<string> SealedDoors { get; } = new(StringComparer.OrdinalIgnoreCase);
    public HashSet<string> SoftlockDoors { get; } = new(StringComparer.OrdinalIgnoreCase);
    public HashSet<string> DeadDoors { get; } = new(StringComparer.OrdinalIgnoreCase);
    public bool CameraRelativeControls { get; set; }
    public Dictionary<string, int> KeyDoors { get; } = new(StringComparer.OrdinalIgnoreCase);
    public List<int> Bag { get; } = [];

    /// <summary>Billy's bag; <see cref="Bag"/> is Rebecca's, where pickups and given items go.</summary>
    public List<int> BillyBag { get; } = [];
    private bool _choice;
    private string? _choiceDoor;
    public List<string> Triggered { get; } = [];
    public List<(int RoomId, int Entry)> Warps { get; } = [];
    public int Teleports { get; private set; }
    public bool Invincible { get; private set; }
    public bool MessageOpen => _message;
    public int MessagesShown { get; private set; }

    public void OpenMessage()
    {
        _message = true;
        _messageFrames = 0;
        MessagesShown++;
    }
    public RoomMap Room => _room;

    /// <summary>An item on the floor: interact facing it within <see cref="PickupReach"/> opens a take prompt.</summary>
    public sealed class SimPickup(string room, int itemId, Vector3 local)
    {
        public string Room => room;
        public int ItemId => itemId;
        public Vector3 Local => local;
        public bool Taken { get; set; }
    }

    public List<SimPickup> Pickups { get; } = [];
    public float PickupReach { get; set; } = 110f;
    public int BagCapacity { get; set; } = BotProtocolConstants.BagSlotCount;
    /// <summary>The take prompt closes and opens again without giving the item (a message loop).</summary>
    public bool ReopeningPickupPrompt { get; set; }
    public int PickupPrompts { get; private set; }
    public int Controlled { get; private set; }
    private SimPickup? _pickupPrompt;
    private SimPickup? _reopenPickup;

    /// <summary>Places a pickup at the room data position of a location.</summary>
    public SimPickup AddPickup(string room, int locationId, int itemId)
    {
        var data = _catalog.Get(room)!.Pickups.First(p => p.Id == locationId);
        var pickup = new SimPickup(room, itemId, data.Position);
        Pickups.Add(pickup);
        return pickup;
    }

    public BotSnapshot Snapshot()
    {
        var s = new BotSnapshot
        {
            Version = 1,
            FrameNumber = _frame,
            GameArea = BotGameArea.Game,
            RoomId = _inUnknownRoom ? UnknownRoomId : _eventFrames > 0 && !_eventInRoom ? EventRoomId : _room.RoomId,
            LoadedRoomId = _room.RoomId,
            EntryIndex = _entry,
            ControlledChar = Controlled,
        };
        s.SetSceneCode(_room.Id);
        bool transitioning = _transitionFrames > 0 || _softlocked;
        bool paused = _message || _closingFrames > 0 || _movieFrames > 0;
        s.SnapshotFlags = BotSnapshotFlags.Valid | BotSnapshotFlags.InGameArea |
            (paused ? BotSnapshotFlags.FromLateHook : BotSnapshotFlags.FromRoomHook) |
            (transitioning ? BotSnapshotFlags.RoomLoading : _eventFrames > 0 || paused || _stalled ? 0 : BotSnapshotFlags.RoomPlayable) |
            (Invincible ? BotSnapshotFlags.Invincible : 0);
        s.Ui.DoorActive = (byte)(transitioning ? 1 : 0);
        s.Ui.EventActive = (byte)(_eventFrames > 0 ? 1 : 0);
        s.Ui.EventSkippable = (byte)(_eventFrames > 0 && !_eventUnskippable ? 1 : 0);
        s.Ui.MovieActive = (byte)(_movieFrames > 0 ? 1 : 0);
        s.Ui.MessageVisible = 1;
        s.Ui.RequestChoice = 1;
        s.Ui.MessagePhase = _message ? PlainMessagePhase ?? (_messageFrames <= MessageInputDelayFrames ? 0 : 4) : _eventFrames > 0 ? EventMessagePhase : 7;
        s.Ui.ChoiceType = -1;
        s.Ui.ChoiceCount = (byte)StaleChoiceCount;
        s.Ui.MessageGroup = 0x41000000;
        if (_examine is { } examine && !_examineClosing)
        {
            if (_pageFrames >= ExamineFadeFrames)
            {
                s.Ui.MessagePhase = 0;
                s.Ui.MessageId = 1;
            }
            if (PageWaiting)
            {
                s.Ui.MessagePhase = _pagesLeft > 1 ? 2 : 4;
                s.Ui.MessageId = _pagesLeft > 1 ? 4 : 0;
                if (examine.ChoiceCount > 0)
                {
                    // A live yes/no prompt reads RequestChoice 0, ChoiceType 0.
                    s.Ui.RequestChoice = 0;
                    s.Ui.ChoiceType = 0;
                    s.Ui.ChoiceCount = (byte)examine.ChoiceCount;
                }
            }
        }
        var stage = _room.ToStage(_local);
        s.RebeccaUnit = new BotPlayerUnit
        {
            Present = 1,
            Controlled = (byte)(Controlled == 0 ? 1 : 0),
            CharId = 0,
            Hp = 150,
            MaxHp = 150,
            PosX = stage.X,
            PosY = stage.Y,
            PosZ = stage.Z,
            Yaw = _yaw,
            RoomId = _room.RoomId,
        };
        s.BillyUnit = s.RebeccaUnit;
        s.BillyUnit.CharId = 1;
        s.BillyUnit.Controlled = (byte)(Controlled == 1 ? 1 : 0);
        for (int i = 0; i < Math.Min(Bag.Count, BotProtocolConstants.BagSlotCount); i++)
            s.RebeccaBag.SetSlot(i, new BotItemSlot { ItemId = Bag[i], Count = 1 });
        for (int i = 0; i < Math.Min(BillyBag.Count, BotProtocolConstants.BagSlotCount); i++)
            s.BillyBag.SetSlot(i, new BotItemSlot { ItemId = BillyBag[i], Count = 1 });
        int count = 0;
        foreach (var p in Pickups.Where(p => !p.Taken && string.Equals(p.Room, _room.Id, StringComparison.OrdinalIgnoreCase)).Take(BotProtocolConstants.MaxPickups))
        {
            var at = _room.ToStage(p.Local);
            s.SetPickup(count++, new BotPickupItem { Valid = 1, HasWorldPos = 1, ItemId = p.ItemId, Amount = 1, RoomId = _room.RoomId, PosX = at.X, PosY = at.Y, PosZ = at.Z });
        }
        s.PickupCount = (uint)count;
        return s;
    }

    public void Tick()
    {
        _frame++;
        if (_stalled && _stallFramesLeft > 0 && --_stallFramesLeft == 0)
            _stalled = false;
        if (_softlocked || _stalled)
            return;
        if (_transitionFrames > 0)
        {
            if (--_transitionFrames == 0 && _arrival is { } a)
            {
                _lostControl |= _loseControlOnArrival;
                _loseControlOnArrival = false;
                Place(a.Room, a.Entry);
                _arrival = null;
                _eventFrames = 0;
                _scriptedMove = _moveOnArrival;
                _moveOnArrival = null;
                if (_eventOnArrival is { Delay: 0 } now)
                    StartEvent(now);
                else
                    _pendingEvent = _eventOnArrival;
                _eventOnArrival = null;
            }
            return;
        }
        if (_scriptedMove is { } move)
        {
            _local += move;
            _scriptedMove = null;
            return;
        }
        if (_pendingWarp is { } w)
        {
            _pendingWarp = null;
            var target = _catalog.GetCanonical(w.RoomId)!;
            _arrival = (target, w.Entry);
            _eventOnArrival = WarpEvents.Remove(target.Id, out var warpEvent) ? warpEvent : null;
            _transitionFrames = WarpFrames;
            return;
        }

        if (_pendingEvent is { } pending)
        {
            _pendingEvent = pending.Delay > 1 ? pending with { Delay = pending.Delay - 1 } : null;
            if (pending.Delay == 1)
                StartEvent(pending);
        }

        var keys = _ttl > 0 ? _held : BotKeys.None;
        if (_ttl > 0 && --_ttl == 0)
            _held = BotKeys.None;
        bool interactDown = (keys & BotKeys.Interact) != 0;
        bool interactPressed = interactDown && !_interactWasDown;
        _interactWasDown = interactDown;

        bool cancelPressed = (keys & BotKeys.Cancel) != 0 && (_previousKeys & BotKeys.Cancel) == 0;
        if (cancelPressed)
            CancelPresses++;
        if (_eventFrames > 0 || _movieFrames > 0)
        {
            CinematicFramesPlayed++;
            _previousKeys = keys;
            if (interactPressed)
                InteractPressesDuringEvent++;
            if (_examine is not null)
            {
                TickExamine(interactPressed || cancelPressed);
                return;
            }
            _eventFrames = cancelPressed && !_eventUnskippable ? 0 : Math.Max(0, _eventFrames - 1);
            _movieFrames = cancelPressed ? 0 : Math.Max(0, _movieFrames - 1);
            if (_eventFrames == 0 && _noControlAfterEvent)
                _frozen = true;
            if (_framesUntilEventDoor > 0 && --_framesUntilEventDoor == 0)
            {
                _arrival = _eventDoorArrival;
                _transitionFrames = _eventDoorFrames;
            }
            return;
        }
        if (_frozen)
            return;
        if (_closingFrames > 0)
        {
            _previousKeys = keys;
            _reopenPending |= interactPressed;
            if (--_closingFrames == 0 && _reopenPickup is { } again)
            {
                _reopenPickup = null;
                OpenPickupPrompt(again);
            }
            else if (_closingFrames == 0 && _reopenPending && _messageDoor is { } reopened)
            {
                Reopened++;
                Trigger(reopened);
            }
            return;
        }
        if (_message)
        {
            _previousKeys = keys;
            if (++_messageFrames <= MessageInputDelayFrames)
                return;
            bool accepted = interactPressed && _choice;
            if (interactPressed && !NeverClosingMessages)
            {
                _message = false;
                _choice = false;
                _closingFrames = MessageCloseFrames;
                _reopenPending = false;
            }
            if (accepted && _choiceDoor is { } unlocked)
            {
                KeyDoors.Remove(unlocked);
                _choiceDoor = null;
            }
            if (accepted && !NeverClosingMessages && _pickupPrompt is { } taken)
            {
                _pickupPrompt = null;
                if (ReopeningPickupPrompt)
                    _reopenPickup = taken;
                else if (Bag.Count < BagCapacity)
                {
                    Bag.Add(taken.ItemId);
                    taken.Taken = true;
                }
            }
            return;
        }

        var model = TankSteering.Model;
        bool quickTurnKeys = (keys & (BotKeys.Back | BotKeys.Run)) == (BotKeys.Back | BotKeys.Run);
        bool quickTurnEdge = quickTurnKeys && (_previousKeys & (BotKeys.Back | BotKeys.Run)) != (BotKeys.Back | BotKeys.Run) && !_wasMoving;
        _previousKeys = keys;
        if (_quickTurnLeft > 0)
        {
            _yaw = TankSteering.WrapRad(_yaw + MathF.PI / model.QuickTurnFrames);
            _quickTurnLeft--;
            return;
        }
        if (quickTurnEdge)
        {
            QuickTurns++;
            _quickTurnLeft = model.QuickTurnFrames - 1;
            _yaw = TankSteering.WrapRad(_yaw + MathF.PI / model.QuickTurnFrames);
            return;
        }

        if ((keys & BotKeys.Forward) != 0)
        {
            if (WalkStalls.Remove(_room.Id))
            {
                _stalled = true;
                _stallFramesLeft = WalkStallFrames ?? 0;
                return;
            }
            if (WalkEvents.TryGetValue(_room.Id, out var walkFrames))
            {
                if (!RearmWalkEvents)
                    WalkEvents.Remove(_room.Id);
                StartEvent(new SimEvent(walkFrames), inRoom: true);
                return;
            }
        }

        bool moving = (keys & (BotKeys.Forward | BotKeys.Back)) != 0;
        bool running = (keys & BotKeys.Run) != 0;
        bool turning = (keys & (BotKeys.TurnLeft | BotKeys.TurnRight)) != 0 || moving;
        _turnHeld = turning ? _turnHeld + 1 : 0;
        bool turnStarted = _turnHeld > model.TurnWindUpFrames || moving;
        float turnRate = TankSteering.ToRad(moving ? model.CurveTurnRateDeg(running) : model.TurnRateDeg);
        bool curving = (keys & BotKeys.Forward) != 0 && (keys & (BotKeys.TurnLeft | BotKeys.TurnRight)) != 0;
        _wasMoving = (keys & BotKeys.Forward) != 0;
        if ((keys & BotKeys.TurnLeft) != 0 && turnStarted)
            _yaw = TankSteering.WrapRad(_yaw + turnRate);
        if ((keys & BotKeys.TurnRight) != 0 && turnStarted)
            _yaw = TankSteering.WrapRad(_yaw - turnRate);
        if ((keys & BotKeys.Forward) != 0)
        {
            RunFrames += running ? 1 : 0;
            float speed = curving ? model.CurveSpeed(running) : running ? model.RunSpeed : model.WalkSpeed;
            var direction = CameraRelativeControls ? new Vector2(0, 1) : TankSteering.Forward(_yaw);
            if (WallSlideFrames > 0)
            {
                WallSlideFrames--;
                direction = TankSteering.Forward(_yaw + TankSteering.ToRad(WallSlideDeg));
            }
            bool blocked = false;
            if (CornerHeadingDeg is float corner)
            {
                float offCorner = MathF.Abs(TankSteering.ToDeg(TankSteering.WrapRad(_yaw - TankSteering.ToRad(corner))));
                if (offCorner < 45f)
                    direction = TankSteering.Forward(_yaw + TankSteering.ToRad(WallSlideDeg));
                else if (offCorner > 135f)
                    blocked = true;
            }
            if (!blocked)
                Move(direction, speed);
        }
        if ((keys & BotKeys.Back) != 0)
            Move(-TankSteering.Forward(_yaw), model.BackSpeed);

        var xz = new Vector2(_local.X, _local.Z);
        if (interactPressed && PickupInFront(xz) is { } inFront)
        {
            OpenPickupPrompt(inFront);
            return;
        }
        var probe = xz + TankSteering.Forward(_yaw) * ProbeDistance;
        RoomDoor? fired = null;
        float best = float.MaxValue;
        foreach (var door in _room.Doors)
        {
            foreach (var binding in door.Bindings)
            {
                var zone = _room.GetZone(binding.ZoneLayer, binding.Zone);
                var interaction = DoorPlanner.InteractionOf(binding);
                if (zone is null || interaction == DoorInteraction.Press && (_local.Y < zone.Bounds.Min[1] - 40 || _local.Y > zone.Bounds.Max[1] + 40))
                    continue;
                bool fire = interaction switch
                {
                    DoorInteraction.Press => interactPressed && SegmentHits(zone, xz, probe),
                    DoorInteraction.WalkIn => Inside(zone, xz),
                    _ => false,
                };
                float distance = zone.Bounds.DistanceXZ(xz);
                if (fire && distance < best)
                {
                    best = distance;
                    fired = door;
                }
            }
        }
        if (fired is not null)
            Trigger(fired);
    }

    private SimPickup? PickupInFront(Vector2 xz)
    {
        var forward = TankSteering.Forward(_yaw);
        return Pickups
            .Where(p => !p.Taken && string.Equals(p.Room, _room.Id, StringComparison.OrdinalIgnoreCase))
            .Select(p => (Pickup: p, To: new Vector2(p.Local.X, p.Local.Z) - xz))
            .Where(x => x.To.Length() <= PickupReach && (x.To.Length() < 1f || Vector2.Dot(Vector2.Normalize(x.To), forward) >= MathF.Cos(MathF.PI / 4)))
            .OrderBy(x => x.To.Length())
            .Select(x => x.Pickup)
            .FirstOrDefault();
    }

    private void OpenPickupPrompt(SimPickup pickup)
    {
        PickupPrompts++;
        OpenMessage();
        _choice = true;
        _choiceDoor = null;
        _messageDoor = null;
        _pickupPrompt = pickup;
    }

    private bool PageWaiting => !_examineClosing && _pageFrames >= ExamineFadeFrames + PageTypingFrames;

    private void TickExamine(bool confirmPressed)
    {
        if (_examineClosing)
        {
            if (++_pageFrames >= ExamineCloseFrames)
            {
                _examine = null;
                _eventFrames = 0;
            }
            return;
        }
        if (!PageWaiting)
        {
            _pageFrames++;
            return;
        }
        if (!confirmPressed)
            return;
        _examineClosing = --_pagesLeft == 0;
        _pageFrames = _examineClosing ? 0 : ExamineFadeFrames;
    }

    private static bool SegmentHits(RoomZone zone, Vector2 from, Vector2 to)
    {
        for (int i = 0; i <= 8; i++)
        {
            if (Inside(zone, Vector2.Lerp(from, to, i / 8f)))
                return true;
        }
        return false;
    }

    private void Trigger(RoomDoor door)
    {
        string key = $"{_room.Id}/{door.DoorId}";
        Triggered.Add(key);
        _messageDoor = door;
        if (DeadDoors.Contains(key))
            return;
        if (SealedDoors.Contains(key))
        {
            OpenMessage();
            return;
        }
        if (KeyDoors.TryGetValue(key, out var item))
        {
            OpenMessage();
            _choice = Bag.Contains(item);
            _choiceDoor = _choice ? key : null;
            return;
        }
        if (ExamineDoors.TryGetValue(key, out var examine))
        {
            StartEvent(new SimEvent(int.MaxValue), inRoom: true);
            _examine = examine;
            _pagesLeft = examine.Pages;
            _pageFrames = 0;
            _examineClosing = false;
            return;
        }
        if (CrashDoors.Contains(key))
        {
            _crashed = true;
            return;
        }
        if (FreezeDoors.Contains(key))
        {
            _gameFrozen = true;
            return;
        }
        if (EventDoors.Remove(key))
        {
            _eventFrames = EventFrames;
            _eventUnskippable = false;
            _eventInRoom = false;
            return;
        }
        if (EventInsteadOfDoor.Remove(key, out var length))
        {
            StartEvent(new SimEvent(length), inRoom: true);
            return;
        }
        if (EventRoomInsteadOfDoor.Remove(key, out var roomLength))
        {
            StartEvent(new SimEvent(roomLength));
            return;
        }
        if (DoorDuringEventRoom.Remove(key, out var eventDoor))
        {
            StartEvent(new SimEvent(int.MaxValue));
            _framesUntilEventDoor = eventDoor.EventFrames;
            _eventDoorFrames = eventDoor.DoorFrames;
            _eventDoorArrival = (_catalog.Get(door.Target)!, door.TargetEntry);
            return;
        }
        if (StallDoors.Contains(key))
        {
            _stalled = true;
            return;
        }
        if (UnknownRoomDoors.Contains(key))
        {
            _inUnknownRoom = true;
            _stalled = true;
            return;
        }
        if (SoftlockDoors.Contains(key))
        {
            _softlocked = true;
            return;
        }
        var (target, entry) = Redirects.TryGetValue(key, out var r) ? r : (door.Target, door.TargetEntry);
        _arrival = (_catalog.Get(target)!, entry);
        _transitionFrames = DoorFrames;
        _loseControlOnArrival = LoseControlAfter.Contains(key);
        _moveOnArrival = MoveAfterArrival.TryGetValue(key, out var offset) ? offset : null;
        _eventOnArrival = ArrivalEvents.TryGetValue(key, out var arrivalEvent) ? arrivalEvent : null;
    }

    public void PlayEvent(int frames) => StartEvent(new SimEvent(frames), inRoom: true);

    private void StartEvent(SimEvent e, bool inRoom = false)
    {
        _noControlAfterEvent = e.ThenNoControl;
        _eventInRoom = inRoom;
        _eventFrames = e.Frames;
        _eventUnskippable = !e.Skippable;
    }

    private void Move(Vector2 direction, float speed)
    {
        var grid = Grid(_room);
        int level = grid.NearestLevel(_local.Y);
        var xz = new Vector2(_local.X, _local.Z);
        bool freeFromHere = !grid.IsWalkable(level, grid.CellOf(xz));
        var step = direction * speed;
        foreach (var candidate in new[] { xz + step, xz + new Vector2(step.X, 0), xz + new Vector2(0, step.Y) })
        {
            // A diagonal link crosses the corner between two cells that are not walkable.
            if (freeFromHere || grid.IsWalkable(level, grid.CellOf(candidate)) || grid.NearDiagonalLink(level, candidate, grid.CellSize / 2)
                || InWalkInZone(candidate))
            {
                _local = new Vector3(candidate.X, _local.Y, candidate.Y);
                return;
            }
        }
    }

    private bool InWalkInZone(Vector2 p) =>
        _room.Doors.SelectMany(d => d.Bindings)
            .Where(b => DoorPlanner.InteractionOf(b) == DoorInteraction.WalkIn)
            .Select(b => _room.GetZone(b.ZoneLayer, b.Zone))
            .Any(z => z is not null && z.Bounds.DistanceXZ(p) <= 60);

    private void Place(RoomMap room, int entry)
    {
        _room = room;
        _entry = entry;
        var e = room.GetEntry(entry);
        _local = e?.Position ?? Vector3.Zero;
        _yaw = TankSteering.ToRad(e?.HeadingDeg ?? 0);
        _frozen = _lostControl || NoControlEntries.Contains($"{room.Id}:{entry}");
        _quickTurnLeft = 0;
        _closingFrames = 0;
        if (MovieArrivals.Contains($"{room.Id}:{entry}"))
            _movieFrames = MovieFrames;
    }

    private WalkGrid Grid(RoomMap room)
    {
        if (!_grids.TryGetValue(room, out var grid))
            _grids[room] = grid = new WalkGrid(room.Floor);
        return grid;
    }

    private static bool Inside(RoomZone zone, Vector2 p) =>
        p.X >= zone.Bounds.Min[0] && p.X <= zone.Bounds.Max[0] && p.Y >= zone.Bounds.Min[2] && p.Y <= zone.Bounds.Max[2];

    public void Press(BotKeys keys, int frames)
    {
        _held = keys;
        _ttl = frames;
    }

    public void Release()
    {
        _held = BotKeys.None;
        _ttl = 0;
    }

    public bool QueueWarp(int roomId, int entry)
    {
        Warps.Add((roomId, entry));
        if (_catalog.GetCanonical(roomId) is null)
            return false;
        _pendingWarp = (roomId, entry);
        return true;
    }

    public void Teleport(Vector3 stage, float yaw)
    {
        Teleports++;
        _local = _room.ToLocal(stage);
        _yaw = yaw;
    }

    public void SetInvincible(bool enabled) => Invincible = enabled;

    public BotSnapshot? WaitFrame(uint afterFrame)
    {
        if (afterFrame > _frame + 100_000 || _gameFrozen)
            return null;
        while (_frame <= afterFrame)
            Tick();
        return Snapshot();
    }

    public Task<BotSnapshot> GetSnapshotAsync(CancellationToken cancellationToken = default) => Task.FromResult(Snapshot());

    public Task<BotSnapshot?> WaitFrameAsync(uint afterFrame, uint timeoutMs, CancellationToken cancellationToken = default) =>
        _crashed ? throw new IOException("Bot pipe closed before the full message was received.") : Task.FromResult(WaitFrame(afterFrame));

    public Task PressAsync(BotKeys keys, int frames, CancellationToken cancellationToken = default)
    {
        Press(keys, frames);
        return Task.CompletedTask;
    }

    public Task ReleaseAsync(CancellationToken cancellationToken = default)
    {
        Release();
        return Task.CompletedTask;
    }

    public Task WarpAsync(int roomId, int entry, CancellationToken cancellationToken = default)
    {
        QueueWarp(roomId, entry);
        return Task.CompletedTask;
    }

    public Task TeleportAsync(Vector3 stagePosition, float yawRad, CancellationToken cancellationToken = default)
    {
        Teleport(stagePosition, yawRad);
        return Task.CompletedTask;
    }

    public Task ClearBagAsync(CancellationToken cancellationToken = default)
    {
        Bag.Clear();
        return Task.CompletedTask;
    }

    public Task GiveItemAsync(int itemId, int count, CancellationToken cancellationToken = default)
    {
        Bag.Add(itemId);
        return Task.CompletedTask;
    }

    public Task SwitchCharacterAsync(int charIndex, CancellationToken cancellationToken = default)
    {
        Controlled = charIndex;
        return Task.CompletedTask;
    }

    public Task SetInvincibleAsync(bool enabled, CancellationToken cancellationToken = default)
    {
        SetInvincible(enabled);
        return Task.CompletedTask;
    }
}
