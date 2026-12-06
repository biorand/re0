using System.Collections.Immutable;
using System.Reflection;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace IntelOrca.Biohazard.BioRand.RE0;

/// <summary>
/// Entry point for the Resident Evil 0 HD randomizer. Shared by the
/// <c>generate</c> and <c>agent</c> commands.
/// </summary>
public sealed class Re0Randomizer
{
    public const string GameMoniker = "re0";
    public const string TesterTag = "re0:tester";

    private RandomizerConfigurationDefinition? _configurationDefinition;

    public string BuildVersion { get; } = GetBuildVersion();

    public RandomizerConfigurationDefinition ConfigurationDefinition =>
        _configurationDefinition ??= CreateConfigurationDefinition();

    public RandomizerConfiguration DefaultConfiguration => ConfigurationDefinition.GetDefault();

    public RandomizerOutput Randomize(RandomizerInput input, Re0RandomizerOptions? options = null)
    {
        options ??= new Re0RandomizerOptions();
        var configuration = DefaultConfiguration + (input.Configuration ?? new RandomizerConfiguration());

        // Nothing is randomized yet; the mod only carries metadata about the seed.
        var modZip = new ZipFileBuilder()
            .AddEntry("biorand/biorand-re0.json", CreateMetadata(input, configuration, options))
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

    private static RandomizerConfigurationDefinition CreateConfigurationDefinition()
    {
        // Options are added as each randomizer stage is implemented.
        var definition = new RandomizerConfigurationDefinition();
        definition.CreatePage("General");
        return definition;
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
