using IntelOrca.Biohazard.BioRand.RE0.Bot;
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

        public const string Usage = """
            usage:
              door-sweep [--rooms a,b | --all] [--doors tr05/0,...] [--spoiler <file>] [--out <dir>]
                         [--rooms-dir <dir>] [--pipe <name>] [--no-teleport] [--max-doors <n>] [--trace <file>]
                         [--resume <door-sweep.json>]
              plan       [--rooms a,b | --all] [--rooms-dir <dir>]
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

            var roomsDir = options.RoomsDir ?? FindRoomsDirectory();
            if (roomsDir is null || !Directory.Exists(roomsDir))
            {
                error.WriteLine("data/rooms not found; pass --rooms-dir.");
                return ExitUsage;
            }
            var catalog = RoomCatalog.LoadDirectory(roomsDir);
            var spoilerJson = options.Spoiler is null ? null : await File.ReadAllTextAsync(options.Spoiler, cancellationToken);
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
            var doors = ExpectedDoors.Build(catalog, rooms, changes)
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
                        var done = previous.Results.Where(r => r.IsDone).Select(r => r.Key).ToHashSet(StringComparer.OrdinalIgnoreCase);
                        var retry = previous.Results.Where(r => r.LostTheGame && !r.IsDone).Select(r => r.Key).ToHashSet(StringComparer.OrdinalIgnoreCase);
                        doors = doors.Where(d => !done.Contains(d.Key)).OrderBy(d => retry.Contains(d.Key) ? 0 : 1).ToList();
                        output.WriteLine($"resuming: {done.Count} doors done in {previous.Summary.Launches} launches");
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
                    {
                        output.WriteLine($"{s.Remaining} doors left: restart the game and run again with --resume");
                        return ExitRestart;
                    }
                    return report.HasFailures ? ExitFailures : ExitOk;
                }
                default:
                    error.WriteLine($"unknown command '{args[0]}'");
                    error.WriteLine(Usage);
                    return ExitUsage;
            }
        }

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
                        case "--resume":
                            o.Resume = Value();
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
