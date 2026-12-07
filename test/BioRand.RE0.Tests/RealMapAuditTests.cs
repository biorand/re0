using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>
/// Regression tests for the softlocks found by auditing the real map against the game data
/// (biorand/re0 issues 52-56). Each one fails on the map as it was before the fix.
/// </summary>
[Collection(SeedTestCollection.Name)]
public sealed class RealMapAuditTests
{
    private static readonly Map RealMap = Map.LoadEmbedded();

    /// <summary>
    /// Key item ids the train service lift (re0hd.exe 0x00CC6F20) accepts.
    /// </summary>
    private static readonly int[] ServiceLiftKeys = [57, 58, 64, 65, 75, 77, 103, 107, 113, 114, 122, 125];

    // ---------------------------------------------------------------- #52 tr0c leech-egg walls

    [Fact]
    public void Tr0c_WestHalfIsClosedWithoutConductorsKey()
    {
        // Without the Conductor's Key (tr03 ladder) the west half of tr0c, and tr0b and tr0d
        // behind it, can not be reached: the other way in (tr0e) needs the Hookshot, which is
        // behind the Panel Opener in tr0b.
        var (completed, log) = PlaythroughChecker.Run(RealMap, Vanilla().Where(x => x.ItemId != 65));
        Assert.False(completed);
        Assert.DoesNotContain(log, x => x is "Enter tr0b" or "Enter tr0d" or "Enter tr0c-west");
    }

    [Fact]
    public void Tr0c_ConductorsKeyBehindTheWallsIsNotCompletable()
    {
        var tr0d = LocationsIn("tr0d").First();
        var (completed, _) = PlaythroughChecker.Run(RealMap, Move(Vanilla(), 65, tr0d));
        Assert.False(completed);
    }

    // ---------------------------------------------------------------- #53 ch05/15 second coil

    [Fact]
    public void Ch05_SecondOutputRegCoilIsKept()
    {
        // ch03 T2 spawns this coil when the cable car leaves and turns the power off again, so
        // Rebecca needs it to ride the car.
        var (room, location) = RealMap.AllItemLocations.Single(x => x.Room.GameId == "ch05" && x.Location.Id == 15);
        Assert.Equal(93, location.Item);
        Assert.True(location.Fixed);
        Assert.True(location.Optional);
        Assert.DoesNotContain(93, MapValidator.GetFixedKeys(RealMap));

        var id = location.GetLocationId(room);
        for (var seed = 0; seed < 20; seed++)
        {
            var generation = Re0Generator.Generate(RealMap, TestMaps.DefaultConfig(RealMap), seed);
            Assert.Equal(93, generation.Placements.Single(x => x.Location == id).ItemId);
            Assert.DoesNotContain(new KeyRandomizer().Randomize(RealMap, new Rng(seed)).Placements, x => x.Location == id);
        }
    }

    // ---------------------------------------------------------------- #54 ch05 cage

    [Fact]
    public void Ch05_CageIsOnlyEnteredByHookshot()
    {
        var cage = RealMap.Rooms.Values.Single(r => r.GameId == "ch05" && r.Items.Any(i => i.Id == 15));
        Assert.Equal([15, 17], cage.Items.Select(x => x.Id).Order());
        Assert.Contains(cage.Flags, x => x.Name == "cable-car-power");

        // Every way in is the Hookshot from ch03, or the gate that only opens from inside.
        var ways = RealMap.Rooms.Values.SelectMany(r => r.Doors.Select(d => (Room: r, Door: d))).Where(x => x.Door.Target == cage.Key).ToArray();
        Assert.NotEmpty(ways);
        foreach (var (room, door) in ways)
        {
            if (door.Kind == DoorKinds.Locked)
                continue;
            Assert.Equal("ch03", room.Key);
            Assert.Contains("item(104)", door.Requires);
        }

        // The rest of the pickups are in the machine room, which the ladder only reaches once
        // the ch03 lever has lowered the bridge.
        var machineRoom = RealMap.GetRoom("ch05")!;
        Assert.Equal([16, 18, 19, 20], machineRoom.Items.Select(x => x.Id).Order());
        var ladder = RealMap.GetRoom("ch03")!.Doors.Single(x => x.Target == "ch05");
        Assert.Contains("flag(ch05-bridge)", ladder.Requires);
    }

    // ---------------------------------------------------------------- #55 sh09 cargo lift

    [Fact]
    public void Sh09_FirstFloorNeedsTheKnightDoors()
    {
        // The Battery slot and the lift switch are on 1F, so 1F can not be reached from 3F
        // before the knight doors (MO Disk) are open, even with the Battery in the main hall.
        var placements = Move(Vanilla(), 94, "sh00/0").Where(x => x.ItemId != 124);
        var (completed, log) = PlaythroughChecker.Run(RealMap, placements);
        Assert.False(completed);
        Assert.DoesNotContain("Enter sh09-1f", log);
    }

    [Fact]
    public void Sh09_ThirdFloorPickupsNeedNoLift()
    {
        var thirdFloor = RealMap.GetRoom("sh09")!;
        Assert.Equal([6, 7], thirdFloor.Items.Select(x => x.Id).Order());
        Assert.All(thirdFloor.Items, x => Assert.Empty(x.Requires));
        Assert.Contains(RealMap.GetRoom("sh09-1f")!.Flags, x => x.Name == "cargo-lift");
    }

    // ---------------------------------------------------------------- #56 tr11 pantry

    [Fact]
    public void Tr11_PantryKeysFitTheServiceLift()
    {
        SeedParallel.For(1000, seed =>
        {
            var result = new KeyRandomizer().Randomize(RealMap, new Rng(seed));
            foreach (var placement in result.Placements.Where(x => RealMap.GetRoom(x.Room)!.GameId == "tr11"))
                Assert.Contains(placement.ItemId, ServiceLiftKeys);
        });
    }

    [Fact]
    public void Tr11_PanelOpenerInThePantryIsNotCompletable()
    {
        // Before the Ice Pick the only way out of the pantry is the service lift, which does
        // not take the Panel Opener.
        var (room, location) = RealMap.AllItemLocations.Single(x => x.Room.GameId == "tr11" && x.Location.Id == 1);
        var pantry = location.GetLocationId(room);
        var (completed, log) = PlaythroughChecker.Run(RealMap, Move(Vanilla(), 82, pantry));
        Assert.False(completed);
        Assert.Contains(log, x => x.StartsWith($"Panel Opener at {pantry} can not leave", StringComparison.Ordinal));
    }

    [Fact]
    public void Tr11_DropTrapsTheCharacterUntilTheIcePickArrives()
    {
        // The drop from the roof is one way (tr11 T3, flag 92). Whoever drops waits in the pantry
        // while the partner fetches the Ice Pick (tr03 with the Conductor's Key sent down the
        // service lift) and sends it up.
        var (completed, log) = PlaythroughChecker.Run(RealMap, Vanilla());
        Assert.True(completed, string.Join("\n", log));
        Assert.Contains(log, x => x.EndsWith(" is trapped in tr11-pantry", StringComparison.Ordinal));
        Assert.Contains(log, x => x.EndsWith(" gets out of tr11-pantry", StringComparison.Ordinal));
    }

    [Fact]
    public void Tr11_DropNeedsTheIcePickRouteWithoutTheTrappedCharacter()
    {
        // If the way to the Ice Pick needed both characters, the map's plain edge would hide the
        // softlock. The checker's drop model must catch it.
        var map = Map.LoadEmbedded();
        foreach (var (from, to) in new[] { ("tr02", "tr03"), ("tr03", "tr02"), ("tr06", "tr0e") })
        {
            var door = map.GetRoom(from)!.Doors.Single(x => x.Target == to);
            door.Requires = [.. door.Requires, "character(rebecca)", "character(billy)"];
        }
        var vanilla = Vanilla().ToArray();
        Assert.True(PlaythroughChecker.Run(map, vanilla, drops: []).Completed);

        var (completed, log) = PlaythroughChecker.Run(map, vanilla);
        Assert.False(completed);
        Assert.Contains(log, x => x.StartsWith("Stuck: ", StringComparison.Ordinal) && x.EndsWith(" is trapped in tr11-pantry.", StringComparison.Ordinal));
    }

    // ---------------------------------------------------------------- #57 bt02 turntable, bt01

    [Fact]
    public void Bt02_TurntableDropTrapsRebeccaUntilTheElevatorKey()
    {
        // bt02 T5 lowers the turntable with Rebecca on it to B4F, and it doesn't go back up (T7).
        // B4F is left by the elevator once the Elevator Key is used there (T12). In vanilla the
        // key is on B4F (bt02/4).
        var (completed, log) = PlaythroughChecker.Run(RealMap, Vanilla());
        Assert.True(completed, string.Join("\n", log));
        Assert.Contains("rebecca is trapped in bt02-b4f", log);
        Assert.Contains("rebecca gets out of bt02-b4f", log);
        Assert.Contains("Enter bt01", log);
    }

    [Theory]
    [InlineData("bt00/0")]
    [InlineData("bt04/1")]
    public void Bt02_ElevatorKeyAboveTheTurntableIsNotCompletable(string location)
    {
        // Rebecca can lower the turntable without the Elevator Key, and then can not get back up.
        var (completed, log) = PlaythroughChecker.Run(RealMap, Move(Vanilla(), 67, location));
        Assert.False(completed);
        Assert.Contains("Stuck: rebecca is trapped in bt02-b4f.", log);
    }

    [Fact]
    public void Bt02_ElevatorKeyIsAlwaysBelowTheTurntable()
    {
        // The oneway edge makes the route finder fork at B4F with only the keys every way there
        // needs, so the Elevator Key has to be found on B4F.
        for (var seed = 0; seed < 1000; seed++)
        {
            var result = new KeyRandomizer().Randomize(RealMap, new Rng(seed));
            Assert.Equal("bt02-b4f", result.Placements.Single(x => x.ItemId == 67).Room);
        }
    }

    [Fact]
    public void Bt01_PickupsAreRouted()
    {
        // pl19 T3 at Lv2 (flag 266) opens bt01:1, and bt01 T1 unlocks the door to bt00 (flag 39).
        var bt01 = RealMap.GetRoom("bt01")!;
        Assert.Equal(4, bt01.Items.Count());
        Assert.All(bt01.Items, x => Assert.False(x.Optional));
        Assert.Equal(DoorKinds.Unlock, bt01.Doors.Single(x => x.Target == "bt00").Kind);
        Assert.Equal(DoorKinds.Locked, RealMap.GetRoom("bt00")!.Doors.Single(x => x.Target == "bt01").Kind);
    }

    /// <summary>
    /// Vanilla key placements of every routed location.
    /// </summary>
    private static IEnumerable<ItemPlacement> Vanilla() =>
        RealMap.AllItemLocations
            .Where(x => !x.Location.Optional && x.Location.Item is int id && RealMap.GetItem(id)!.IsKey)
            .Select(x => new ItemPlacement(x.Location.GetLocationId(x.Room), x.Room.Key, x.Location.Id, x.Location.Item!.Value, 1, true));

    private static IEnumerable<string> LocationsIn(string roomKey)
    {
        var room = RealMap.GetRoom(roomKey) ?? throw new InvalidOperationException($"No room {roomKey}");
        return room.Items.Select(x => x.GetLocationId(room));
    }

    /// <summary>
    /// Moves a key to another location, swapping it with the key that was there, if any.
    /// </summary>
    private static List<ItemPlacement> Move(IEnumerable<ItemPlacement> placements, int itemId, string to)
    {
        var list = placements.ToList();
        var moved = list.Single(x => x.ItemId == itemId);
        var target = list.FirstOrDefault(x => x.Location == to);
        list.Remove(moved);
        if (target != null)
        {
            list.Remove(target);
            list.Add(target with { Location = moved.Location, Room = moved.Room, LocationId = moved.LocationId });
        }
        var slash = to.IndexOf('/');
        list.Add(moved with { Location = to, Room = to[..slash], LocationId = int.Parse(to[(slash + 1)..]) });
        return list;
    }
}
