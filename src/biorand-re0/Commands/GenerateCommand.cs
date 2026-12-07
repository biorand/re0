using System.ComponentModel;
using Spectre.Console;
using Spectre.Console.Cli;

namespace IntelOrca.Biohazard.BioRand.RE0.Cli.Commands;

internal sealed class GenerateCommand : AsyncCommand<GenerateCommand.Settings>
{
    public sealed class Settings : CommandSettings
    {
        [Description("Seed to generate")]
        [CommandOption("-s|--seed")]
        public int Seed { get; init; }

        [Description("Configuration JSON file to use")]
        [CommandOption("-c|--config")]
        public string? ConfigPath { get; init; }

        [Description("Resident Evil 0 HD install directory")]
        [CommandOption("-i|--input")]
        public string? InputPath { get; init; }

        [Description("Output zip file. The spoiler log is written next to it as <name>-log.html.")]
        [CommandOption("-o|--output")]
        public string? OutputPath { get; init; }

        [Description("Also write a machine-readable spoiler log next to the zip as <name>-spoiler.json")]
        [CommandOption("--spoiler-json")]
        public bool SpoilerJson { get; init; }

        /// <summary>
        /// Test only: rooms (e.g. tr06) whose enemies are removed, for automated in-game tests.
        /// </summary>
        [CommandOption("--test-only-remove-enemies", IsHidden = true)]
        public string[] TestOnlyRemoveEnemies { get; init; } = [];
    }

    public override ValidationResult Validate(CommandContext context, Settings settings)
    {
        if (string.IsNullOrEmpty(settings.InputPath))
            return ValidationResult.Error("Game directory not specified (-i)");
        if (!Directory.Exists(settings.InputPath))
            return ValidationResult.Error($"Game directory not found: {settings.InputPath}");
        if (string.IsNullOrEmpty(settings.OutputPath))
            return ValidationResult.Error("Output path not specified (-o)");
        if (!string.IsNullOrEmpty(settings.ConfigPath) && !File.Exists(settings.ConfigPath))
            return ValidationResult.Error($"Configuration file not found: {settings.ConfigPath}");
        return base.Validate(context, settings);
    }

    public override async Task<int> ExecuteAsync(CommandContext context, Settings settings, CancellationToken cancellationToken)
    {
        var input = new RandomizerInput
        {
            Seed = settings.Seed
        };
        if (!string.IsNullOrEmpty(settings.ConfigPath))
        {
            var configJson = await File.ReadAllTextAsync(settings.ConfigPath, cancellationToken);
            input.Configuration = RandomizerConfiguration.FromJson(configJson);
        }

        var randomizer = new Re0Randomizer();
        var output = randomizer.Randomize(input, new Re0RandomizerOptions
        {
            GameInputPath = settings.InputPath,
            TestOnlyRemoveEnemiesInRooms = settings.TestOnlyRemoveEnemies,
        });

        var mod = output.Assets.First(x => x.FileName.EndsWith(".zip", StringComparison.OrdinalIgnoreCase));
        var outputPath = Path.GetFullPath(settings.OutputPath!);
        var outputDirectory = Path.GetDirectoryName(outputPath);
        if (!string.IsNullOrEmpty(outputDirectory))
            Directory.CreateDirectory(outputDirectory);
        await File.WriteAllBytesAsync(outputPath, mod.Data, cancellationToken);
        AnsiConsole.MarkupLine("Generated seed {0} to {1}", settings.Seed, Markup.Escape(outputPath));

        var log = output.Assets.FirstOrDefault(x => x.FileName.EndsWith(".html", StringComparison.OrdinalIgnoreCase));
        if (log != null)
        {
            var logPath = GetSpoilerLogPath(outputPath);
            await File.WriteAllBytesAsync(logPath, log.Data, cancellationToken);
            AnsiConsole.MarkupLine("Spoiler log: {0}", Markup.Escape(logPath));
        }

        if (settings.SpoilerJson)
        {
            var json = Mod.SpoilerJson.CreateBytes(
                randomizer.Map,
                settings.Seed,
                randomizer.Generate(input),
                randomizer.BuildVersion,
                settings.TestOnlyRemoveEnemies);
            var jsonPath = GetSpoilerJsonPath(outputPath);
            await File.WriteAllBytesAsync(jsonPath, json, cancellationToken);
            AnsiConsole.MarkupLine("Spoiler JSON: {0}", Markup.Escape(jsonPath));
        }
        return 0;
    }

    public static string GetSpoilerJsonPath(string zipPath) =>
        Path.Combine(Path.GetDirectoryName(zipPath) ?? "", Path.GetFileNameWithoutExtension(zipPath) + "-spoiler.json");

    public static string GetSpoilerLogPath(string zipPath) =>
        Path.Combine(Path.GetDirectoryName(zipPath) ?? "", Path.GetFileNameWithoutExtension(zipPath) + "-log.html");
}
