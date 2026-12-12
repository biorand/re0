using System.ComponentModel;
using IntelOrca.Biohazard.BioRand.RE0.Mod;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;
using IntelOrca.Biohazard.Mt.Arrange;
using Spectre.Console;
using Spectre.Console.Cli;

namespace IntelOrca.Biohazard.BioRand.RE0.Cli.Commands;

internal sealed class AgentCommand : AsyncCommand<AgentCommand.Settings>
{
    public sealed class Settings : CommandSettings
    {
        [Description("Host")]
        [CommandArgument(0, "<host>")]
        public required string Host { get; init; }

        [Description("API key")]
        [CommandOption("-k|--key")]
        public string? ApiKey { get; init; }

        [Description("Resident Evil 0 HD install directory")]
        [CommandOption("-i|--input")]
        public string? InputPath { get; init; }

        [Description("Run as the beta randomizer")]
        [CommandOption("-b|--beta")]
        public bool Beta { get; init; }
    }

    public override ValidationResult Validate(CommandContext context, Settings settings)
    {
        if (string.IsNullOrEmpty(settings.ApiKey))
            return ValidationResult.Error("API key not specified (-k)");
        if (string.IsNullOrEmpty(settings.InputPath))
            return ValidationResult.Error("Game directory not specified (-i)");
        if (!Directory.Exists(settings.InputPath))
            return ValidationResult.Error($"Game directory not found: {settings.InputPath}");
        // Fail at start-up, not on every queued seed.
        if (!File.Exists(ModBuilder.GetNativePath(settings.InputPath, LocTbl.ArcPath)))
            return ValidationResult.Error($"Game file not found: nativePC/{LocTbl.ArcPath.Replace('\\', '/')}. Check the game directory (-i).");
        if (!LoaderDll.IsAvailable)
            return ValidationResult.Error("This build does not contain the loader (dinput8.dll), so it can not make mods. Build it with tools/build-loader.sh (Docker) or src/loader/build.ps1 (Windows), then rebuild.");
        return base.Validate(context, settings);
    }

    public override async Task<int> ExecuteAsync(CommandContext context, Settings settings, CancellationToken cancellationToken)
    {
        var gameId = await GetGameIdAsync(settings.Host, Re0Randomizer.GameMoniker)
            ?? throw new Exception($"{Re0Randomizer.GameMoniker} game moniker not found.");
        // The Box item box is never made here: its seeds carry a model and textures built from Resident Evil
        // HD Remaster's files, which must not reach players who don't own that game (biorand/re0#132). The
        // configuration doesn't offer it, and RE1HD_GAME_DIR is ignored.
        var options = new Re0RandomizerOptions
        {
            GameInputPath = settings.InputPath,
            Beta = settings.Beta,
            Re1hdGamePath = null,
        };
        var handler = new RandomizerAgentHandler(new Re0Randomizer { OfferBox = false }, options);
        using var agent = new RandomizerAgent(settings.Host, settings.ApiKey!, gameId, handler);

        using var cts = CancellationTokenSource.CreateLinkedTokenSource(cancellationToken);
        ConsoleCancelEventHandler cancelHandler = (_, e) =>
        {
            e.Cancel = true;
            cts.Cancel();
        };
        Console.CancelKeyPress += cancelHandler;
        try
        {
            await agent.RunAsync(cts.Token);
        }
        catch (OperationCanceledException) when (cts.IsCancellationRequested)
        {
        }
        finally
        {
            Console.CancelKeyPress -= cancelHandler;
        }
        return 0;
    }

    private static async Task<int?> GetGameIdAsync(string uri, string moniker)
    {
        var client = new RandomizerClient(uri);
        var games = await client.GetGamesAsync();
        var game = games.FirstOrDefault(x => x.Moniker == moniker);
        return game?.Id;
    }

    internal sealed class RandomizerAgentHandler(Re0Randomizer randomizer, Re0RandomizerOptions options) : IRandomizerAgentHandler
    {
        public string BuildVersion => randomizer.BuildVersion;
        public RandomizerConfigurationDefinition ConfigurationDefinition => randomizer.ConfigurationDefinition;
        public RandomizerConfiguration DefaultConfiguration => randomizer.DefaultConfiguration;

        public Task<bool> CanGenerateAsync(RandomizerAgent.QueueResponseItem queueItem)
        {
            return Task.FromResult(true);
        }

        public Task<RandomizerOutput> GenerateAsync(RandomizerAgent.QueueResponseItem queueItem, RandomizerInput input)
        {
            if (queueItem.UserTags?.Contains(Re0Randomizer.TesterTag) != true)
            {
                throw new RandomizerUserException("The RE 0 cloud randomizer is currently only available to testers.");
            }
            if (ItemBoxOptions.FromConfiguration(input.Configuration ?? new RandomizerConfiguration()).Mode == ItemBoxMode.Box)
            {
                throw new RandomizerUserException(
                    "The Box item box is only available when you generate the seed yourself, with your own copy of " +
                    "Resident Evil HD Remaster. Choose the Typewriter or None item box instead.");
            }
            return Task.FromResult(randomizer.Randomize(input, options));
        }

        public void LogInfo(string message) => AnsiConsole.MarkupLine("[gray]{0}[/]", Markup.Escape($"{Timestamp} {message}"));
        public void LogError(Exception ex, string message) => AnsiConsole.MarkupLine("[red]{0}[/]", Markup.Escape($"{Timestamp} {message} ({ex.Message}) {ex.StackTrace}"));

        private static string Timestamp => DateTime.Now.ToString("[yyyy-MM-dd HH:mm]");
    }
}
