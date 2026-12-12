using System.Collections.Immutable;
using System.Reflection;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using IntelOrca.Biohazard.BioRand.RE0.Doors;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Mod;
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
    /// <summary>
    /// The spoiler log, at the root of the mod (<c>mods/biorand.zip</c>).
    /// </summary>
    public const string LogFileName = "log.txt";

    /// <summary>
    /// The seed, configuration and version, at the root of the mod (<c>biorand-re0.json</c> before
    /// biorand/re0#147).
    /// </summary>
    public const string MetadataFileName = "config.json";

    /// <summary>
    /// What the loader needs to know about the mod, at its root (biorand/re0#147): its name and description, and the
    /// seed's loader settings (start room, partner, item box). It replaces <c>start.ini</c> and <c>seed.ini</c>; see
    /// the Loader wiki page.
    /// </summary>
    public const string ModIniFileName = "mod.ini";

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

    private Re0Generation Generate(RandomizerInput input, RandomizerConfiguration configuration, IReadOnlyCollection<string>? excludedRooms = null) =>
        Re0Generator.Generate(Map, configuration, input.Seed, excludedRooms: excludedRooms);

    private RandomizerConfiguration GetConfiguration(RandomizerInput input) =>
        DefaultConfiguration + (input.Configuration ?? new RandomizerConfiguration());

    public RandomizerOutput Randomize(RandomizerInput input, Re0RandomizerOptions? options = null)
    {
        options ??= new Re0RandomizerOptions();
        var configuration = GetConfiguration(input);

        if (string.IsNullOrEmpty(options.GameInputPath))
            throw new RandomizerUserException("The game directory is not set.");
        CheckDoorGameData(options.GameInputPath, configuration);

        var generation = Generate(input, configuration, options.TestOnlyRemoveEnemiesInRooms);
        var generatedAt = options.GeneratedAt ?? DateTimeOffset.UtcNow;
        var itemBox = ItemBoxOptions.FromConfiguration(configuration);
        var mod = new ModBuilder(options.GameInputPath)
            .AddFile(MetadataFileName, CreateMetadata(input, configuration, options))
            .AddFile(LogFileName, Encoding.UTF8.GetBytes(CreateLogHeader(input, configuration, generatedAt) + generation.SpoilerLog))
            .AddFile(ModIniFileName, CreateModIni(input.Seed, BuildVersion, generation.DoorResult?.Start, itemBox));
        mod.ArrangeEdits.AddRange(ItemArrangeEdits.Create(Map, generation.Placements));
        mod.ArrangeEdits.AddRange(EnemyArrangeEdits.Create(
            generation.TypeEdits,
            except: options.TestOnlyRemoveEnemiesInRooms,
            removedOnNormal: generation.EnemyCount.Removed));
        mod.ArrangeEdits.AddRange(EnemyArrangeEdits.Remove(generation.EnemyCount.Removed));
        mod.ArrangeAdditions.AddRange(EnemyArrangeEdits.Add(generation.EnemyCount.Added));
        mod.ArrangeEdits.AddRange(TestOnlyEdits.RemoveEnemies(mod, options.TestOnlyRemoveEnemiesInRooms));
        mod.MemoryPatches.AddRange(EnemyHealthPatches.Create(generation.Health));
        mod.DoorChanges.AddRange(generation.Doors);
        AddItemBox(mod, itemBox, options.GameInputPath);
        var modZip = mod.BuildZip();
        var spoilerLog = SpoilerLogHtml.Create(Map, input.Seed, generation, BuildVersion);

        var assets = ImmutableArray.Create(
            new RandomizerOutputAsset(
                "1-mod",
                "Mod",
                "Extract into your Resident Evil 0 HD install folder and overwrite. Normal difficulty only.",
                GetModFileName(input.Seed),
                modZip),
            new RandomizerOutputAsset(
                "2-log",
                "Spoiler log",
                "Every key, item and enemy change for this seed.",
                GetSpoilerLogFileName(input.Seed),
                Encoding.UTF8.GetBytes(spoilerLog)));

        return new RandomizerOutput(
            assets,
            "Extract the zip into your Resident Evil 0 HD install folder (the folder containing re0hd.exe) " +
            "and overwrite the existing files, so that dinput8.dll and the mods folder sit next to re0hd.exe. " +
            "Start a new game on Normal: the other difficulties are not randomized. " +
            "If you installed a seed before that had a biorand folder, delete that folder. " +
            "To uninstall, delete dinput8.dll and the mods folder.");
    }

    /// <summary>
    /// Door randomization rewrites room scripts, which are read from <c>nativePC/arc/scene/*.arc</c>.
    /// Fails before generating anything when that folder is missing (for example on an agent whose
    /// data folder only has <c>loctbl.arc</c>). The archives a seed needs are checked again when the
    /// mod is built.
    /// </summary>
    private static void CheckDoorGameData(string gamePath, RandomizerConfiguration configuration)
    {
        if (!DoorRandomizerOptions.FromConfiguration(configuration).Enabled)
            return;
        var sceneDirectory = ModBuilder.GetNativePath(gamePath, DoorScriptPatcher.SceneArcDirectory);
        if (!Directory.Exists(sceneDirectory) || !Directory.EnumerateFiles(sceneDirectory, "*.arc").Any())
        {
            throw new RandomizerUserException(
                $"Door randomization needs the game's scene archives (nativePC/{DoorScriptPatcher.SceneArcDirectory}/*.arc), " +
                "which are missing from the game directory. Turn off door randomization or add them.");
        }
    }

    /// <summary>
    /// The item box (biorand/re0#129); its loader settings are in <see cref="ModIniFileName"/>. With
    /// <see cref="ItemBoxMode.Typewriter"/>, the typewriter messages of every language; with
    /// <see cref="ItemBoxMode.Box"/> (biorand/re0#132), the box model from RE1HD and a box in every
    /// typewriter room (<see cref="ItemBoxRooms"/>). In either mode, unless <see cref="ItemBoxOptions.List"/> is off
    /// (biorand/re0#161), RE1HD's box list over the inventory's box window (<see cref="ItemBoxList"/>,
    /// biorand/re0#133). The RE1HD files are embedded
    /// (<see cref="ItemBoxData"/>, biorand/re0#158). Nothing with the item box set to None.
    /// </summary>
    internal static void AddItemBox(ModBuilder mod, ItemBoxOptions itemBox, string gamePath)
    {
        if (!itemBox.Enabled)
            return;
        if (itemBox.Mode == ItemBoxMode.Box)
        {
            mod.AddFile(ItemBoxData.BoxArcPath, ItemBoxData.GetBoxArc());
            mod.ItemBoxes.AddRange(ItemBoxRooms.Placements);
        }
        else
        {
            foreach (var (path, data) in ItemBoxMessages.BuildArcs(gamePath))
                mod.AddFile(ModBuilder.GetModPath(path), data);
        }
        if (itemBox.List)
        {
            foreach (var (path, data) in ItemBoxData.GetListFiles())
                mod.AddFile(path, data);
        }
    }

    /// <summary>
    /// <see cref="ModIniFileName"/> (biorand/re0#147): <c>key=value</c> lines the loader reads. <c>name</c> and
    /// <c>description</c> name the mod in the loader's log. With door randomization, <c>start=&lt;room&gt;:&lt;entry&gt;</c>:
    /// on a new game the loader brings Billy into the party and warps to this room; Solo (biorand/re0#164) adds
    /// <c>partner=0</c> (straight to the room, Rebecca alone) and <c>partner_join=&lt;room&gt;:&lt;entry&gt;</c> (Billy joins
    /// there, the end piece's entrance). With an item box, <c>item_box</c> and <c>allow_leave</c>.
    /// </summary>
    internal static byte[] CreateModIni(int seed, string version, DoorStart? start, ItemBoxOptions itemBox)
    {
        var text = new StringBuilder();
        text.Append("# BioRand: what the loader needs to know about this mod (see the Loader wiki page)\n");
        text.Append($"name=BioRand RE0 seed {seed}\n");
        text.Append($"description=Resident Evil 0 randomizer seed {seed}, BioRand {(string.IsNullOrEmpty(version) ? "(unknown version)" : version)}\n");
        if (start != null)
        {
            text.Append($"start={start.Room}:{start.Entry}\n");
            if (start.Solo)
            {
                text.Append("partner=0\n");
                if (start.PartnerJoin is var (room, entry))
                    text.Append($"partner_join={room}:{entry}\n");
            }
        }
        if (itemBox.Enabled)
            text.Append(itemBox.ToModIni());
        return Encoding.ASCII.GetBytes(text.ToString());
    }

    /// <summary>
    /// The header of <see cref="LogFileName"/> (biorand/re0#147), as in classic BioRand: the version (the git SHA of
    /// the build), when the seed was generated, the seed and profile, and every option that differs from its default.
    /// </summary>
    internal string CreateLogHeader(RandomizerInput input, RandomizerConfiguration configuration, DateTimeOffset generatedAt)
    {
        var sb = new StringBuilder();
        sb.Append("BioRand: A Resident Evil 0 HD Randomizer\n");
        sb.Append($"Version: {(string.IsNullOrEmpty(BuildVersion) ? "unknown" : BuildVersion)}\n");
        sb.Append($"Generated: {generatedAt.ToUniversalTime():yyyy-MM-dd HH:mm:ss} UTC\n");
        sb.Append($"Seed: {input.Seed}\n");
        if (!string.IsNullOrEmpty(input.ProfileName))
            sb.Append($"Profile: {input.ProfileName}{(string.IsNullOrEmpty(input.ProfileAuthor) ? "" : $" by {input.ProfileAuthor}")}\n");

        var defaults = JsonNode.Parse(DefaultConfiguration.ToJson(false))!.AsObject();
        var values = JsonNode.Parse(configuration.ToJson(false))!.AsObject();
        var changed = values
            .Where(x => !defaults.TryGetPropertyValue(x.Key, out var d) || !JsonNode.DeepEquals(d, x.Value))
            .OrderBy(x => x.Key, StringComparer.Ordinal)
            .ToArray();
        sb.Append(changed.Length == 0 ? "Configuration: defaults\n" : "Configuration (changed from the defaults):\n");
        foreach (var (key, value) in changed)
            sb.Append($"  {key}: {value?.ToJsonString() ?? "null"}\n");
        sb.Append(new string('=', 80)).Append("\n\n");
        return sb.ToString();
    }

    public static string GetModFileName(int seed) => $"biorand-re0-{seed}.zip";

    public static string GetSpoilerLogFileName(int seed) => $"biorand-re0-{seed}-log.html";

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
