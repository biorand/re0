using System.Collections.Immutable;
using System.Reflection;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;

namespace IntelOrca.Biohazard.BioRand.RE0;

/// <summary>
/// Entry point for the Resident Evil 0 HD randomizer. Shared by the
/// <c>generate</c> and <c>agent</c> commands.
/// </summary>
public sealed class Re0Randomizer
{
    public const string GameMoniker = "re0";
    public const string TesterTag = "re0:tester";
    public const string LogFileName = "biorand/log.txt";

    private RandomizerConfigurationDefinition? _configurationDefinition;
    private Map? _map;

    public string BuildVersion { get; } = GetBuildVersion();

    /// <summary>
    /// The game map from <c>data/map.json</c>.
    /// </summary>
    public Map Map => _map ??= Map.LoadEmbedded();

    public RandomizerConfigurationDefinition ConfigurationDefinition =>
        _configurationDefinition ??= Re0ConfigurationDefinition.Create(Map);

    public RandomizerConfiguration DefaultConfiguration => ConfigurationDefinition.GetDefault();

    public RandomizerOutput Randomize(RandomizerInput input, Re0RandomizerOptions? options = null)
    {
        options ??= new Re0RandomizerOptions();
        var configuration = DefaultConfiguration + (input.Configuration ?? new RandomizerConfiguration());

        // Placements are not written to game files yet; the mod carries the seed
        // metadata and the spoiler log.
        var generation = Re0Generator.Generate(Map, configuration, input.Seed);
        var modZip = new ZipFileBuilder()
            .AddEntry("biorand/biorand-re0.json", CreateMetadata(input, configuration, options))
            .AddEntry(LogFileName, Encoding.UTF8.GetBytes(generation.SpoilerLog))
            .Build();

        var assets = ImmutableArray.Create(
            new RandomizerOutputAsset(
                "1-mod",
                "Mod",
                "Extract into your Resident Evil 0 HD install folder.",
                GetModFileName(input.Seed),
                modZip));

        return new RandomizerOutput(
            assets,
            "Extract the zip into your Resident Evil 0 HD install folder (the folder containing re0hd.exe).");
    }

    public static string GetModFileName(int seed) => $"biorand-re0-{seed}.zip";

    private byte[] CreateMetadata(RandomizerInput input, RandomizerConfiguration configuration, Re0RandomizerOptions options)
    {
        var json = new JsonObject
        {
            ["version"] = BuildVersion,
            ["seed"] = input.Seed,
            ["profile"] = input.ProfileName,
            ["beta"] = options.Beta,
            ["config"] = JsonNode.Parse(configuration.ToJson(false)),
        };
        return Encoding.UTF8.GetBytes(json.ToJsonString(new JsonSerializerOptions { WriteIndented = true }));
    }

    private static string GetBuildVersion()
    {
        var attribute = typeof(Re0Randomizer).Assembly.GetCustomAttribute<AssemblyInformationalVersionAttribute>();
        if (attribute == null)
            return string.Empty;

        var version = attribute.InformationalVersion;
        var plusIndex = version.IndexOf('+');
        return plusIndex == -1 ? version : version[(plusIndex + 1)..];
    }
}
