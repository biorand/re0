using System.Numerics;
using IntelOrca.Biohazard.BioRand.RE0.Bot.Playthrough;
using IntelOrca.Biohazard.BioRand.RE0.BotChannel;

namespace IntelOrca.Biohazard.BioRand.RE0.Bot;

public sealed record ActionResult(StepOutcome Outcome, string Detail, int Frames = 0, int WallMs = 0);

/// <summary>
/// Actions for a playthrough: from where the player stands, without warps, teleports or given items.
/// </summary>
public sealed partial class DoorSweeper
{
    private const int PickupAttempts = 3;

    /// <summary>Checks every snapshot of the running step; set by the playthrough runner.</summary>
    internal StepWatchdog? Watchdog { get; set; }

    public BotSnapshot Last => _last;

    public async Task<BotSnapshot> RefreshAsync(CancellationToken ct)
    {
        _last = await _game.GetSnapshotAsync(ct).ConfigureAwait(false);
        return _last;
    }

    /// <summary>
    /// Walks from where the player stands to the door and goes through it. The result's outcome is
    /// the door sweep's (Pass, WrongTarget, ...).
    /// </summary>
    public async Task<DoorSweepResult> WalkDoorAsync(ExpectedDoor expected, CancellationToken ct)
    {
        var result = NewResult(expected);
        uint startFrame = _last.FrameNumber;
        var clock = System.Diagnostics.Stopwatch.StartNew();
        _current = result;
        _pausedMessagePresses = 0;
        try
        {
            if (!await RegainControlAsync(result, ct).ConfigureAwait(false))
            {
                result.Outcome = DoorOutcome.Softlock;
                result.Detail = AppendDetail(result.Detail, "no control before the door");
                return result;
            }
            if (!MatchesRoom(_last, expected.Room))
            {
                result.Outcome = DoorOutcome.Unreachable;
                result.Detail = AppendDetail(result.Detail, $"the player is in {_last.GetSceneCode()}:{_last.EntryIndex}, not {expected.Room.Id}");
                return result;
            }
            var scene = SceneMap(_last, expected.Room);
            result.Scene = scene.Id;
            result.FromEntry = _last.EntryIndex;
            var door = scene.Doors.FirstOrDefault(d => d.DoorId == expected.Door.DoorId) ?? expected.Door;
            var plan = DoorPlanner.Plan(scene, door);
            result.Binding = plan.Binding?.CondName ?? "";
            if (!plan.IsPlayable)
            {
                result.Outcome = DoorOutcome.Unreachable;
                result.Detail = AppendDetail(result.Detail, plan.Problem ?? "no plan for the door");
                return result;
            }
            if (!CanControlCharacter(door.Character))
            {
                result.Outcome = DoorOutcome.Unreachable;
                result.Detail = AppendDetail(result.Detail, $"door is for character '{door.Character}'");
                return result;
            }
            if (_options.CheckControls && !_controlsChecked)
            {
                await CheckControlsAsync(ct).ConfigureAwait(false);
                _controlsChecked = true;
            }
            await WalkThroughDoorAsync(expected, plan, scene, result, ct).ConfigureAwait(false);
        }
        catch (DoorStuckException ex)
        {
            result.Outcome = DoorOutcome.Error;
            result.Stuck = true;
            result.Detail = AppendDetail(result.Detail, $"stuck: {ex.Message}");
            await _game.ReleaseAsync(ct).ConfigureAwait(false);
        }
        finally
        {
            _current = null;
            result.Frames = (int)(_last.FrameNumber - startFrame);
            result.WallMs = (int)clock.ElapsedMilliseconds;
        }
        return result;
    }

    /// <summary>
    /// Walks next to the item, faces it, presses interact and confirms the take prompt, then checks
    /// that the item reached a bag.
    /// </summary>
    public async Task<ActionResult> PickUpAsync(RoomMap room, int locationId, int itemId, CancellationToken ct)
    {
        var result = new DoorSweepResult { Room = room.Id, Door = -1, Expected = $"item {itemId}" };
        uint startFrame = _last.FrameNumber;
        var clock = System.Diagnostics.Stopwatch.StartNew();
        _current = result;
        _pausedMessagePresses = 0;
        StepOutcome outcome;
        string detail;
        try
        {
            (outcome, detail) = await PickUpCoreAsync(room, locationId, itemId, result, ct).ConfigureAwait(false);
        }
        catch (DoorStuckException ex)
        {
            (outcome, detail) = (StepOutcome.Stuck, ex.Message);
            await _game.ReleaseAsync(ct).ConfigureAwait(false);
        }
        finally
        {
            _current = null;
        }
        return new ActionResult(outcome, AppendDetail(result.Detail, detail), (int)(_last.FrameNumber - startFrame), (int)clock.ElapsedMilliseconds);
    }

    private async Task<(StepOutcome, string)> PickUpCoreAsync(RoomMap room, int locationId, int itemId, DoorSweepResult result, CancellationToken ct)
    {
        if (!await RegainControlAsync(result, ct).ConfigureAwait(false))
            return (StepOutcome.Stuck, "no control before the pickup");
        if (!MatchesRoom(_last, room))
            return (StepOutcome.Unreachable, $"the player is in {_last.GetSceneCode()}:{_last.EntryIndex}, not {room.Id}");
        var scene = SceneMap(_last, room);
        int before = CountInBags(_last, itemId);
        var data = scene.Pickups.FirstOrDefault(p => p.Id == locationId) ?? room.Pickups.FirstOrDefault(p => p.Id == locationId);
        var live = FindLivePickup(_last, scene, itemId, data?.Position);
        if (live is null && data is not null && _last.PickupCount > 0)
        {
            return (StepOutcome.Unreachable, $"item {itemId} is not among the room's pickups" +
                (data.SpawnFlag != 0 ? $" (location {locationId} appears with flag {data.SpawnFlag})" : ""));
        }
        if (IsBagFull(_last, out var held))
            return (StepOutcome.Error, $"bag full: {held}; no slot for item {itemId}");

        var grid = new WalkGrid(scene.Floor);
        var plan = PickupPlanner.Plan(scene, locationId, grid, live);
        if (!plan.IsPlayable)
            return (StepOutcome.Unreachable, plan.Problem ?? "no plan for the item");
        var nav = await NavigateAsync(plan.ToNavGoal(), grid, scene, result, ct).ConfigureAwait(false);
        switch (nav)
        {
            case NavResult.Transitioned:
                return (StepOutcome.WrongTarget, $"left the room for {_last.GetSceneCode()}:{_last.EntryIndex} on the way to the item");
            case NavResult.Stuck:
                return (StepOutcome.Stuck, "the game stopped being playable on the way to the item");
            case NavResult.Failed:
                return (StepOutcome.Unreachable, "steering did not reach the item");
        }

        for (int attempt = 0; attempt < PickupAttempts; attempt++)
        {
            await FaceAsync(scene, plan.FacePoint(LocalXZ(scene)), ct).ConfigureAwait(false);
            if (attempt == 1)
                await StepAsync(BotKeys.Forward, 8, ct).ConfigureAwait(false);
            else if (attempt == 2)
                await StepAsync(BotKeys.Back, 6, ct).ConfigureAwait(false);
            if (attempt > 0)
                await FaceAsync(scene, plan.FacePoint(LocalXZ(scene)), ct).ConfigureAwait(false);
            Watchdog?.ActionPress($"pickup {room.Id}/{locationId}");
            await TapAsync(BotKeys.Interact, ct).ConfigureAwait(false);
            var response = await AfterInteractAsync(scene.RoomId, result, ct).ConfigureAwait(false);
            if (response == DoorResponse.Transition)
                return (StepOutcome.WrongTarget, $"the press took the player to {_last.GetSceneCode()}:{_last.EntryIndex}");
            if (response == DoorResponse.Stuck)
                return (StepOutcome.Stuck, "no control after the press");
            if (CountInBags(_last, itemId) > before)
                return (StepOutcome.Pass, $"took item {itemId} after {attempt + 1} press{(attempt == 0 ? "" : "es")}");
        }
        return (StepOutcome.Unreachable, $"pressed {PickupAttempts} times facing the item; item {itemId} did not reach a bag");
    }

    /// <summary>
    /// Takes control of <paramref name="character"/> with the debug switch and checks it.
    /// </summary>
    public async Task<ActionResult> SwitchPartnerAsync(string character, CancellationToken ct)
    {
        int index = character == "billy" ? 1 : 0;
        if (_last.ControlledChar == index)
            return new ActionResult(StepOutcome.Pass, $"already {character}");
        uint startFrame = _last.FrameNumber;
        await _game.SwitchCharacterAsync(index, ct).ConfigureAwait(false);
        for (int i = 0; i < 60 && _last.ControlledChar != index; i++)
            await NextAsync(1, ct).ConfigureAwait(false);
        int frames = (int)(_last.FrameNumber - startFrame);
        return _last.ControlledChar == index
            ? new ActionResult(StepOutcome.Pass, $"switched to {character}", frames)
            : new ActionResult(StepOutcome.Error, $"still controlling character {_last.ControlledChar} after the switch", frames);
    }

    /// <summary>Slots holding the item (both bags), weighted above their total count.</summary>
    public static int CountInBags(in BotSnapshot s, int itemId)
    {
        int result = 0;
        foreach (var bag in new[] { s.RebeccaBag, s.BillyBag })
        {
            for (int i = 0; i < BotProtocolConstants.BagSlotCount; i++)
            {
                var slot = bag.GetSlot(i);
                if (slot.ItemId == itemId)
                    result += 1000 + slot.Count;
            }
        }
        return result;
    }

    /// <summary>
    /// The controlled character's bag has no empty slot. Route pickups are keys, which take a slot
    /// each, so a slot already holding the same item does not count as room for it.
    /// </summary>
    public static bool IsBagFull(in BotSnapshot s, out string held)
    {
        var bag = s.ControlledChar == 1 ? s.BillyBag : s.RebeccaBag;
        var items = new List<int>();
        bool free = false;
        for (int i = 0; i < BotProtocolConstants.BagSlotCount; i++)
        {
            var slot = bag.GetSlot(i);
            free |= slot.ItemId == 0;
            items.Add(slot.ItemId);
        }
        held = string.Join(",", items);
        return !free;
    }

    /// <summary>
    /// The item's position (scene coordinates) from the game's pickup list: the pickup with the item id
    /// nearest the room data's position, preferring pickups of the current room.
    /// </summary>
    public static Vector3? FindLivePickup(in BotSnapshot s, RoomMap scene, int itemId, Vector3? near)
    {
        var candidates = new List<(BotPickupItem Item, Vector3 Local)>();
        int count = (int)Math.Min(s.PickupCount, (uint)BotProtocolConstants.MaxPickups);
        for (int i = 0; i < count; i++)
        {
            var p = s.GetPickup(i);
            if (p.Valid == 0 || p.HasWorldPos == 0 || p.ItemId != itemId)
                continue;
            candidates.Add((p, scene.ToLocal(new Vector3(p.PosX, p.PosY, p.PosZ))));
        }
        int roomId = s.RoomId;
        if (candidates.Any(c => c.Item.RoomId == roomId))
            candidates.RemoveAll(c => c.Item.RoomId != roomId);
        if (candidates.Count == 0)
            return null;
        if (near is not Vector3 n)
            return candidates[0].Local;
        return candidates.OrderBy(c => Vector2.Distance(new Vector2(c.Local.X, c.Local.Z), new Vector2(n.X, n.Z))).First().Local;
    }
}
