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

    /// <summary>
    /// Runs the randomizer pipeline without building the mod: key and item placements, and the
    /// enemy record edits (<see cref="Re0Generation.Enemies"/>) for the mod builder to apply to
    /// <c>loctbl.arc</c>.
    /// </summary>
    public Re0Generation Generate(RandomizerInput input) => Generate(input, GetConfiguration(input));

    private Re0Generation Generate(RandomizerInput input, RandomizerConfiguration configuration) =>
        Re0Generator.Generate(Map, configuration, input.Seed);

    private RandomizerConfiguration GetConfiguration(RandomizerInput input) =>
        DefaultConfiguration + (input.Configuration ?? new RandomizerConfiguration());

    public RandomizerOutput Randomize(RandomizerInput input, Re0RandomizerOptions? options = null)
    {
        options ??= new Re0RandomizerOptions();
        var configuration = GetConfiguration(input);

        // Placements and enemy edits are not written to game files yet; the mod carries
        // the seed metadata and the spoiler log.
        var generation = Generate(input, configuration);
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

        return FormatBuildVersion(attribute.InformationalVersion);
    }

    /// <summary>
    /// Reduces an informational version such as "1.0.0+&lt;40-char sha&gt;" to the short (7 character) git sha.
    /// </summary>
    internal static string FormatBuildVersion(string informationalVersion)
    {
        var plusIndex = informationalVersion.IndexOf('+');
        if (plusIndex == -1)
            return informationalVersion;

        var sha = informationalVersion[(plusIndex + 1)..];
        return sha.Length > 7 ? sha[..7] : sha;
    }
}
