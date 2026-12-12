using IntelOrca.Biohazard.BioRand.RE0.Bot.Playthrough;
using IntelOrca.Biohazard.BioRand.RE0.BotChannel;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests.Bot;

public sealed class StepWatchdogTests
{
    private static BotSnapshot Frame(uint frame, float x = 0, float z = 0, bool cinematic = false, bool loading = false, int messagePhase = 7, bool message = false)
    {
        var s = new BotSnapshot
        {
            FrameNumber = frame,
            RoomId = 0x40,
            GameArea = BotGameArea.Game,
            SnapshotFlags = BotSnapshotFlags.Valid | BotSnapshotFlags.InGameArea
                | (message ? BotSnapshotFlags.FromLateHook : BotSnapshotFlags.FromRoomHook)
                | (loading ? BotSnapshotFlags.RoomLoading : cinematic || message ? 0 : BotSnapshotFlags.RoomPlayable),
        };
        s.Ui.EventActive = (byte)(cinematic ? 1 : 0);
        s.Ui.DoorActive = (byte)(loading ? 1 : 0);
        s.Ui.MessagePhase = messagePhase;
        s.RebeccaUnit = new BotPlayerUnit { Present = 1, Controlled = 1, PosX = x, PosZ = z };
        return s;
    }

    private static StepAbortException Abort(Action action) => Assert.Throws<StepAbortException>(action);

    [Fact]
    public void StandingStill_IsStuckAfterTheNoProgressWindow()
    {
        var dog = new StepWatchdog(new WatchdogLimits { NoProgressFrames = 100 }, () => TimeSpan.Zero);
        for (uint f = 0; f < 100; f++)
            dog.Observe(Frame(f));
        var ex = Abort(() => dog.Observe(Frame(100)));
        Assert.Equal(StepOutcome.Stuck, ex.Outcome);
        Assert.StartsWith("no progress for 100 frames", ex.Message);
    }

    [Fact]
    public void Walking_IsProgress()
    {
        var dog = new StepWatchdog(new WatchdogLimits { NoProgressFrames = 100 }, () => TimeSpan.Zero);
        for (uint f = 0; f < 1000; f++)
            dog.Observe(Frame(f, x: f));
        Assert.True(dog.IdleFrames < 100);
    }

    [Fact]
    public void WalkingInACircle_IsStuck()
    {
        var dog = new StepWatchdog(new WatchdogLimits { NoProgressFrames = 200 }, () => TimeSpan.Zero);
        Assert.Throws<StepAbortException>(() =>
        {
            for (uint f = 0; f < 2000; f++)
                dog.Observe(Frame(f, x: 100 * MathF.Cos(f / 20f), z: 100 * MathF.Sin(f / 20f)));
        });
    }

    [Fact]
    public void EventsAndDoorLoads_DoNotCount()
    {
        var dog = new StepWatchdog(new WatchdogLimits { NoProgressFrames = 100 }, () => TimeSpan.Zero);
        dog.Observe(Frame(0));
        for (uint f = 1; f < 2000; f++)
            dog.Observe(Frame(f, cinematic: f < 1000, loading: f >= 1000));
        Assert.Equal(0, dog.IdleFrames);
        Assert.Equal(1999, dog.PausedFrames);
    }

    [Fact]
    public void AcceptedMessagePages_AreProgress()
    {
        var dog = new StepWatchdog(new WatchdogLimits { NoProgressFrames = 100 }, () => TimeSpan.Zero);
        uint f = 0;
        for (int page = 0; page < 20; page++)
        {
            for (int i = 0; i < 60; i++)
                dog.Observe(Frame(f++, message: true, messagePhase: 0));
            for (int i = 0; i < 30; i++)
                dog.Observe(Frame(f++, message: true, messagePhase: 2));
        }
        Assert.True(dog.IdleFrames < 100);
    }

    [Fact]
    public void AMessageThatNeverAdvances_IsStuck()
    {
        var dog = new StepWatchdog(new WatchdogLimits { NoProgressFrames = 100 }, () => TimeSpan.Zero);
        var ex = Abort(() =>
        {
            for (uint f = 0; f < 500; f++)
                dog.Observe(Frame(f, message: true, messagePhase: 4));
        });
        Assert.Contains("with a message open", ex.Message);
    }

    [Fact]
    public void FrameBudget_CountsEvents()
    {
        var dog = new StepWatchdog(new WatchdogLimits { FrameBudget = 500 }, () => TimeSpan.Zero);
        var ex = Abort(() =>
        {
            for (uint f = 0; f < 1000; f++)
                dog.Observe(Frame(f, cinematic: true));
        });
        Assert.Equal("frame budget of 500 frames used up", ex.Message);
    }

    [Fact]
    public void WallBudget()
    {
        var now = TimeSpan.Zero;
        var dog = new StepWatchdog(new WatchdogLimits { WallBudget = TimeSpan.FromSeconds(30) }, () => now);
        dog.Observe(Frame(0));
        now = TimeSpan.FromSeconds(31);
        Assert.Equal(StepOutcome.Stuck, Abort(() => dog.Observe(Frame(1, x: 50))).Outcome);
    }

    [Fact]
    public void ActionPresses_MoreThanThreeWithoutProgress()
    {
        var dog = new StepWatchdog(clock: () => TimeSpan.Zero);
        dog.Observe(Frame(0));
        for (int i = 0; i < 3; i++)
            dog.ActionPress("door 1");
        var ex = Abort(() => dog.ActionPress("door 1"));
        Assert.Equal("door 1 pressed 4 times without progress", ex.Message);

        var fresh = new StepWatchdog(clock: () => TimeSpan.Zero);
        fresh.Observe(Frame(0));
        for (int i = 0; i < 10; i++)
        {
            fresh.ActionPress("pickup");
            fresh.Observe(Frame((uint)i + 1, x: 100 * (i + 1)));
        }
    }

    /// <summary>
    /// A locked door or a take prompt that comes back: each press opens a message the bot accepts, and
    /// nothing else changes. Accepting the page keeps the step alive but does not reset the press count.
    /// </summary>
    [Fact]
    public void ActionPressesThatOpenAMessage_StillHitTheCap()
    {
        var dog = new StepWatchdog(clock: () => TimeSpan.Zero);
        uint f = 0;
        dog.Observe(Frame(f++));
        int presses = 0;
        var ex = Abort(() =>
        {
            for (int cycle = 0; cycle < 50; cycle++)
            {
                presses++;
                dog.ActionPress("door 1");
                for (int i = 0; i < 10; i++)
                    dog.Observe(Frame(f++, message: true, messagePhase: 2));
                for (int i = 0; i < 10; i++)
                    dog.Observe(Frame(f++));
            }
        });
        Assert.Equal(StepOutcome.Stuck, ex.Outcome);
        Assert.Equal("door 1 pressed 4 times without progress", ex.Message);
        // MaxActionPresses (3) presses are allowed, the fourth ends the step: the press that opens the
        // first message is not forgiven.
        Assert.Equal(4, presses);
    }

    /// <summary>One press that opens a long multi-page message is one press: the pages never trip the cap.</summary>
    [Fact]
    public void OnePress_ThenAMultiPageMessage_DoesNotTrip()
    {
        var dog = new StepWatchdog(clock: () => TimeSpan.Zero);
        uint f = 0;
        dog.Observe(Frame(f++));
        dog.ActionPress("door 1");
        for (int page = 0; page < 20; page++)
        {
            for (int i = 0; i < 30; i++)
                dog.Observe(Frame(f++, message: true, messagePhase: 2));
            dog.Observe(Frame(f++, message: true, messagePhase: 3));
        }
        Assert.Equal(1, dog.Presses["door 1"]);
    }

    [Fact]
    public void Death_IsAnError()
    {
        var dog = new StepWatchdog(clock: () => TimeSpan.Zero);
        var s = Frame(0);
        s.Ui.DeadActive = 1;
        var ex = Abort(() => dog.Observe(s));
        Assert.Equal(StepOutcome.Error, ex.Outcome);
        Assert.Equal("the character died", ex.Message);
    }

    [Fact]
    public void Tail_KeepsTheLastSnapshots()
    {
        var dog = new StepWatchdog(clock: () => TimeSpan.Zero);
        for (uint f = 0; f < 300; f++)
            dog.Observe(Frame(f, x: f));
        Assert.Equal(120, dog.Tail.Count());
        Assert.StartsWith("f299 ", dog.Tail.Last());
    }
}
