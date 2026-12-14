using IntelOrca.Biohazard.BioRand.RE0.Bot;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests.Bot;

public class SweepBenchmarkTests
{
    public const string SimulatedLabel = "sim-train";
    public const string FarEntryLabel = "sim-train-far-entry";
    private const double FrameTolerance = 1.02;

    private static readonly string[] TrainRooms =
        ["tr00", "tr01", "tr02", "tr03", "tr04", "tr05", "tr06", "tr07", "tr08", "tr09", "tr0a", "tr0b", "tr0c", "tr0d", "tr0e", "tr0f", "tr11"];

    internal static async Task<(SweepBenchmark Benchmark, SimulatedGame Game)> RunSimulatedTrainSweepAsync(bool farthestEntry = false)
    {
        var catalog = RoomCatalog.LoadDirectory(DoorSweepTests.RoomsDirectory());
        var game = new SimulatedGame(catalog, "tr07", 0);
        game.OpenMessage();
        game.KeyDoors["tr02/1"] = 65;
        game.EventDoors.Add("tr08/0");
        game.MovieArrivals.Add("tr06:1");
        var doors = ExpectedDoors.Build(catalog, TrainRooms, []);
        var report = await new DoorSweeper(game, catalog, new DoorSweepOptions { FarthestEntryFirst = farthestEntry }).RunAsync(doors);
        return (SweepBenchmark.From(report.Results, farthestEntry ? FarEntryLabel : SimulatedLabel, "simulated"), game);
    }

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public async Task SimulatedTrainSweep_IsNotSlowerOrLessSuccessfulThanTheRecordedBenchmark(bool farthestEntry)
    {
        var (measured, game) = await RunSimulatedTrainSweepAsync(farthestEntry);
        // A line to append carries the commit it measured (HEAD, -dirty with uncommitted changes).
        var current = measured with { Commit = SweepBenchmark.GitCommit(AppContext.BaseDirectory) };
        var recorded = SweepBenchmark.ReadHistory(HistoryPath())
            .LastOrDefault(b => b.Kind == "simulated" && b.Label == current.Label);
        Assert.True(recorded is not null, $"no simulated benchmark recorded in tools/bot/benchmarks.jsonl; add: {current.ToJsonLine()}");

        string now = current.ToJsonLine();
        Assert.True(current.SuccessRate >= recorded!.SuccessRate, $"success rate dropped from {recorded.SuccessRate} to {current.SuccessRate}: {now}");
        Assert.True(current.Passed >= recorded.Passed, $"passed doors dropped from {recorded.Passed} to {current.Passed}: {now}");
        Assert.True(current.MeanFrames <= recorded.MeanFrames * FrameTolerance, $"mean frames per door rose from {recorded.MeanFrames} to {current.MeanFrames}: {now}");
        Assert.True(current.P95Frames <= recorded.P95Frames * FrameTolerance, $"p95 frames per door rose from {recorded.P95Frames} to {current.P95Frames}: {now}");
        Assert.True(current.Stuck <= recorded.Stuck, $"stuck count rose from {recorded.Stuck} to {current.Stuck}: {now}");
        Assert.True(game.RunFrames > 0, "the bot never ran");
    }

    [Fact]
    public async Task SimulatedFarEntrySweep_RunsAndQuickTurns()
    {
        var (current, game) = await RunSimulatedTrainSweepAsync(farthestEntry: true);
        Assert.True(game.RunFrames > 100, $"{game.RunFrames} run frames");
        Assert.True(game.QuickTurns > 0, "no quick turn");
        Assert.True(current.PathRatio is < 1.1, $"path ratio {current.PathRatio}");
    }

    [Fact]
    public async Task SimulatedTrainSweep_SkipsTheMovieAndEventOnTheirFirstFrames()
    {
        var (current, game) = await RunSimulatedTrainSweepAsync();
        Assert.True(game.CinematicFramesPlayed <= 12, $"{game.CinematicFramesPlayed} cinematic frames played");
        Assert.True(current.CinematicFrames <= 12);
    }

    [Fact]
    public async Task Cli_BenchmarkRecordsTheCommit()
    {
        var dir = Directory.CreateTempSubdirectory("bot-benchmark").FullName;
        try
        {
            var report = new DoorSweepReport([new DoorSweepResult { Room = "tr05", Door = 0, Outcome = DoorOutcome.Pass, Frames = 100 }], null);
            report.Write(dir);
            var history = Path.Combine(dir, "benchmarks.jsonl");
            var args = new[] { "benchmark", "--report", Path.Combine(dir, "door-sweep.json"), "--label", "t", "--append", history };
            Assert.Equal(BotCli.ExitOk, await BotCli.RunAsync([.. args, "--commit", "abc1234"], new StringWriter(), new StringWriter()));
            Assert.Equal(BotCli.ExitOk, await BotCli.RunAsync(args, new StringWriter(), new StringWriter()));

            var lines = SweepBenchmark.ReadHistory(history);
            Assert.Equal("abc1234", lines[0].Commit);
            // Without --commit: the checkout the bot was built from.
            Assert.Matches("^[0-9a-f]{7,}(-dirty)?$", lines[1].Commit);
        }
        finally
        {
            Directory.Delete(dir, true);
        }
    }

    [Fact]
    public void Benchmark_ComputesSuccessFramesAndPathRatio()
    {
        DoorSweepResult Door(int id, DoorOutcome outcome, int frames, float travelled = 0, float grid = 0) => new()
        {
            Room = "tr00", Door = id, Outcome = outcome, Frames = frames, Travelled = travelled, GridPathLength = grid, LoadingFrames = 1,
        };
        var results = new[]
        {
            Door(0, DoorOutcome.Pass, 100, 90, 100),
            Door(1, DoorOutcome.Pass, 300, 110, 100),
            Door(2, DoorOutcome.NoTransition, 50),
            Door(3, DoorOutcome.Skipped, 0),
        };
        var b = SweepBenchmark.From(results, "t");
        Assert.Equal(3, b.Attempted);
        Assert.Equal(2, b.Passed);
        Assert.Equal(0.667, b.SuccessRate);
        Assert.Equal(200, b.MeanFrames);
        Assert.Equal(300, b.P95Frames);
        Assert.Equal(1.0, b.PathRatio);
        Assert.Contains("| t | 3 | 2/3", b.ToTableRow());
    }

    public static string HistoryPath()
    {
        for (var dir = new DirectoryInfo(AppContext.BaseDirectory); dir is not null; dir = dir.Parent)
        {
            var candidate = Path.Combine(dir.FullName, "tools", "bot", "benchmarks.jsonl");
            if (File.Exists(candidate))
                return candidate;
        }
        throw new FileNotFoundException("tools/bot/benchmarks.jsonl not found");
    }
}
