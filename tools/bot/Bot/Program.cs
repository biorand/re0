using IntelOrca.Biohazard.BioRand.RE0.Bot;
using IntelOrca.Biohazard.BioRand.RE0.Bot.Playthrough;
using IntelOrca.Biohazard.BioRand.RE0.BotChannel;

return await BotCli.RunAsync(args, Console.Out, Console.Error);

namespace IntelOrca.Biohazard.BioRand.RE0.Bot
{
    public static class BotCli
    {
        public const int ExitOk = 0;
        public const int ExitFailures = 1;
        public const int ExitUsage = 2;
        public const int ExitRestart = 3;
        public const int ExitStuck = PlaythroughReport.ExitStuck;
        public const int ExitError = PlaythroughReport.ExitError;

        public const string Usage = """
            usage:
              door-sweep [--rooms a,b | --all] [--doors tr05/0,...] [--spoiler <file>] [--out <dir>]
                         [--rooms-dir <dir>] [--pipe <name>] [--no-teleport] [--max-doors <n>] [--trace <file>]
                         [--resume <door-sweep.json>]
              plan       [--rooms a,b | --all] [--rooms-dir <dir>]
              route      --spoiler <file> [--rooms-dir <dir>] [--json]
              playthrough --spoiler <file> [--from-step <n>] [--out <dir>] [--rooms-dir <dir>] [--pipe <name>] [--trace <file>]
                         (--from-step does not restore the bag: the keys picked up before step n must be in it)
              measure    [--room tr02] [--entry 0] [--out <dir>] [--pipe <name>]
              benchmark  --report <door-sweep.json> [--label <name>] [--commit <sha>] [--doors tr05/0,...] [--append <benchmarks.jsonl>]
            """;

        public static async Task<int> RunAsync(string[] args, TextWriter output, TextWriter error, CancellationToken cancellationToken = default)
        {
            if (args.Length == 0 || args[0] is "-h" or "--help" or "help")
            {
                output.WriteLine(Usage);
                return args.Length == 0 ? ExitUsage : ExitOk;
            }
            Options options;
            try
            {
                options = Options.Parse(args.Skip(1).ToArray());
            }
            catch (ArgumentException ex)
            {
                error.WriteLine(ex.Message);
                error.WriteLine(Usage);
                return ExitUsage;
            }

            if (args[0] == "measure")
                return await MeasureAsync(options, output, cancellationToken);
            if (args[0] == "benchmark")
                return await BenchmarkAsync(options, output, error, cancellationToken);

            var roomsDir = options.RoomsDir ?? FindRoomsDirectory();
            if (roomsDir is null || !Directory.Exists(roomsDir))
            {
                error.WriteLine("data/rooms not found; pass --rooms-dir.");
                return ExitUsage;
            }
            var catalog = RoomCatalog.LoadDirectory(roomsDir);
            var spoilerJson = options.Spoiler is null ? null : await File.ReadAllTextAsync(options.Spoiler, cancellationToken);
            if (args[0] is "route" or "playthrough")
            {
                if (spoilerJson is null)
                {
                    error.WriteLine($"{args[0]} needs --spoiler <file>.");
                    return ExitUsage;
                }
                var route = RoutePlanner.FromSpoiler(spoilerJson, catalog);
                if (args[0] == "route")
                    return WriteRoute(route, options.Json, output);
                return await PlaythroughAsync(route, catalog, options, output, error, cancellationToken);
            }
            IReadOnlyList<string> rooms;
            try
            {
                rooms = SelectRooms(catalog, options, spoilerJson);
            }
            catch (ArgumentException ex)
            {
                error.WriteLine(ex.Message);
                return ExitUsage;
            }
            var changes = spoilerJson is null ? [] : ExpectedDoors.ReadSpoilerDoors(spoilerJson);
            var allDoors = ExpectedDoors.Build(catalog, rooms, changes);
            var known = allDoors.Select(d => d.Key).ToHashSet(StringComparer.OrdinalIgnoreCase);
            var unknownDoors = options.Doors.Where(d => !known.Contains(d)).Order(StringComparer.OrdinalIgnoreCase).ToList();
            if (unknownDoors.Count > 0)
            {
                error.WriteLine($"Unknown door{(unknownDoors.Count == 1 ? "" : "s")} {string.Join(", ", unknownDoors.Select(d => $"'{d}'"))}: --doors takes room/door ids from the room data, such as tr05/0.");
                return ExitUsage;
            }
            var doors = allDoors
                .Where(d => options.Doors.Count == 0 || options.Doors.Contains(d.Key))
                .Take(options.MaxDoors ?? int.MaxValue)
                .ToList();

            switch (args[0])
            {
                case "plan":
                    WritePlans(doors, output);
                    return ExitOk;
                case "door-sweep":
                {
                    var previous = options.Resume is { } resumePath && File.Exists(resumePath) ? DoorSweepReport.Load(resumePath) : null;
                    if (previous is not null)
                    {
                        doors = previous.DoorsToResume(doors);
                        output.WriteLine($"resuming: {previous.Results.Count(r => r.IsDone)} doors done in {previous.Summary.Launches} launches");
                    }
                    output.WriteLine($"door sweep: {doors.Count} doors in {rooms.Count} rooms");
                    await using var game = await ChannelBotGame.ConnectAsync(options.Pipe, 10000, cancellationToken);
                    await using var trace = options.Trace is null ? null : new StreamWriter(options.Trace) { AutoFlush = true };
                    var sweeper = new DoorSweeper(game, catalog, new DoorSweepOptions
                    {
                        TeleportFallback = !options.NoTeleport,
                        Log = line => output.WriteLine($"[{DateTime.Now:HH:mm:ss}] {line}"),
                        Trace = trace is null ? null : trace.WriteLine,
                    });
                    var report = await sweeper.RunAsync(doors, cancellationToken);
                    if (previous is not null)
                        report = previous.Resume(report);
                    var outDir = options.Out ?? Directory.GetCurrentDirectory();
                    report.Write(outDir);
                    var s = report.Summary;
                    output.WriteLine($"{s.Doors} doors: {s.Pass} passed, {s.Failures} failed, {s.Warnings} warnings, {s.Skipped} skipped{(s.Aborted ? $", aborted: {s.AbortReason}" : "")}");
                    output.WriteLine($"report: {Path.Combine(outDir, "door-sweep.md")}");
                    if (report.NeedsRestart)
                        output.WriteLine($"{s.Remaining} doors left: restart the game and run again with --resume");
                    return DoorSweepExitCode(report);
                }
                default:
                    error.WriteLine($"unknown command '{args[0]}'");
                    error.WriteLine(Usage);
                    return ExitUsage;
            }
        }

        // 3 while a door runs on the next launch (verify-seed.ps1 restarts the game), then 1 on failures.
        internal static int DoorSweepExitCode(DoorSweepReport report) =>
            report.NeedsRestart ? ExitRestart : report.HasFailures ? ExitFailures : ExitOk;

        internal static IReadOnlyList<string> SelectRooms(RoomCatalog catalog, Options options, string? spoilerJson)
        {
            if (options.All)
                return [.. catalog.CanonicalRooms.Where(r => r.Doors.Count > 0).Select(r => r.Id)];
            var rooms = new List<string>(options.Rooms);
            rooms.AddRange(options.Doors.Select(d => d.Split('/')[0]));
            if (rooms.Count == 0 && spoilerJson is not null)
            {
                rooms.AddRange(ExpectedDoors.ReadSpoilerDoors(spoilerJson).Select(c => c.Room));
                if (rooms.Count == 0)
                    rooms.AddRange(ExpectedDoors.ReadSpoilerRooms(spoilerJson));
            }
            if (rooms.Count == 0)
                throw new ArgumentException("No rooms: pass --rooms, --doors, --all or a --spoiler with door changes.");
            foreach (var room in rooms)
            {
                if (catalog.Get(room) is null)
                    throw new ArgumentException($"Unknown room '{room}'.");
            }
            return [.. rooms.Distinct(StringComparer.OrdinalIgnoreCase)];
        }

        internal static int WriteRoute(RoutePlan route, bool json, TextWriter output)
        {
            if (json)
            {
                output.WriteLine(route.ToJson());
                return ExitOk;
            }
            output.WriteLine($"start {route.Layout.StartRoom}:{route.Layout.StartEntry}, {route.Steps.Count} steps, {route.Unplannable.Count()} unplannable{(route.Playthrough.Completed ? "" : ", the checker can not complete the seed")}");
            foreach (var step in route.Steps)
                output.WriteLine(step.ToString());
            return ExitOk;
        }

        private static async Task<int> PlaythroughAsync(RoutePlan route, RoomCatalog catalog, Options options, TextWriter output, TextWriter error, CancellationToken ct)
        {
            if (options.FromStep >= route.Steps.Count)
            {
                error.WriteLine($"--from-step must be below {route.Steps.Count}.");
                return ExitUsage;
            }
            var outDir = options.Out ?? Directory.GetCurrentDirectory();
            output.WriteLine($"playthrough: {route.Steps.Count} steps from step {options.FromStep}, {route.Unplannable.Count()} unplannable");
            await using var game = await ChannelBotGame.ConnectAsync(options.Pipe, 10000, ct);
            await using var trace = options.Trace is null ? null : new StreamWriter(options.Trace) { AutoFlush = true };
            var runner = new PlaythroughRunner(game, catalog, route, new PlaythroughOptions
            {
                FromStep = options.FromStep,
                Spoiler = options.Spoiler,
                Log = line => output.WriteLine($"[{DateTime.Now:HH:mm:ss}] {line}"),
                Trace = trace is null ? null : trace.WriteLine,
            });
            var report = await runner.RunAsync(outDir, ct);
            output.WriteLine(report.Summary);
            output.WriteLine($"report: {Path.Combine(outDir, "playthrough.md")}");
            if (report.StoppedAt is int stopped)
                output.WriteLine($"resume: --from-step {stopped}");
            return report.ExitCode;
        }

        internal static void WritePlans(IEnumerable<ExpectedDoor> doors, TextWriter output)
        {
            foreach (var door in doors)
            {
                var grid = new WalkGrid(door.Room.Floor);
                var plan = DoorPlanner.Plan(door.Room, door.Door, grid);
                var route = plan.Routes.FirstOrDefault();
                string from = route is null ? "teleport" : $"entry {route.Entry.Index}, {route.Length(grid):0} units, {route.Waypoints.Count} waypoints";
                output.WriteLine(plan.IsPlayable
                    ? $"{door.Key} -> {door.ExpectedText}: {plan.Binding!.CondName} zone {plan.Binding.ZoneLayer}[{plan.Binding.Zone}] level {plan.Level}, {plan.Goals.Count} goal cells, {from}"
                    : $"{door.Key} -> {door.ExpectedText}: skipped ({plan.Problem})");
            }
        }

        private static async Task<int> MeasureAsync(Options options, TextWriter output, CancellationToken ct)
        {
            var roomsDir = options.RoomsDir ?? FindRoomsDirectory();
            var room = roomsDir is null ? null : RoomCatalog.LoadDirectory(roomsDir).Get(options.Room);
            if (room is null)
            {
                output.WriteLine($"room {options.Room} not found in data/rooms");
                return ExitUsage;
            }
            await using var game = await ChannelBotGame.ConnectAsync(options.Pipe, 10000, ct);
            await game.SetInvincibleAsync(true, ct);
            var probe = new MovementProbe(game, line => output.WriteLine($"[{DateTime.Now:HH:mm:ss}] {line}"));
            var trials = await probe.RunAsync(room, options.Entry, ct);
            var outDir = options.Out ?? Directory.GetCurrentDirectory();
            Directory.CreateDirectory(outDir);
            await File.WriteAllTextAsync(Path.Combine(outDir, "movement.json"), MovementProbe.ToJson(trials), ct);
            await File.WriteAllTextAsync(Path.Combine(outDir, "movement.md"), MovementProbe.ToMarkdown(trials), ct);
            output.Write(MovementProbe.ToMarkdown(trials));
            return ExitOk;
        }

        private static async Task<int> BenchmarkAsync(Options options, TextWriter output, TextWriter error, CancellationToken ct)
        {
            if (options.Report is null || !File.Exists(options.Report))
            {
                error.WriteLine("benchmark needs --report <door-sweep.json>.");
                return ExitUsage;
            }
            var report = DoorSweepReport.Load(options.Report);
            var doorSet = options.Doors.Count == 0 ? null : options.Doors;
            var benchmark = SweepBenchmark.From(report.Results, options.Label ?? Path.GetFileName(Path.GetDirectoryName(Path.GetFullPath(options.Report))) ?? "sweep",
                launches: report.Summary.Launches, doorSet: doorSet) with
                {
                    Date = DateTime.UtcNow.ToString("yyyy-MM-dd", System.Globalization.CultureInfo.InvariantCulture),
                    Commit = options.Commit ?? SweepBenchmark.GitCommit(AppContext.BaseDirectory),
                };
            output.Write(SweepBenchmark.TableHeader);
            output.Write(benchmark.ToTableRow());
            if (options.Append is { } path)
                await File.AppendAllTextAsync(path, benchmark.ToJsonLine() + "\n", ct);
            return ExitOk;
        }

        private static string? FindRoomsDirectory()
        {
            foreach (var start in new[] { Directory.GetCurrentDirectory(), AppContext.BaseDirectory })
            {
                for (var dir = new DirectoryInfo(start); dir is not null; dir = dir.Parent)
                {
                    var candidate = Path.Combine(dir.FullName, "data", "rooms");
                    if (File.Exists(Path.Combine(candidate, "index.json")))
                        return candidate;
                }
            }
            return null;
        }

        internal sealed class Options
        {
            public List<string> Rooms { get; } = [];
            public HashSet<string> Doors { get; } = new(StringComparer.OrdinalIgnoreCase);
            public bool All { get; private set; }
            public string? Spoiler { get; private set; }
            public string? Out { get; private set; }
            public string? RoomsDir { get; private set; }
            public string Pipe { get; private set; } = BotProtocolConstants.PipeName;
            public bool NoTeleport { get; private set; }
            public int? MaxDoors { get; private set; }
            public string? Trace { get; private set; }
            public string? Resume { get; private set; }
            public string Room { get; private set; } = "tr02";
            public int Entry { get; private set; }
            public string? Report { get; private set; }
            public string? Commit { get; private set; }
            public string? Label { get; private set; }
            public string? Append { get; private set; }
            public int FromStep { get; private set; }
            public bool Json { get; private set; }

            public static Options Parse(string[] args)
            {
                var o = new Options();
                for (int i = 0; i < args.Length; i++)
                {
                    string Value() => i + 1 < args.Length ? args[++i] : throw new ArgumentException($"{args[i]} needs a value.");
                    switch (args[i])
                    {
                        case "--rooms":
                            o.Rooms.AddRange(Split(Value()));
                            break;
                        case "--doors":
                            foreach (var d in Split(Value()))
                                o.Doors.Add(d);
                            break;
                        case "--all":
                            o.All = true;
                            break;
                        case "--spoiler":
                            o.Spoiler = Value();
                            break;
                        case "--out":
                            o.Out = Value();
                            break;
                        case "--rooms-dir":
                            o.RoomsDir = Value();
                            break;
                        case "--pipe":
                            o.Pipe = Value();
                            break;
                        case "--no-teleport":
                            o.NoTeleport = true;
                            break;
                        case "--room":
                            o.Room = Value();
                            break;
                        case "--entry":
                            o.Entry = int.TryParse(Value(), out var entry) && entry >= 0 ? entry : throw new ArgumentException("--entry needs a number.");
                            break;
                        case "--report":
                            o.Report = Value();
                            break;
                        case "--commit":
                            o.Commit = Value();
                            break;
                        case "--label":
                            o.Label = Value();
                            break;
                        case "--append":
                            o.Append = Value();
                            break;
                        case "--resume":
                            o.Resume = Value();
                            break;
                        case "--from-step":
                            o.FromStep = int.TryParse(Value(), out var step) && step >= 0 ? step : throw new ArgumentException("--from-step needs a step index (0 or more).");
                            break;
                        case "--json":
                            o.Json = true;
                            break;
                        case "--trace":
                            o.Trace = Value();
                            break;
                        case "--max-doors":
                            o.MaxDoors = int.TryParse(Value(), out var n) && n > 0 ? n : throw new ArgumentException("--max-doors needs a positive number.");
                            break;
                        default:
                            throw new ArgumentException($"Unknown option '{args[i]}'.");
                    }
                }
                return o;
            }

            private static IEnumerable<string> Split(string value) =>
                value.Split([',', ' '], StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries);
        }
    }
}
