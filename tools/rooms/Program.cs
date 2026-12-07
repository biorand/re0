namespace IntelOrca.Biohazard.BioRand.RE0.Rooms;

internal static class Program
{
    public static int Main(string[] args)
    {
        try
        {
            return Run(args);
        }
        catch (Exception ex) when (ex is ArgumentException or FileNotFoundException or DirectoryNotFoundException or InvalidDataException)
        {
            Console.Error.WriteLine($"error: {ex.Message}");
            return 1;
        }
    }

    private static int Run(string[] args)
    {
        string? gamePath = null;
        string? outputDir = null;
        string? overridesPath = null;
        var overridesExplicit = false;
        HashSet<string>? roomFilter = null;
        var checkOnly = false;

        for (var i = 0; i < args.Length; i++)
        {
            var arg = args[i];
            switch (arg)
            {
                case "--help" or "-h":
                    PrintUsage();
                    return 0;
                case "--check":
                    checkOnly = true;
                    break;
                case "--game":
                    gamePath = RequireValue(args, ref i, arg);
                    break;
                case "--out":
                    outputDir = RequireValue(args, ref i, arg);
                    break;
                case "--overrides":
                    overridesPath = RequireValue(args, ref i, arg);
                    overridesExplicit = true;
                    break;
                case "--rooms":
                {
                    var raw = RequireValue(args, ref i, arg);
                    roomFilter ??= new HashSet<string>(StringComparer.Ordinal);
                    foreach (var item in raw.Split(',', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries))
                        roomFilter.Add(item.ToLowerInvariant());
                    break;
                }
                default:
                    throw new ArgumentException($"Unknown argument: {arg}");
            }
        }

        gamePath ??= Environment.GetEnvironmentVariable("RE0_GAME_DIR");
        if (string.IsNullOrWhiteSpace(gamePath))
        {
            PrintUsage();
            return 1;
        }

        var repoRoot = FindRepositoryRoot();
        outputDir ??= repoRoot != null
            ? Path.Combine(repoRoot, "data", "rooms")
            : throw new ArgumentException("--out is required when run outside the repository.");

        overridesPath ??= Path.Combine(outputDir, "overrides.json");
        if (overridesExplicit && !File.Exists(overridesPath))
            throw new FileNotFoundException($"Overrides file not found: {overridesPath}", overridesPath);

        var overrides = RoomDataOverrides.LoadIfExists(overridesPath);
        var generator = new RoomDataGenerator();
        var bundle = generator.Generate(gamePath, overrides, roomFilter);

        foreach (var warning in bundle.Warnings)
            Console.Error.WriteLine($"warning: {warning}");

        if (bundle.Errors.Count > 0)
        {
            foreach (var error in bundle.Errors)
                Console.Error.WriteLine($"error: {error}");
            return 1;
        }

        var isFiltered = roomFilter != null && roomFilter.Count > 0;
        if (checkOnly)
        {
            var mismatches = RoomDataGenerator.CheckOutput(bundle, outputDir, checkIndex: !isFiltered);
            if (mismatches.Count > 0)
            {
                foreach (var m in mismatches)
                    Console.Error.WriteLine(m);
                return 1;
            }
            Console.WriteLine($"Verified {bundle.Rooms.Count} rooms in {outputDir} (byte-identical).");
            return 0;
        }

        if (isFiltered)
        {
            RoomDataGenerator.WriteOutput(bundle, outputDir, writeIndex: false);
            Console.WriteLine($"Wrote {bundle.Rooms.Count} filtered room file(s) to {outputDir}.");
            return 0;
        }

        RoomDataGenerator.WriteOutput(bundle, outputDir);
        Console.WriteLine(
            $"Wrote {bundle.Index.RoomCount} rooms ({bundle.Index.CanonicalCount} canonical, {bundle.Index.VariantCount} variants) to {outputDir}.");
        return 0;
    }

    private static string RequireValue(string[] args, ref int index, string flag)
    {
        if (index + 1 >= args.Length)
            throw new ArgumentException($"Missing value for {flag}.");
        return args[++index];
    }

    private static string? FindRepositoryRoot()
    {
        var dir = new DirectoryInfo(Directory.GetCurrentDirectory());
        while (dir != null && !File.Exists(Path.Combine(dir.FullName, "biorand-re0.slnx")))
            dir = dir.Parent;
        return dir?.FullName;
    }

    private static void PrintUsage()
    {
        Console.Error.WriteLine(
            "Usage: dotnet run --project tools/rooms -- --game <RE0 install folder> [--out <dir>] [--overrides <file>] [--rooms tr05,sh0e] [--check]");
    }
}
