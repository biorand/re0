using System.IO.Pipes;
using System.Numerics;
using System.Text.Json;
using IntelOrca.Biohazard.BioRand.RE0.Bot;
using IntelOrca.Biohazard.BioRand.RE0.BotChannel;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests.Bot;

public class DoorSweepTests
{
    private static readonly Lazy<RoomCatalog> s_catalog = new(() => RoomCatalog.LoadDirectory(RoomsDirectory()));

    private static RoomCatalog Catalog => s_catalog.Value;

    [Fact]
    public void WalkGrid_DecodesTr05AndMapsCells()
    {
        var room = Catalog.Get("tr05")!;
        var grid = new WalkGrid(room.Floor);

        Assert.Equal(2, grid.LevelCount);
        Assert.Equal(21, grid.WalkableCount(0));
        Assert.Equal(5, grid.WalkableCount(1));
        var cell = grid.CellOf(new Vector2(71, 188));
        Assert.Equal(new Cell(2, 7), cell);
        Assert.Equal(new Vector2(62.5f, 187.5f), grid.CenterOf(cell));
        Assert.True(grid.IsWalkable(0, cell));
        Assert.False(grid.IsWalkable(0, new Cell(-1, 0)));
    }

    [Fact]
    public void WalkGrid_NearestLevelPrefersTheClosestFloorAmongOverlappingLevels()
    {
        var grid = new WalkGrid(Catalog.Get("tr0c")!.Floor);
        Assert.Equal(0, grid.LevelY(grid.NearestLevel(-0.231f)));
        Assert.Equal(-125, grid.LevelY(grid.NearestLevel(-125)));
    }

    [Theory]
    [InlineData(0, 10, 0)]
    [InlineData(10, 0, 90)]
    [InlineData(0, -10, 180)]
    [InlineData(-10, 0, -90)]
    public void TankSteering_HeadingIsZeroAlongPlusZAndPositiveTowardPlusX(float dx, float dz, float expectedDeg)
    {
        float heading = TankSteering.ToDeg(TankSteering.HeadingTo(Vector2.Zero, new Vector2(dx, dz)));
        Assert.Equal(expectedDeg, MathF.Abs(expectedDeg) == 180 ? MathF.Abs(heading) : heading, 3);
        var forward = TankSteering.Forward(TankSteering.ToRad(expectedDeg));
        Assert.Equal(dx / 10, forward.X, 3);
        Assert.Equal(dz / 10, forward.Y, 3);
    }

    [Fact]
    public void TankSteering_RunsCurvesAndQuickTurnsTowardTheTarget()
    {
        var model = TankSteering.Model;

        var turnLeft = TankSteering.Steer(Vector2.Zero, 0, new Vector2(100, 0), 10, model);
        Assert.Equal(BotKeys.TurnLeft, turnLeft.Keys);
        Assert.Equal(SteerKind.TurnInPlace, turnLeft.Kind);

        var turnRight = TankSteering.Steer(Vector2.Zero, 0, new Vector2(-100, 0), 10, model);
        Assert.Equal(BotKeys.TurnRight, turnRight.Keys);

        var curve = TankSteering.Steer(Vector2.Zero, 0, new Vector2(30, 100), 10, model);
        Assert.Equal(BotKeys.Forward | BotKeys.TurnLeft | BotKeys.Run, curve.Keys);
        Assert.Equal(SteerKind.Curve, curve.Kind);

        var run = TankSteering.Steer(Vector2.Zero, 0, new Vector2(0, 300), 10, model);
        Assert.Equal(BotKeys.Forward | BotKeys.Run, run.Keys);
        Assert.Equal(TankSteering.MaxStraightFrames, run.Frames);

        var walk = TankSteering.Steer(Vector2.Zero, 0, new Vector2(0, 100), 10, model, allowRun: false);
        Assert.Equal(BotKeys.Forward, walk.Keys);

        var quick = TankSteering.Steer(Vector2.Zero, 0, new Vector2(0, -100), 10, model);
        Assert.Equal(SteerKind.QuickTurn, quick.Kind);
        Assert.Equal(BotKeys.Back | BotKeys.Run, quick.Keys);
        Assert.True(quick.KeyFrames < quick.Frames);

        Assert.True(TankSteering.Steer(Vector2.Zero, 0, new Vector2(0, 5), 10, model).IsIdle);
        Assert.True(TankSteering.Face(TankSteering.ToRad(179), TankSteering.ToRad(-179), model).IsIdle);
        Assert.Equal(BotKeys.TurnRight, TankSteering.Face(TankSteering.ToRad(-170), TankSteering.ToRad(170), model).Keys);
    }

    [Fact]
    public void TankSteering_SkipsTheWindUpWhenAlreadyTurning()
    {
        var model = TankSteering.Model;
        var cold = TankSteering.Face(0, TankSteering.ToRad(30), model);
        var warm = TankSteering.Face(0, TankSteering.ToRad(30), model, BotKeys.TurnLeft);
        Assert.Equal(model.TurnWindUpFrames, cold.Frames - warm.Frames);
    }

    [Fact]
    public void PathPlanner_GoesAroundWallsWithoutCuttingCorners()
    {
        var grid = SyntheticGrid(
            "......",
            ".####.",
            ".#....",
            ".#.##.",
            "......");
        var start = new Cell(2, 2);
        var goal = new Cell(2, 0);
        var path = PathPlanner.FindPath(grid, 0, start, new HashSet<Cell> { goal });

        Assert.NotNull(path);
        Assert.Equal(start, path![0]);
        Assert.Equal(goal, path[^1]);
        for (int i = 1; i < path.Count; i++)
        {
            var a = path[i - 1];
            var b = path[i];
            Assert.True(grid.IsWalkable(0, b));
            if (a.X != b.X && a.Z != b.Z)
            {
                Assert.True(grid.IsWalkable(0, new Cell(b.X, a.Z)));
                Assert.True(grid.IsWalkable(0, new Cell(a.X, b.Z)));
            }
        }

        var waypoints = PathPlanner.Smooth(grid, 0, grid.CenterOf(start), path);
        Assert.True(waypoints.Count < path.Count);
        var previous = grid.CenterOf(start);
        foreach (var w in waypoints)
        {
            Assert.True(grid.HasLineOfSight(0, previous, w));
            previous = w;
        }
        Assert.Null(PathPlanner.FindPath(grid, 0, start, new HashSet<Cell> { new(1, 1) }));
    }

    [Fact]
    public void DoorPlanner_Tr05DoorIsPressedFromEntry0()
    {
        var room = Catalog.Get("tr05")!;
        var plan = DoorPlanner.Plan(room, room.Doors.Single());

        Assert.True(plan.IsPlayable);
        Assert.Equal(DoorInteraction.Press, plan.Interaction);
        Assert.Equal(0, plan.Level);
        Assert.NotEmpty(plan.Goals);
        Assert.Equal(0, plan.Routes[0].Entry.Index);
        var grid = new WalkGrid(room.Floor);
        Assert.All(plan.Goals, g => Assert.True(plan.Zone!.Bounds.DistanceXZ(grid.CenterOf(g)) <= DoorPlanner.PressReach));
    }

    [Fact]
    public void DoorPlanner_SkipsDoorsBotV0CannotOpen()
    {
        var room = Catalog.Get("ch01")!;
        var plan = DoorPlanner.Plan(room, room.Doors.Single(d => d.DoorId == 2));
        Assert.False(plan.IsPlayable);
        Assert.Contains("DirectUseItem", plan.Problem);
    }

    [Fact]
    public void DoorPlanner_PlansNearlyEveryCanonicalDoor()
    {
        var plans = Catalog.CanonicalRooms.SelectMany(r => r.Doors.Select(d => DoorPlanner.Plan(r, d))).ToList();
        Assert.Equal(245, plans.Count);
        Assert.True(plans.Count(p => p.IsPlayable) >= 235, $"{plans.Count(p => p.IsPlayable)} plannable doors");
        Assert.True(plans.Count(p => p.IsPlayable && p.Routes.Count > 0) >= 233);
    }

    [Fact]
    public void ExpectedDoors_OverlaySpoilerChanges()
    {
        var spoiler = """
            {"doors":[
              {"room":"tr05","door":0,"oldTarget":"tr02","oldTargetEntry":4,"newTarget":"tr07","newTargetEntry":1,"sealed":false},
              {"room":"tr07","door":1,"oldTarget":"tr08","oldTargetEntry":0,"newTarget":null,"newTargetEntry":null,"sealed":true}
            ],"rooms":["tr05","tr07"]}
            """;
        var changes = ExpectedDoors.ReadSpoilerDoors(spoiler);
        var doors = ExpectedDoors.Build(Catalog, ["tr05", "tr07"], changes);

        var tr05 = doors.Single(d => d.Key == "tr05/0");
        Assert.True(tr05.Randomized);
        Assert.Equal("tr07:1", tr05.ExpectedText);
        Assert.Equal(7, tr05.TargetRoomId);
        var sealedDoor = doors.Single(d => d.Key == "tr07/1");
        Assert.True(sealedDoor.Sealed);
        Assert.Equal("sealed", sealedDoor.ExpectedText);
        Assert.All(doors.Where(d => d.Key is not ("tr05/0" or "tr07/1")), d => Assert.False(d.Randomized));
        Assert.Equal(["tr05", "tr07"], ExpectedDoors.ReadSpoilerRooms(spoiler));
    }

    [Fact]
    public async Task Sweep_PassesVanillaDoorsInTrainRooms()
    {
        var game = new SimulatedGame(Catalog, "tr07", 0);
        var doors = ExpectedDoors.Build(Catalog, ["tr05", "tr07", "tr0c"], []).Where(d => d.Key != "tr0c/3").ToList();
        var report = await new DoorSweeper(game, Catalog).RunAsync(doors);

        Assert.False(report.HasFailures, report.ToMarkdown());
        Assert.All(report.Results, r => Assert.Equal(DoorOutcome.Pass, r.Outcome));
        Assert.True(game.Invincible);
        Assert.Contains((5, 0), game.Warps);
        var tr05 = report.Results.Single(r => r.Key == "tr05/0");
        Assert.Equal("tr02:4", tr05.Arrived);
        Assert.Equal(0f, tr05.SpawnError);
        Assert.False(tr05.Teleported);
    }

    [Fact]
    public async Task Sweep_ReportsRedirectedDoorAsWrongTarget()
    {
        var game = new SimulatedGame(Catalog, "tr05", 0);
        game.Redirects["tr05/0"] = ("tr03", 0);
        var report = await new DoorSweeper(game, Catalog).RunAsync(ExpectedDoors.Build(Catalog, ["tr05"], []));

        var result = Assert.Single(report.Results);
        Assert.Equal(DoorOutcome.WrongTarget, result.Outcome);
        Assert.Equal("tr03:0", result.Arrived);
        Assert.True(result.IsFailure);
        Assert.True(report.HasFailures);
        Assert.Contains("`tr05/0` expected tr02:4: **WrongTarget** (arrived tr03:0)", report.ToMarkdown());
    }

    [Fact]
    public async Task Sweep_ReportsWrongEntry()
    {
        var game = new SimulatedGame(Catalog, "tr05", 0);
        game.Redirects["tr05/0"] = ("tr02", 0);
        var report = await new DoorSweeper(game, Catalog).RunAsync(ExpectedDoors.Build(Catalog, ["tr05"], []));
        Assert.Equal(DoorOutcome.WrongEntry, Assert.Single(report.Results).Outcome);
    }

    [Fact]
    public async Task Sweep_FollowsSpoilerTargetsAndSealedDoors()
    {
        var spoiler = """
            {"doors":[
              {"room":"tr05","door":0,"newTarget":"tr07","newTargetEntry":1,"sealed":false},
              {"room":"tr02","door":2,"newTarget":null,"newTargetEntry":null,"sealed":true}
            ]}
            """;
        var game = new SimulatedGame(Catalog, "tr05", 0);
        game.Redirects["tr05/0"] = ("tr07", 1);
        game.SealedDoors.Add("tr02/2");
        var doors = ExpectedDoors.Build(Catalog, ["tr05", "tr02"], ExpectedDoors.ReadSpoilerDoors(spoiler))
            .Where(d => d.Key is "tr05/0" or "tr02/2")
            .ToList();
        var report = await new DoorSweeper(game, Catalog).RunAsync(doors);

        Assert.All(report.Results, r => Assert.Equal(DoorOutcome.Pass, r.Outcome));
        Assert.Equal("tr07:1", report.Results[0].Arrived);
        Assert.Contains("sealed: a message and no transition", report.Results[1].Detail);
        Assert.Contains("tr02/2", game.Triggered);
        Assert.False(game.MessageOpen);
    }

    [Fact]
    public async Task Sweep_PressesASealedDoorOnceAndDismissesItsMessageOnce()
    {
        var spoiler = """{"doors":[{"room":"tr02","door":2,"newTarget":null,"newTargetEntry":null,"sealed":true}]}""";
        var game = new SimulatedGame(Catalog, "tr02", 0);
        game.SealedDoors.Add("tr02/2");
        var doors = ExpectedDoors.Build(Catalog, ["tr02"], ExpectedDoors.ReadSpoilerDoors(spoiler)).Where(d => d.Key == "tr02/2").ToList();
        var report = await new DoorSweeper(game, Catalog).RunAsync(doors);

        var result = Assert.Single(report.Results);
        Assert.Equal(DoorOutcome.Pass, result.Outcome);
        Assert.Contains("sealed: a message and no transition", result.Detail);
        Assert.Equal(0, game.Reopened);
        Assert.Equal(1, game.MessagesShown);
        Assert.Single(game.Triggered, k => k == "tr02/2");
        Assert.Equal(1, result.MessagePresses);
        Assert.False(game.MessageOpen);
    }

    [Fact]
    public async Task Sweep_StopsPressingAMessageThatNeverClosesAndAsksForARestart()
    {
        var game = new SimulatedGame(Catalog, "tr02", 0) { NeverClosingMessages = true };
        game.SealedDoors.Add("tr02/2");
        var doors = ExpectedDoors.Build(Catalog, ["tr02"], []).Where(d => d.Key is "tr02/2" or "tr02/3").ToList();
        var options = new DoorSweepOptions { MaxMessagePresses = 10 };
        var report = await new DoorSweeper(game, Catalog, options).RunAsync(doors);

        var stuck = report.Results[0];
        Assert.Equal(DoorOutcome.Error, stuck.Outcome);
        Assert.True(stuck.Stuck);
        Assert.Contains("stuck: a message was still open after 10 presses", stuck.Detail);
        // A stuck door lost the game like a softlock: it gets a second attempt in the next launch.
        Assert.True(stuck.LostTheGame);
        Assert.False(stuck.IsDone);
        Assert.Equal(10, stuck.MessagePresses);
        Assert.True(report.Results[1].NotRun);
        Assert.True(report.NeedsRestart);
        Assert.Equal(["tr02/2", "tr02/3"], report.DoorsToResume(doors).Select(d => d.Key));
    }

    [Fact]
    public async Task Sweep_PressesAMessageThatNeverReadsAsWaitingAfterTheFallbackWait()
    {
        // A paused message whose MessagePhase stays 7 (the closing value) for its whole life: the page-waiting
        // gate never opens, so only the 60-frame fallback can press it.
        var spoiler = """{"doors":[{"room":"tr02","door":2,"newTarget":null,"newTargetEntry":null,"sealed":true}]}""";
        var game = new SimulatedGame(Catalog, "tr02", 0) { PlainMessagePhase = 7 };
        game.SealedDoors.Add("tr02/2");
        var doors = ExpectedDoors.Build(Catalog, ["tr02"], ExpectedDoors.ReadSpoilerDoors(spoiler)).Where(d => d.Key == "tr02/2").ToList();
        var report = await new DoorSweeper(game, Catalog).RunAsync(doors);

        var result = Assert.Single(report.Results);
        Assert.Equal(DoorOutcome.Pass, result.Outcome);
        Assert.Contains("sealed: a message and no transition", result.Detail);
        Assert.Equal(1, result.MessagePresses);
        Assert.InRange(result.MenuFrames, 60, 120);
        Assert.Equal(1, game.MessagesShown);
        Assert.Equal(0, game.Reopened);
        Assert.False(game.MessageOpen);
    }

    [Fact]
    public async Task Sweep_DoesNotVerifyASealWhenNoTriggerAnswersThePress()
    {
        var spoiler = """{"doors":[{"room":"tr02","door":2,"newTarget":null,"newTargetEntry":null,"sealed":true}]}""";
        var game = new SimulatedGame(Catalog, "tr02", 0);
        game.DeadDoors.Add("tr02/2");
        var doors = ExpectedDoors.Build(Catalog, ["tr02"], ExpectedDoors.ReadSpoilerDoors(spoiler)).Where(d => d.Key == "tr02/2").ToList();
        var report = await new DoorSweeper(game, Catalog).RunAsync(doors);

        var result = Assert.Single(report.Results);
        Assert.Equal(DoorOutcome.NoTransition, result.Outcome);
        Assert.Contains("sealed not verified: no trigger answered the press", result.Detail);
        Assert.True(result.IsWarning);
        Assert.False(result.IsFailure);
        Assert.Equal(0, report.Summary.Pass);
    }

    [Fact]
    public async Task Sweep_DoesNotVerifyASealWhenTheDoorsOwnLockShowsAMessageToo()
    {
        var spoiler = """
            {"doors":[
              {"room":"tr07","door":1,"newTarget":null,"newTargetEntry":null,"sealed":true},
              {"room":"ch04","door":7,"newTarget":null,"newTargetEntry":null,"sealed":true}
            ]}
            """;
        var changes = ExpectedDoors.ReadSpoilerDoors(spoiler);
        var flagLocked = new SimulatedGame(Catalog, "tr07", 0);
        flagLocked.SealedDoors.Add("tr07/1");
        var report = await new DoorSweeper(flagLocked, Catalog).RunAsync(
            ExpectedDoors.Build(Catalog, ["tr07"], changes).Where(d => d.Key == "tr07/1").ToList());

        var result = Assert.Single(report.Results);
        Assert.Equal(DoorOutcome.Ambiguous, result.Outcome);
        Assert.Contains("sealed not verified", result.Detail);
        Assert.Contains("flags", result.Detail);
        Assert.True(result.IsWarning);

        var room = Catalog.Get("ch04")!;
        var keyDoor = room.Doors.Single(d => d.DoorId == 7);
        Assert.NotEmpty(keyDoor.Keys);
        var keyLocked = new SimulatedGame(Catalog, "ch04", 0);
        keyLocked.KeyDoors["ch04/7"] = keyDoor.Keys[0];
        var unlocked = await new DoorSweeper(keyLocked, Catalog).RunAsync(
            ExpectedDoors.Build(Catalog, ["ch04"], changes).Where(d => d.Key == "ch04/7").ToList());
        Assert.Equal(DoorOutcome.WrongTarget, Assert.Single(unlocked.Results).Outcome);
    }

    [Fact]
    public async Task Sweep_ClosesAMessageLeftOpenOnItsFirstPausedFrameWithInteract()
    {
        var game = new SimulatedGame(Catalog, "tr07", 0);
        game.OpenMessage();
        var doors = ExpectedDoors.Build(Catalog, ["tr05", "tr02"], []).Where(d => d.Key is "tr05/0" or "tr02/2" or "tr02/3").ToList();
        var report = await new DoorSweeper(game, Catalog).RunAsync(doors);

        Assert.All(report.Results, r => Assert.Equal(DoorOutcome.Pass, r.Outcome));
        Assert.True(report.Results[0].MessagePresses > 0);
        Assert.True(report.Results[0].MenuFrames > 0);
        Assert.False(game.MessageOpen);
    }

    [Fact]
    public async Task Sweep_StartsEachDoorWithoutTheUnreadyMessageFramesOfTheLastOne()
    {
        // A message that never reads as waiting is pressed after 60 frames. Frames counted while the previous
        // door ended on such a message must not shorten the wait of the next door.
        var game = new SimulatedGame(Catalog, "tr07", 0) { PlainMessagePhase = 7 };
        game.OpenMessage();
        var sweeper = new DoorSweeper(game, Catalog);
        typeof(DoorSweeper).GetField("_unreadyMessageFrames", System.Reflection.BindingFlags.Instance | System.Reflection.BindingFlags.NonPublic)!
            .SetValue(sweeper, 59);
        var doors = ExpectedDoors.Build(Catalog, ["tr05"], []).Where(d => d.Key == "tr05/0").ToList();
        var report = await sweeper.RunAsync(doors);

        var result = Assert.Single(report.Results);
        Assert.True(result.MessagePresses > 0);
        Assert.InRange(result.MenuFrames, 60, 150);
    }

    [Fact]
    public async Task Sweep_TriesAnotherEntryWhenAWarpLeavesTheCharacterWithoutControl()
    {
        var game = new SimulatedGame(Catalog, "tr07", 0);
        game.NoControlEntries.Add("tr01:1");
        var doors = ExpectedDoors.Build(Catalog, ["tr01"], []).Where(d => d.Key == "tr01/1").ToList();
        var report = await new DoorSweeper(game, Catalog).RunAsync(doors);

        var result = Assert.Single(report.Results);
        Assert.Equal(DoorOutcome.Pass, result.Outcome);
        Assert.Equal(0, result.FromEntry);
        Assert.Contains("no control after warp to tr01:1", result.Detail);
        Assert.Contains((Catalog.Get("tr01")!.RoomId, 1), game.Warps);
    }

    [Fact]
    public async Task Sweep_MarksADoorUnreachableWhenNoEntryGivesControlAndKeepsSweeping()
    {
        var game = new SimulatedGame(Catalog, "tr07", 0);
        game.NoControlEntries.Add("tr05:0");
        var doors = ExpectedDoors.Build(Catalog, ["tr05", "tr04"], []);
        var report = await new DoorSweeper(game, Catalog).RunAsync(doors);

        Assert.Null(report.Summary.AbortReason);
        Assert.Equal(DoorOutcome.Unreachable, report.Results.Single(r => r.Key == "tr05/0").Outcome);
        Assert.Equal(DoorOutcome.Pass, report.Results.Single(r => r.Key == "tr04/0").Outcome);
    }

    [Fact]
    public async Task Sweep_StopsTheLaunchWhenAnArrivalLeavesNoControlAndResumesInANewGame()
    {
        var doors = ExpectedDoors.Build(Catalog, ["tr01", "tr05", "tr04"], []).Where(d => d.Key is "tr01/0" or "tr05/0" or "tr04/0").ToList();
        var first = new SimulatedGame(Catalog, "tr07", 0);
        first.LoseControlAfter.Add("tr01/0");
        var options = new DoorSweepOptions { SettleTimeoutFrames = 240 };
        var stopped = await new DoorSweeper(first, Catalog, options).RunAsync(doors);

        var lost = stopped.Results.Single(r => r.Key == "tr01/0");
        Assert.Equal(DoorOutcome.Softlock, lost.Outcome);
        Assert.True(lost.LostControl);
        Assert.True(lost.IsFailure);
        Assert.False(lost.IsDone);
        Assert.Equal("tr00:0", lost.Arrived);
        Assert.True(stopped.NeedsRestart);
        Assert.Equal(2, stopped.Summary.NotRun);
        Assert.Equal(["tr01/0"], stopped.Summary.LostControlAfter);

        var dir = Directory.CreateTempSubdirectory("door-sweep-resume").FullName;
        try
        {
            stopped.Write(dir);
            var loaded = DoorSweepReport.Load(Path.Combine(dir, "door-sweep.json"));
            Assert.Equal(stopped.Results.Select(r => (r.Key, r.Outcome, r.NotRun)), loaded.Results.Select(r => (r.Key, r.Outcome, r.NotRun)));

            var remaining = doors.Where(d => !loaded.Results.Single(r => r.Key == d.Key).IsDone).ToList();
            Assert.Equal(doors.Select(d => d.Key), remaining.Select(d => d.Key));
            var second = await new DoorSweeper(new SimulatedGame(Catalog, "tr07", 0), Catalog, options).RunAsync(remaining);
            var merged = loaded.Resume(second);

            Assert.All(merged.Results, r => Assert.Equal(DoorOutcome.Pass, r.Outcome));
            Assert.Equal(doors.Select(d => d.Key), merged.Results.Select(r => r.Key));
            Assert.Equal(2, merged.Summary.Launches);
            var retried = merged.Results.Single(r => r.Key == "tr01/0");
            Assert.Equal(2, retried.Launch);
            Assert.Equal(2, retried.Attempts);
            Assert.Contains("attempt 2 after a softlock", retried.Detail);
            Assert.Equal(2, merged.Results.Single(r => r.Key == "tr05/0").Launch);
            Assert.False(merged.NeedsRestart);
            Assert.False(merged.HasFailures);

            var again = new SimulatedGame(Catalog, "tr07", 0);
            again.LoseControlAfter.Add("tr01/0");
            var stuck = loaded.Resume(await new DoorSweeper(again, Catalog, options).RunAsync(remaining));
            var failed = stuck.Results.Single(r => r.Key == "tr01/0");
            Assert.Equal(DoorOutcome.Softlock, failed.Outcome);
            Assert.True(failed.IsDone);
            Assert.True(stuck.NeedsRestart);

            var rest = doors.Where(d => !stuck.Results.Single(r => r.Key == d.Key).IsDone).ToList();
            Assert.Equal(["tr05/0", "tr04/0"], rest.Select(d => d.Key));
            var final = stuck.Resume(await new DoorSweeper(new SimulatedGame(Catalog, "tr07", 0), Catalog, options).RunAsync(rest));
            Assert.False(final.NeedsRestart);
            Assert.True(final.HasFailures);
            Assert.Equal(1, final.Summary.Failures);
            Assert.Equal(DoorOutcome.Softlock, final.Results.Single(r => r.Key == "tr01/0").Outcome);
        }
        finally
        {
            Directory.Delete(dir, true);
        }
    }

    [Fact]
    public async Task Sweep_WaitsOutALongUnskippableEventAfterArrivalWithoutPressingSkip()
    {
        var game = new SimulatedGame(Catalog, "tr07", 0);
        game.ArrivalEvents["tr07/1"] = new(3300);
        var doors = ExpectedDoors.Build(Catalog, ["tr07"], []).Where(d => d.Key == "tr07/1").ToList();
        var report = await new DoorSweeper(game, Catalog).RunAsync(doors);

        var result = Assert.Single(report.Results);
        Assert.True(result.Outcome == DoorOutcome.Pass, $"{result.Outcome} {result.Arrived} {result.Detail}");
        Assert.False(result.LostControl);
        Assert.True(game.CinematicFramesPlayed >= 3300);
        Assert.Equal(0, game.CancelPresses);
        Assert.Equal(0, result.SkipPresses);
        Assert.DoesNotContain("skip presses", result.Detail);
    }

    [Fact]
    public async Task Sweep_ReportsASoftlockWhenAnArrivalEventNeverEnds()
    {
        var game = new SimulatedGame(Catalog, "tr07", 0);
        game.ArrivalEvents["tr07/1"] = new(int.MaxValue);
        var doors = ExpectedDoors.Build(Catalog, ["tr07"], []).Where(d => d.Key == "tr07/1").ToList();
        var report = await new DoorSweeper(game, Catalog).RunAsync(doors);

        var result = Assert.Single(report.Results);
        Assert.Equal(DoorOutcome.Softlock, result.Outcome);
        Assert.True(result.LostControl);
        Assert.Contains("event did not end 7200 frames after arrival", result.Detail);
        Assert.InRange(game.CinematicFramesPlayed, 7100, 7300);
        Assert.Equal(0, game.CancelPresses);
    }

    [Fact]
    public async Task Sweep_WaitsOutAnUnskippableEventThatStartsBeforeTheRoomIsPlayable()
    {
        var game = new SimulatedGame(Catalog, "tr07", 0);
        game.ArrivalEvents["tr07/1"] = new(3300, Delay: 0);
        var doors = ExpectedDoors.Build(Catalog, ["tr07"], []).Where(d => d.Key == "tr07/1").ToList();
        var report = await new DoorSweeper(game, Catalog).RunAsync(doors);

        var result = Assert.Single(report.Results);
        Assert.True(result.Outcome == DoorOutcome.Pass, $"{result.Outcome} {result.Arrived} {result.Detail}");
        Assert.Null(report.Summary.AbortReason);
        Assert.True(game.CinematicFramesPlayed >= 3300);
        Assert.Equal(0, game.CancelPresses);
    }

    [Fact]
    public async Task Sweep_SkipsASkippableArrivalEventAndCountsThePress()
    {
        var game = new SimulatedGame(Catalog, "tr07", 0);
        const int stableFrames = 5;
        game.ArrivalEvents["tr07/1"] = new(3300, Skippable: true, Delay: stableFrames + 1);
        var doors = ExpectedDoors.Build(Catalog, ["tr07"], []).Where(d => d.Key == "tr07/1").ToList();
        var options = new DoorSweepOptions { StableFrames = stableFrames };
        var report = await new DoorSweeper(game, Catalog, options).RunAsync(doors);

        var result = Assert.Single(report.Results);
        Assert.True(result.Outcome == DoorOutcome.Pass, $"{result.Outcome} {result.Arrived} {result.Detail}");
        Assert.Equal(1, game.CancelPresses);
        Assert.Equal(1, result.SkipPresses);
        Assert.Contains("after 1 skip presses", result.Detail);
        Assert.True(game.CinematicFramesPlayed < 100);
    }

    [Fact]
    public async Task Sweep_ReportsNoControlWhenTheWaitCapIsHitWithoutAnEvent()
    {
        var game = new SimulatedGame(Catalog, "tr07", 0);
        game.LoseControlAfter.Add("tr07/1");
        var doors = ExpectedDoors.Build(Catalog, ["tr07"], []).Where(d => d.Key == "tr07/1").ToList();
        var options = new DoorSweepOptions { MaxWaitFrames = 300 };
        var report = await new DoorSweeper(game, Catalog, options).RunAsync(doors);

        var result = Assert.Single(report.Results);
        Assert.Equal(DoorOutcome.Softlock, result.Outcome);
        Assert.Contains("no control 300 frames after arrival", result.Detail);
        Assert.DoesNotContain("event did not end", result.Detail);
        Assert.True(game.CancelPresses > 0);
        Assert.Equal(0, result.SkipPresses);
    }

    [Fact]
    public async Task Sweep_CountsASkipPressedWhileWaitingForTheArrival()
    {
        var game = new SimulatedGame(Catalog, "tr07", 0);
        game.ArrivalEvents["tr07/1"] = new(3300, Skippable: true, Delay: 0);

        var result = await SweepOne(game, "tr07/1");

        Assert.True(result.Outcome == DoorOutcome.Pass, $"{result.Outcome} {result.Arrived} {result.Detail}");
        Assert.Equal(1, result.SkipPresses);
        Assert.Contains("after 1 skip presses", result.Detail);
    }

    [Theory]
    [InlineData(0)]
    [InlineData(6)]
    public async Task Sweep_ReportsNoControlSinceTheEndOfAnArrivalEvent(int delay)
    {
        var game = new SimulatedGame(Catalog, "tr07", 0);
        game.ArrivalEvents["tr07/1"] = new(1000, Delay: delay, ThenNoControl: true);

        var result = await SweepOne(game, "tr07/1", new() { StableFrames = 5, SettleTimeoutFrames = 300 });

        Assert.Equal(DoorOutcome.Softlock, result.Outcome);
        Assert.Matches(@"no control 3\d\d frames after the event ended", result.Detail);
        Assert.DoesNotContain("frames after arrival", result.Detail);
    }

    [Fact]
    public async Task Sweep_ReportsASoftlockWhenAnEventStartingOnArrivalNeverEnds()
    {
        var game = new SimulatedGame(Catalog, "tr07", 0);
        game.ArrivalEvents["tr07/1"] = new(int.MaxValue, Delay: 0);

        var result = await SweepOne(game, "tr07/1", new() { MaxWaitFrames = 2400 });

        Assert.Equal(DoorOutcome.Softlock, result.Outcome);
        Assert.Contains("event did not end 2400 frames after the door", result.Detail);
    }

    [Fact]
    public async Task Sweep_CountsMessageBoxDismissalsAsSkipPresses()
    {
        var game = new SimulatedGame(Catalog, "tr07", 0);
        game.SealedDoors.Add("tr07/1");

        var result = await SweepOne(game, "tr07/1");

        Assert.True(game.MessagesShown > 0);
        Assert.True(result.SkipPresses >= game.MessagesShown, $"{result.SkipPresses} presses for {game.MessagesShown} messages");
        Assert.Equal(result.MessagePresses, result.SkipPresses);
        Assert.Equal(0, game.CancelPresses);
    }

    [Fact]
    public async Task Sweep_CapsTheEventTimeSkippedDuringOneWalk()
    {
        var game = new SimulatedGame(Catalog, "tr07", 0) { RearmWalkEvents = true };
        game.WalkEvents["tr07"] = 250;
        var options = new DoorSweepOptions { CheckControls = false, FarthestEntryFirst = true, TeleportFallback = false, MaxWaitFrames = 600 };

        var result = await SweepOne(game, "tr07/1", options);

        Assert.Equal(DoorOutcome.Unreachable, result.Outcome);
        Assert.Contains("event time cap of 600 frames reached during the walk", result.Detail);
        // 100 frames of slack cover the warp load, the turn probe and the last wait step.
        Assert.InRange(result.Frames, 600, options.NavigateFrameBudget + options.MaxWaitFrames + 100);
    }

    [Fact]
    public async Task Sweep_DoesNotTeleportWhileTheEventThatHitTheWalkCapIsPlaying()
    {
        var game = new SimulatedGame(Catalog, "tr07", 0) { RearmWalkEvents = true };
        game.WalkEvents["tr07"] = 250;
        var options = new DoorSweepOptions { CheckControls = false, FarthestEntryFirst = true, TeleportFallback = true, MaxWaitFrames = 600 };

        var result = await SweepOne(game, "tr07/1", options);

        Assert.Equal(DoorOutcome.Unreachable, result.Outcome);
        Assert.False(result.Teleported);
        Assert.Contains("event time cap of 600 frames reached during the walk", result.Detail);
        Assert.Contains("no teleport during an event", result.Detail);
    }

    [Fact]
    public async Task Sweep_DoesNotReportAStuckEventWhileADoorTransitionIsRunning()
    {
        var game = new SimulatedGame(Catalog, "tr07", 0);
        game.DoorDuringEventRoom["tr07/1"] = (EventFrames: 300, DoorFrames: 600);

        var result = await SweepOne(game, "tr07/1", new() { MaxWaitFrames = 600 });

        Assert.True(result.Outcome == DoorOutcome.Pass, $"{result.Outcome} {result.Arrived} {result.Detail}");
        Assert.DoesNotContain("event did not end", result.Detail);
    }

    [Fact]
    public async Task Sweep_WaitsOutALongUnskippableEventInTheWarpDestination()
    {
        var game = new SimulatedGame(Catalog, "tr07", 0);
        game.WarpEvents["tr07"] = new(3300, Delay: 0);

        var result = await SweepOne(game, "tr07/1");

        Assert.True(result.Outcome == DoorOutcome.Pass, $"{result.Outcome} {result.Arrived} {result.Detail}");
        Assert.DoesNotContain("did not become playable", result.Detail);
        Assert.Single(game.Warps);
        Assert.True(game.CinematicFramesPlayed >= 3300);
        Assert.Equal(0, game.CancelPresses);
    }

    [Fact]
    public async Task Sweep_WaitsOutALongEventRoomInsteadOfTheDoor()
    {
        var game = new SimulatedGame(Catalog, "tr07", 0);
        game.EventRoomInsteadOfDoor["tr07/1"] = 3000;

        var result = await SweepOne(game, "tr07/1");

        Assert.True(result.Outcome == DoorOutcome.Pass, $"{result.Outcome} {result.Arrived} {result.Detail}");
        Assert.Contains("event b2 played instead of the door", result.Detail);
        Assert.Equal(0, game.CancelPresses);
    }

    [Fact]
    public async Task Sweep_FailsADoorIntoAnUnknownRoomThatNeverBecomesPlayable()
    {
        Assert.Null(Catalog.GetCanonical(SimulatedGame.UnknownRoomId));
        var game = new SimulatedGame(Catalog, "tr07", 0);
        game.UnknownRoomDoors.Add("tr07/1");

        var result = await SweepOne(game, "tr07/1");

        Assert.Equal(DoorOutcome.Softlock, result.Outcome);
        Assert.Contains("not playable 1800 frames after the door", result.Detail);
        Assert.InRange(result.Frames, 3600, 4500);
    }

    [Fact]
    public async Task Sweep_WaitsOutALongEventThatInterruptsTheWalk()
    {
        var game = new SimulatedGame(Catalog, "tr07", 0);
        game.WalkEvents["tr07"] = 3000;

        var result = await SweepOne(game, "tr07/1", new() { CheckControls = false, FarthestEntryFirst = true });

        Assert.True(result.Outcome == DoorOutcome.Pass, $"{result.Outcome} {result.Arrived} {result.Detail}");
        Assert.False(result.Teleported);
        Assert.DoesNotContain("navigation budget", result.Detail);
        Assert.Equal(0, game.CancelPresses);
        // The event is longer than the walk budget: its frames are spent but not counted as navigation.
        Assert.InRange(result.NavFrames, 1, new DoorSweepOptions().NavigateFrameBudget - 1);
        Assert.InRange(result.Frames, 3000, 3000 + new DoorSweepOptions().NavigateFrameBudget);
    }

    [Fact]
    public async Task Sweep_ReportsASoftlockWhenTheWalkStallsWithoutAnEvent()
    {
        var game = new SimulatedGame(Catalog, "tr07", 0);
        game.WalkStalls.Add("tr07");

        var result = await SweepOne(game, "tr07/1", new() { CheckControls = false, FarthestEntryFirst = true });

        Assert.Equal(DoorOutcome.Softlock, result.Outcome);
        Assert.Contains("not playable 900 frames after the walk was interrupted", result.Detail);
        Assert.InRange(result.Frames, 900, 1500);
    }

    [Fact]
    public async Task Sweep_WaitsOutALongInRoomEventInsteadOfTheDoor()
    {
        var game = new SimulatedGame(Catalog, "tr07", 0);
        game.EventInsteadOfDoor["tr07/1"] = 6000;

        var result = await SweepOne(game, "tr07/1");

        Assert.True(result.Outcome == DoorOutcome.Pass, $"{result.Outcome} {result.Arrived} {result.Detail}");
        Assert.Equal(0, game.CancelPresses);
    }

    [Fact]
    public async Task Sweep_ReportsNoTransitionWhenTheDoorPressStallsWithoutAnEvent()
    {
        var game = new SimulatedGame(Catalog, "tr07", 0);
        game.StallDoors.Add("tr07/1");

        var result = await SweepOne(game, "tr07/1");

        Assert.Equal(DoorOutcome.NoTransition, result.Outcome);
        Assert.InRange(result.Frames, 5400, 6500);
    }

    [Theory]
    [InlineData("in room")]
    [InlineData("event room")]
    [InlineData("walk")]
    public async Task Sweep_ReportsASoftlockWhenAnEventBeforeTheTransitionNeverEnds(string where)
    {
        var game = new SimulatedGame(Catalog, "tr07", 0);
        if (where == "in room")
            game.EventInsteadOfDoor["tr07/1"] = int.MaxValue;
        else if (where == "event room")
            game.EventRoomInsteadOfDoor["tr07/1"] = int.MaxValue;
        else
            game.WalkEvents["tr07"] = int.MaxValue;

        var result = await SweepOne(game, "tr07/1", new() { CheckControls = false, FarthestEntryFirst = where == "walk", MaxWaitFrames = 2400 });

        Assert.Equal(DoorOutcome.Softlock, result.Outcome);
        string since = where == "walk" ? "the walk was interrupted" : "the door press";
        Assert.Contains($"event did not end 2400 frames after {since}", result.Detail);
        Assert.InRange(result.Frames, 2400, 3500);
    }

    [Fact]
    public async Task Sweep_WaitsForARunningEventBeforeWarpingToTheNextDoor()
    {
        var game = new SimulatedGame(Catalog, "tr07", 0);
        game.PlayEvent(2000);

        var result = await SweepOne(game, "tr07/1", new() { PlayableTimeoutFrames = 300 });

        Assert.True(result.Outcome == DoorOutcome.Pass, $"{result.Outcome} {result.Detail}");
        Assert.True(game.CinematicFramesPlayed >= 2000);
        Assert.Equal(0, game.CancelPresses);
    }

    [Fact]
    public async Task Sweep_RetriesADoorWhenAnEventRoomPlaysInsteadOfTheDoor()
    {
        var game = new SimulatedGame(Catalog, "tr07", 0);
        game.EventDoors.Add("tr05/0");
        var doors = ExpectedDoors.Build(Catalog, ["tr05"], []);
        var report = await new DoorSweeper(game, Catalog).RunAsync(doors);

        var result = Assert.Single(report.Results);
        Assert.True(result.Outcome == DoorOutcome.Pass, $"{result.Outcome} {result.Arrived} {result.Detail}");
        Assert.Equal("tr02:4", result.Arrived);
        Assert.Contains("event b2 played instead of the door", result.Detail);
    }

    [Fact]
    public async Task Sweep_RetriesADoorThatClosedTheGameOnceInANewLaunch()
    {
        var doors = ExpectedDoors.Build(Catalog, ["tr04", "tr05"], []);
        var first = new SimulatedGame(Catalog, "tr07", 0);
        first.CrashDoors.Add("tr05/0");
        var crashed = await new DoorSweeper(first, Catalog).RunAsync(doors.Where(d => d.Key == "tr05/0").Concat(doors.Where(d => d.Key == "tr04/0")).ToList());

        var crash = crashed.Results[0];
        Assert.True(crash.Crashed);
        Assert.True(crash.LostTheGame);
        Assert.False(crash.IsDone);
        Assert.True(crashed.NeedsRestart);
        Assert.Equal(2, crashed.Summary.Remaining);

        var again = new SimulatedGame(Catalog, "tr07", 0);
        again.CrashDoors.Add("tr05/0");
        var retry = await new DoorSweeper(again, Catalog).RunAsync(doors.Where(d => !crashed.Results.Single(r => r.Key == d.Key).IsDone).OrderBy(d => d.Key == "tr05/0" ? 0 : 1).ToList());
        var merged = crashed.Resume(retry);

        var twice = merged.Results.Single(r => r.Key == "tr05/0");
        Assert.True(twice.Crashed);
        Assert.Equal(2, twice.Attempts);
        Assert.True(twice.IsDone);
        Assert.Contains("attempt 2 after a crash", twice.Detail);
        Assert.Equal(["tr05/0 (2 attempts)"], merged.Summary.Crashes);
        Assert.True(merged.NeedsRestart);
        Assert.True(merged.HasFailures);

        var last = await new DoorSweeper(new SimulatedGame(Catalog, "tr07", 0), Catalog).RunAsync(doors.Where(d => !merged.Results.Single(r => r.Key == d.Key).IsDone).ToList());
        var final = merged.Resume(last);
        Assert.Equal(DoorOutcome.Pass, final.Results.Single(r => r.Key == "tr04/0").Outcome);
        Assert.False(final.NeedsRestart);
        Assert.Equal(0, final.Summary.Remaining);
    }

    // One launch as verify-seed.ps1 runs it: door-sweep --resume <door-sweep.json> against a fresh game.
    private static async Task<(DoorSweepReport Report, int ExitCode)> LaunchAsync(
        SimulatedGame game, IReadOnlyList<ExpectedDoor> doors, string dir, DoorSweepOptions? options = null)
    {
        var path = Path.Combine(dir, "door-sweep.json");
        var previous = File.Exists(path) ? DoorSweepReport.Load(path) : null;
        var run = previous is null ? doors.ToList() : previous.DoorsToResume(doors);
        var report = await new DoorSweeper(game, Catalog, options).RunAsync(run);
        if (previous is not null)
            report = previous.Resume(report);
        report.Write(dir);
        return (report, BotCli.DoorSweepExitCode(report));
    }

    [Fact]
    public async Task Launches_RetryASoftlockTheGameRecoveredFromInTheNextLaunch()
    {
        var doors = ExpectedDoors.Build(Catalog, ["tr07", "tr05"], [])
            .Where(d => d.Key is "tr07/1" or "tr05/0")
            .OrderBy(d => d.Key == "tr07/1" ? 0 : 1)
            .ToList();
        var options = new DoorSweepOptions { CheckControls = false, FarthestEntryFirst = true };
        var dir = Directory.CreateTempSubdirectory("door-sweep-launches").FullName;
        try
        {
            // Launch 1: the walk to tr07/1 stalls past the 900-frame wait, then the game is playable again.
            var first = new SimulatedGame(Catalog, "tr07", 0) { WalkStallFrames = 1300 };
            first.WalkStalls.Add("tr07");
            var (launch1, exit1) = await LaunchAsync(first, doors, dir, options);

            var softlock = launch1.Results.Single(r => r.Key == "tr07/1");
            Assert.Equal(DoorOutcome.Softlock, softlock.Outcome);
            Assert.False(softlock.IsDone);
            Assert.False(launch1.Summary.Aborted);
            Assert.Equal(DoorOutcome.Pass, launch1.Results.Single(r => r.Key == "tr05/0").Outcome);
            Assert.Equal(1, launch1.Summary.Remaining);
            Assert.Equal(BotCli.ExitRestart, exit1);
            Assert.Contains("1 door left for the next launch", launch1.ToMarkdown());

            // Launch 2 runs only the softlocked door, and it passes.
            var (launch2, exit2) = await LaunchAsync(new SimulatedGame(Catalog, "tr07", 0), doors, dir, options);

            var retried = launch2.Results.Single(r => r.Key == "tr07/1");
            Assert.Equal(DoorOutcome.Pass, retried.Outcome);
            Assert.Equal(2, retried.Attempts);
            Assert.Equal(2, retried.Launch);
            Assert.Contains("attempt 2 after a softlock", retried.Detail);
            Assert.Equal(1, launch2.Results.Single(r => r.Key == "tr05/0").Launch);
            Assert.Equal(0, launch2.Summary.Remaining);
            Assert.Equal(2, launch2.Summary.Launches);
            Assert.Equal(BotCli.ExitOk, exit2);
        }
        finally
        {
            Directory.Delete(dir, true);
        }
    }

    [Fact]
    public void Resume_KeepsARetryPendingWhenTheNextLaunchDoesNotReachIt()
    {
        DoorSweepResult Crash(string room, int door) => new()
        {
            Room = room, Door = door, Outcome = DoorOutcome.Error, Detail = $"{DoorSweepResult.CrashDetail} (bot channel: closed)",
        };
        DoorSweepResult NotRun(string room, int door) => new()
        {
            Room = room, Door = door, Outcome = DoorOutcome.Skipped, Detail = DoorSweepResult.NotRunDetail,
        };
        var launch1 = new DoorSweepReport([Crash("tr05", 0), Crash("tr04", 0)], "bot channel failed at tr05/0");
        var launch2 = new DoorSweepReport([Crash("tr05", 0), NotRun("tr04", 0)], "bot channel failed at tr05/0");

        var merged = launch1.Resume(launch2);

        var pending = merged.Results.Single(r => r.Key == "tr04/0");
        Assert.True(pending.Crashed);
        Assert.Equal(1, pending.Attempts);
        Assert.False(pending.IsDone);
        Assert.True(merged.Results.Single(r => r.Key == "tr05/0").IsDone);
        Assert.Equal(1, merged.Summary.Remaining);
        Assert.True(merged.NeedsRestart);
    }

    [Fact]
    public async Task Sweep_RetriesADoorAfterTheGameStoppedSendingFrames()
    {
        var doors = ExpectedDoors.Build(Catalog, ["tr05", "tr04"], []).Where(d => d.Key is "tr05/0" or "tr04/0").ToList();
        var game = new SimulatedGame(Catalog, "tr07", 0);
        game.FreezeDoors.Add("tr05/0");
        var report = await new DoorSweeper(game, Catalog).RunAsync(doors);

        var frozen = report.Results.Single(r => r.Key == "tr05/0");
        Assert.Equal(DoorOutcome.Error, frozen.Outcome);
        Assert.StartsWith(DoorSweepResult.FrozenDetail, frozen.Detail);
        Assert.Contains("no game frame within 5000 ms", frozen.Detail);
        Assert.True(frozen.Crashed);
        Assert.False(frozen.IsDone);
        Assert.True(report.Summary.Aborted);
        Assert.Equal(2, report.Summary.Remaining);
        Assert.True(report.NeedsRestart);
        Assert.Equal("tr05/0", report.DoorsToResume(doors)[0].Key);
    }

    [Fact]
    public async Task Sweep_TakesAnotherControlSampleWhenTheFirstSlidesAlongAWall()
    {
        var game = new SimulatedGame(Catalog, "tr05", 0) { WallSlideFrames = 22 };
        var log = new List<string>();
        var options = new DoorSweepOptions { Log = log.Add };
        var report = await new DoorSweeper(game, Catalog, options).RunAsync(ExpectedDoors.Build(Catalog, ["tr05"], []).Where(d => d.Key == "tr05/0").ToList());

        Assert.False(report.Summary.Aborted, report.Summary.AbortReason);
        Assert.Equal(DoorOutcome.Pass, Assert.Single(report.Results).Outcome);
        Assert.Equal(0, game.WallSlideFrames);
        Assert.Contains(log, l => l.StartsWith("controls ok", StringComparison.Ordinal) && l.Contains("a wall"));
    }

    [Fact]
    public async Task Sweep_ChecksTheArrivalPositionOnTheFirstFrameOfTheNewRoom()
    {
        var game = new SimulatedGame(Catalog, "tr07", 0);
        game.MoveAfterArrival["tr05/0"] = new Vector3(600, 0, 0);
        var report = await new DoorSweeper(game, Catalog).RunAsync(ExpectedDoors.Build(Catalog, ["tr05"], []));

        var result = Assert.Single(report.Results);
        Assert.True(result.Outcome == DoorOutcome.Pass, $"{result.Outcome} {result.Detail}");
        Assert.True(result.ArrivalError < 1f);
    }

    [Fact]
    public async Task Sweep_ChecksTheArrivalPositionOnTheFirstFrameOfAVariantScene()
    {
        Assert.Equal("tr07", Catalog.Get("tr1f")!.CanonicalId);
        Assert.Null(Catalog.GetCanonical(Catalog.Get("tr1f")!.RoomId));
        var game = new SimulatedGame(Catalog, "tr07", 0);
        game.Redirects["tr06/1"] = ("tr1f", 0);
        game.MoveAfterArrival["tr06/1"] = new Vector3(600, 0, 0);
        var doors = ExpectedDoors.Build(Catalog, ["tr06"], []).Where(d => d.Key == "tr06/1").ToList();
        var report = await new DoorSweeper(game, Catalog).RunAsync(doors);

        var result = Assert.Single(report.Results);
        Assert.True(result.Outcome == DoorOutcome.Pass, $"{result.Outcome} {result.Detail}");
        Assert.Equal("tr1f:0", result.Arrived);
        Assert.True(result.ArrivalError < 1f);
    }

    [Fact]
    public async Task Sweep_ChecksTheArrivalPositionOnTheFirstFrameAfterASameRoomDoor()
    {
        var spoiler = """{"doors":[{"room":"tr06","door":0,"newTarget":"tr06","newTargetEntry":1,"sealed":false}]}""";
        var game = new SimulatedGame(Catalog, "tr07", 0);
        game.Redirects["tr06/0"] = ("tr06", 1);
        game.MoveAfterArrival["tr06/0"] = new Vector3(-600, 0, 0);
        var doors = ExpectedDoors.Build(Catalog, ["tr06"], ExpectedDoors.ReadSpoilerDoors(spoiler)).Where(d => d.Key == "tr06/0").ToList();
        var report = await new DoorSweeper(game, Catalog).RunAsync(doors);

        var result = Assert.Single(report.Results);
        Assert.True(result.Outcome == DoorOutcome.Pass, $"{result.Outcome} {result.Detail}");
        Assert.Equal("tr06:1", result.Arrived);
        Assert.True(result.ArrivalError < 1f);
    }

    [Fact]
    public async Task MovementProbe_MeasuresTheSimulatedMovementModel()
    {
        var game = new SimulatedGame(Catalog, "tr07", 0);
        var trials = await new MovementProbe(game).RunAsync(Catalog.Get("tr02")!, 0);

        var walk = trials.Single(t => t.Name == "walk");
        Assert.Equal(TankSteering.Model.WalkSpeed, walk.SteadySpeed, 0.05f);
        var turn = trials.Single(t => t.Name == "turn");
        Assert.Equal(TankSteering.Model.TurnRateDeg, turn.SteadyTurnDeg, 0.05f);
        Assert.InRange(turn.OnsetFrames, TankSteering.Model.TurnWindUpFrames - 1, TankSteering.Model.TurnWindUpFrames + 2);
        var run = trials.Single(t => t.Name == "run");
        Assert.Equal(TankSteering.Model.RunSpeed, run.SteadySpeed, 0.05f);
        var quick = trials.Single(t => t.Name == "quick-turn");
        Assert.Equal(180f, MathF.Abs(quick.TotalYawDeg), 2f);
        Assert.Contains("| quick-turn |", MovementProbe.ToMarkdown(trials));
    }

    [Fact]
    public async Task Sweep_KeepsGoingAfterALockedDoorMessage()
    {
        var game = new SimulatedGame(Catalog, "tr02", 0);
        game.SealedDoors.Add("tr02/2");
        var doors = ExpectedDoors.Build(Catalog, ["tr02"], []).Where(d => d.Key is "tr02/2" or "tr02/3" or "tr02/4").ToList();
        var report = await new DoorSweeper(game, Catalog).RunAsync(doors);

        Assert.Equal(DoorOutcome.NoTransition, report.Results[0].Outcome);
        Assert.Equal(DoorOutcome.Pass, report.Results[1].Outcome);
        Assert.Equal(DoorOutcome.Pass, report.Results[2].Outcome);
        Assert.True(game.MessagesShown >= 1);
        Assert.False(game.MessageOpen);
    }

    [Fact]
    public async Task Sweep_GivesTheDoorKeyAndAnswersTheUsePrompt()
    {
        var room = Catalog.Get("ch04")!;
        var keyDoor = room.Doors.First(d => d.Keys.Count > 0);
        var game = new SimulatedGame(Catalog, "ch04", 0);
        game.KeyDoors[$"ch04/{keyDoor.DoorId}"] = keyDoor.Keys[0];
        var doors = ExpectedDoors.Build(Catalog, ["ch04"], []).Where(d => d.Door.DoorId == keyDoor.DoorId).ToList();
        var report = await new DoorSweeper(game, Catalog).RunAsync(doors);

        var result = Assert.Single(report.Results);
        Assert.Equal(DoorOutcome.Pass, result.Outcome);
        Assert.Contains($"gave item {keyDoor.Keys[0]}", result.Detail);
        Assert.Contains("pressed through a message", result.Detail);
        Assert.False(game.MessageOpen);
        Assert.Contains(keyDoor.Keys[0], game.Bag);

        var noKeys = new SimulatedGame(Catalog, "ch04", 0);
        noKeys.KeyDoors[$"ch04/{keyDoor.DoorId}"] = keyDoor.Keys[0];
        var locked = await new DoorSweeper(noKeys, Catalog, new DoorSweepOptions { GiveDoorItems = false }).RunAsync(doors);
        Assert.Equal(DoorOutcome.NoTransition, Assert.Single(locked.Results).Outcome);
        Assert.True(locked.Results[0].IsWarning);
    }

    [Fact]
    public async Task Sweep_ReportsSoftlockAndAbortsWhenTheGameNeverRecovers()
    {
        var game = new SimulatedGame(Catalog, "tr05", 0);
        game.SoftlockDoors.Add("tr05/0");
        var doors = ExpectedDoors.Build(Catalog, ["tr05", "tr07"], []);
        var options = new DoorSweepOptions { TransitionTimeoutFrames = 300, PlayableTimeoutFrames = 300 };
        var report = await new DoorSweeper(game, Catalog, options).RunAsync(doors);

        Assert.Equal(DoorOutcome.Softlock, report.Results[0].Outcome);
        Assert.True(report.Summary.Aborted);
        Assert.False(report.Results[0].IsDone);
        Assert.True(report.NeedsRestart);
        Assert.All(report.Results.Skip(1), r => Assert.Equal("not run: sweep aborted", r.Detail));
    }

    [Fact]
    public async Task Sweep_AbortsWhenControlsAreCameraRelative()
    {
        var game = new SimulatedGame(Catalog, "tr05", 0) { CameraRelativeControls = true };
        var report = await new DoorSweeper(game, Catalog).RunAsync(ExpectedDoors.Build(Catalog, ["tr05"], []));

        Assert.True(report.Summary.Aborted);
        Assert.Contains("Control Type to Original", report.Summary.AbortReason);
        // Not the door's fault: it stays not run, for the next launch.
        var door = Assert.Single(report.Results);
        Assert.True(door.NotRun);
        Assert.False(door.IsFailure);
        Assert.True(report.NeedsRestart);
    }

    [Fact]
    public async Task Sweep_StopsTheLaunchWhenTwoControlSamplesFromOppositeHeadingsAreOffTheFacing()
    {
        var game = new SimulatedGame(Catalog, "tr05", 0) { WallSlideFrames = 1000 };
        var report = await new DoorSweeper(game, Catalog).RunAsync(ExpectedDoors.Build(Catalog, ["tr05"], []).Where(d => d.Key == "tr05/0").ToList());

        Assert.True(report.Summary.Aborted);
        Assert.Contains("on two headings, dot 0.64, 0.64", report.Summary.AbortReason);
        Assert.True(Assert.Single(report.Results).NotRun);
    }

    [Fact]
    public async Task Sweep_DoesNotStopTheLaunchWhenACornerDeflectsOnlyTheStartingHeading()
    {
        // Facing the start heading the character slides along a wall; facing the opposite one a corner blocks it.
        // Only a third heading (+270°) is free. Two samples on the start heading must not count as two headings.
        float start = Catalog.Get("tr05")!.GetEntry(0)?.HeadingDeg ?? 0f;
        var game = new SimulatedGame(Catalog, "tr05", 0) { CornerHeadingDeg = start };
        var report = await new DoorSweeper(game, Catalog).RunAsync(ExpectedDoors.Build(Catalog, ["tr05"], []).Where(d => d.Key == "tr05/0").ToList());

        Assert.False(report.Summary.Aborted, report.Summary.AbortReason);
        Assert.False(Assert.Single(report.Results).NotRun);
    }

    [Fact]
    public async Task Sweep_TeleportsToTheDoorWhenSteeringFails()
    {
        var game = new SimulatedGame(Catalog, "tr07", 0);
        var doors = ExpectedDoors.Build(Catalog, ["tr07"], []).Where(d => d.Key == "tr07/1").ToList();
        var report = await new DoorSweeper(game, Catalog, new DoorSweepOptions { NavigateFrameBudget = 30 }).RunAsync(doors);

        var result = Assert.Single(report.Results);
        Assert.True(result.Teleported);
        Assert.Equal(DoorOutcome.Pass, result.Outcome);
        Assert.Equal(1, game.Teleports);
        Assert.Contains("navigation budget of 30 frames used up", result.Detail);
    }

    [Fact]
    public async Task Sweep_ReportsUnreachableWithoutTeleportFallback()
    {
        var game = new SimulatedGame(Catalog, "tr07", 0);
        var doors = ExpectedDoors.Build(Catalog, ["tr07"], []).Where(d => d.Key == "tr07/1").ToList();
        var options = new DoorSweepOptions { NavigateFrameBudget = 30, TeleportFallback = false };
        var report = await new DoorSweeper(game, Catalog, options).RunAsync(doors);

        var result = Assert.Single(report.Results);
        Assert.Equal(DoorOutcome.Unreachable, result.Outcome);
        Assert.True(result.IsWarning);
        Assert.Equal(0, game.Teleports);
    }

    [Fact]
    public async Task Sweep_DoesNotFailDoorsBehindStoryBarriers()
    {
        var game = new SimulatedGame(Catalog, "tr0c", 1);
        var doors = ExpectedDoors.Build(Catalog, ["tr0c"], []).Where(d => d.Key == "tr0c/3").ToList();
        var report = await new DoorSweeper(game, Catalog).RunAsync(doors);

        var result = Assert.Single(report.Results);
        Assert.Equal(DoorOutcome.Unreachable, result.Outcome);
        Assert.False(report.HasFailures);
    }

    [Fact]
    public async Task Sweep_ReportsDoorsSharingATriggerZoneAsAmbiguous()
    {
        var game = new SimulatedGame(Catalog, "pl19", 0);
        var report = await new DoorSweeper(game, Catalog).RunAsync(ExpectedDoors.Build(Catalog, ["pl19"], []));

        Assert.Equal(DoorOutcome.Pass, report.Results[0].Outcome);
        Assert.All(report.Results.Skip(1), r => Assert.Equal(DoorOutcome.Ambiguous, r.Outcome));
        Assert.False(report.HasFailures);
    }

    [Fact]
    public async Task Sweep_CoversAllCanonicalDoorsInSimulation()
    {
        var game = new SimulatedGame(Catalog, "tr00", 0);
        var rooms = Catalog.CanonicalRooms.Where(r => r.Doors.Count > 0).Select(r => r.Id);
        var report = await new DoorSweeper(game, Catalog).RunAsync(ExpectedDoors.Build(Catalog, rooms, []));

        Assert.False(report.Summary.Aborted, report.Summary.AbortReason);
        Assert.Equal(245, report.Summary.Doors);
        Assert.True(report.Summary.Pass >= 230, report.ToMarkdown());
        Assert.Equal(0, report.Summary.Failures);
        Assert.Equal(7, report.Summary.Skipped);
    }

    [Fact]
    public async Task Sweep_RunsOverTheBotChannelProtocol()
    {
        using var c2sRead = new AnonymousPipeServerStream(PipeDirection.In, HandleInheritability.None);
        using var c2sWrite = new AnonymousPipeClientStream(PipeDirection.Out, c2sRead.ClientSafePipeHandle);
        using var s2cWrite = new AnonymousPipeServerStream(PipeDirection.Out, HandleInheritability.None);
        using var s2cRead = new AnonymousPipeClientStream(PipeDirection.In, s2cWrite.ClientSafePipeHandle);
        var sim = new SimulatedGame(Catalog, "tr07", 0);
        var server = new FakeLoaderServer(c2sRead, s2cWrite, sim);
        var serverTask = Task.Run(server.RunAsync);

        DoorSweepReport report;
        await using (var game = new ChannelBotGame(s2cRead, c2sWrite))
        {
            report = await new DoorSweeper(game, Catalog).RunAsync(ExpectedDoors.Build(Catalog, ["tr05"], []));
        }
        c2sWrite.Dispose();
        await serverTask.WaitAsync(TimeSpan.FromSeconds(10));

        Assert.Equal(DoorOutcome.Pass, Assert.Single(report.Results).Outcome);
        Assert.Contains(server.Actions, a => a.Kind == BotDebugActionKind.WarpRoom && a.I0 == 5 && a.I1 == 0);
        Assert.Contains(server.Actions, a => a.Kind == BotDebugActionKind.SetInvincible && a.I0 == 1);
        var pressed = server.Inputs.Select(FakeLoaderServer.ToKeys).Aggregate(BotKeys.None, (a, b) => a | b);
        Assert.True(pressed.HasFlag(BotKeys.Forward));
        Assert.True(pressed.HasFlag(BotKeys.Interact));
        Assert.True(pressed.HasFlag(BotKeys.TurnLeft) || pressed.HasFlag(BotKeys.TurnRight));
        Assert.All(server.Inputs, i => Assert.Equal(BotInputFlags.Keyboard, i.Flags));
        Assert.All(server.Inputs, i => Assert.InRange(i.TtlFrames, 1u, BotProtocolConstants.MaxInputTtlFrames));
        Assert.Contains(BotMessageType.WaitNextFrame, server.Requests);
        Assert.Equal(BotMessageType.ClearInput, server.Requests[^1]);
    }

    [Fact]
    public async Task Report_WritesJsonAndMarkdownForVerifySeed()
    {
        var game = new SimulatedGame(Catalog, "tr05", 0);
        game.Redirects["tr05/0"] = ("tr03", 0);
        var report = await new DoorSweeper(game, Catalog).RunAsync(ExpectedDoors.Build(Catalog, ["tr05", "ch01"], []));
        var dir = Directory.CreateTempSubdirectory("door-sweep-").FullName;
        try
        {
            report.Write(dir);
            using var json = JsonDocument.Parse(File.ReadAllText(Path.Combine(dir, "door-sweep.json")));
            var root = json.RootElement;
            Assert.Equal(DoorSweepReport.FormatVersion, root.GetProperty("format").GetInt32());
            var summary = root.GetProperty("summary");
            Assert.Equal(report.Results.Count, summary.GetProperty("doors").GetInt32());
            Assert.True(summary.GetProperty("failures").GetInt32() >= 1);
            var first = root.GetProperty("results")[0];
            Assert.Equal("tr05", first.GetProperty("room").GetString());
            Assert.Equal("WrongTarget", first.GetProperty("outcome").GetString());
            Assert.Equal("tr03:0", first.GetProperty("arrived").GetString());
            Assert.Contains(root.GetProperty("results").EnumerateArray(), r => r.GetProperty("outcome").GetString() == "Skipped");

            var md = File.ReadAllText(Path.Combine(dir, "door-sweep.md"));
            Assert.StartsWith("## Door sweep", md);
            Assert.Contains("### Broken doors", md);
            Assert.Contains("| `ch01/2` | DirectUseItem |", md);
        }
        finally
        {
            Directory.Delete(dir, recursive: true);
        }
    }

    [Fact]
    public async Task Cli_PlanPrintsRoutesAndRejectsUnknownRooms()
    {
        var output = new StringWriter();
        var error = new StringWriter();
        int code = await BotCli.RunAsync(["plan", "--rooms", "tr05", "--rooms-dir", RoomsDirectory()], output, error);
        Assert.Equal(BotCli.ExitOk, code);
        Assert.Contains("tr05/0 -> tr02:4: DoorInteract zone b[0] level 0", output.ToString());

        code = await BotCli.RunAsync(["plan", "--rooms", "zz99", "--rooms-dir", RoomsDirectory()], output, error);
        Assert.Equal(BotCli.ExitUsage, code);
        Assert.Contains("Unknown room 'zz99'", error.ToString());

        code = await BotCli.RunAsync(["door-sweep", "--bogus"], output, error);
        Assert.Equal(BotCli.ExitUsage, code);
    }

    [Theory]
    [InlineData("door-sweep", "tr05/999", "Unknown door 'tr05/999'")]
    [InlineData("door-sweep", "tr05/0,tr05/999,tr05", "Unknown doors 'tr05', 'tr05/999'")]
    [InlineData("plan", "tr05/0,tr05/x", "Unknown door 'tr05/x'")]
    public async Task Cli_RejectsUnknownDoorsBeforeConnecting(string command, string doors, string message)
    {
        var output = new StringWriter();
        var error = new StringWriter();
        string pipe = $"re0-bot-test-{Guid.NewGuid():N}";
        int code = await BotCli.RunAsync([command, "--doors", doors, "--rooms-dir", RoomsDirectory(), "--pipe", pipe], output, error)
            .WaitAsync(TimeSpan.FromSeconds(5));
        Assert.Equal(BotCli.ExitUsage, code);
        Assert.Contains(message, error.ToString());
        Assert.Equal("", output.ToString());
    }

    [Fact]
    public async Task Sweep_PressesThroughTheMessagePagesOfAnUnskippableExamineEvent()
    {
        var game = new SimulatedGame(Catalog, "tr07", 0);
        game.ExamineDoors["ch04/2"] = new(Pages: 2);
        var options = new DoorSweepOptions();

        var result = await SweepOne(game, "ch04/2", options);

        Assert.True(result.Outcome == DoorOutcome.NoTransition, $"{result.Outcome} {result.Arrived} {result.Detail}");
        Assert.Equal(2, result.MessagePresses);
        Assert.Equal(0, game.CancelPresses);
        Assert.InRange(result.Frames, 1, options.MaxWaitFrames / 3);
        Assert.Contains("not retried: the door press played an event with a message", result.Detail);
    }

    [Theory]
    [InlineData(0)]
    [InlineData(7)]
    public async Task Sweep_PressesNothingDuringAnUnskippableEventWithNoWaitingMessage(int messagePhase)
    {
        var game = new SimulatedGame(Catalog, "tr07", 0) { EventMessagePhase = messagePhase };
        game.EventInsteadOfDoor["tr07/1"] = 3000;

        var result = await SweepOne(game, "tr07/1");

        Assert.True(result.Outcome == DoorOutcome.Pass, $"{result.Outcome} {result.Arrived} {result.Detail}");
        Assert.Equal(0, game.InteractPressesDuringEvent);
        Assert.Equal(0, game.CancelPresses);
        Assert.Equal(0, result.MessagePresses);
    }

    [Fact]
    public async Task Sweep_PressesThroughEventMessagesWhenAnEarlierPromptLeftChoiceCountSet()
    {
        var game = new SimulatedGame(Catalog, "tr07", 0) { StaleChoiceCount = 2 };
        game.ExamineDoors["ch04/2"] = new(Pages: 2);

        var result = await SweepOne(game, "ch04/2");

        Assert.True(result.Outcome == DoorOutcome.NoTransition, $"{result.Outcome} {result.Arrived} {result.Detail}");
        Assert.Equal(2, result.MessagePresses);
    }

    [Fact]
    public async Task Sweep_DoesNotConfirmAChoiceShownByAnUnskippableEvent()
    {
        var game = new SimulatedGame(Catalog, "tr07", 0);
        game.ExamineDoors["ch04/2"] = new(Pages: 1, ChoiceCount: 2);

        var result = await SweepOne(game, "ch04/2", new() { MaxWaitFrames = 600 });

        Assert.Equal(DoorOutcome.Softlock, result.Outcome);
        Assert.Contains("event did not end 600 frames after the door press", result.Detail);
        Assert.Equal(0, game.InteractPressesDuringEvent);
        Assert.Equal(0, result.MessagePresses);
    }

    private static async Task<DoorSweepResult> SweepOne(SimulatedGame game, string key, DoorSweepOptions? options = null)
    {
        var doors = ExpectedDoors.Build(Catalog, [key.Split('/')[0]], []).Where(d => d.Key == key).ToList();
        var report = await new DoorSweeper(game, Catalog, options).RunAsync(doors);
        return Assert.Single(report.Results);
    }

    private static WalkGrid SyntheticGrid(params string[] rows)
    {
        int width = rows[0].Length;
        int depth = rows.Length;
        var bytes = new byte[(width * depth + 7) / 8];
        for (int z = 0; z < depth; z++)
        {
            for (int x = 0; x < width; x++)
            {
                if (rows[z][x] == '.')
                {
                    int bit = z * width + x;
                    bytes[bit >> 3] |= (byte)(1 << (bit & 7));
                }
            }
        }
        return new WalkGrid(new RoomFloor
        {
            CellSize = 25,
            Width = width,
            Depth = depth,
            Levels = [new RoomFloorLevel { Level = 0, Walkable = Convert.ToBase64String(bytes) }],
        });
    }

    internal static string RoomsDirectory()
    {
        foreach (var start in new[] { AppContext.BaseDirectory, Directory.GetCurrentDirectory() })
        {
            for (var dir = new DirectoryInfo(start); dir is not null; dir = dir.Parent)
            {
                if (File.Exists(Path.Combine(dir.FullName, "biorand-re0.slnx")))
                    return Path.Combine(dir.FullName, "data", "rooms");
            }
        }
        throw new DirectoryNotFoundException("Repository root not found.");
    }
}
