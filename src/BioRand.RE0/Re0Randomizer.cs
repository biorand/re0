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
    /// The seed, configuration and version, at the root of the mod.
    /// </summary>
    public const string MetadataFileName = "biorand-re0.json";

    /// <summary>
    /// Where a new game starts (door randomizer only), at the root of the mod. The loader reads it;
    /// see the Loader wiki page.
    /// </summary>
    public const string StartFileName = "start.ini";

    private RandomizerConfigurationDefinition? _configurationDefinition;
    private Map? _map;

    public string BuildVersion { get; } = GetBuildVersion();

    /// <summary>
    /// The game map from <c>data/map.json</c>.
    /// </summary>
    public Map Map => _map ??= Map.LoadEmbedded();

    /// <summary>
    /// Whether the configuration offers the <see cref="ItemBoxMode.Box"/> item box. Its seeds carry a
    /// model and textures built from Resident Evil HD Remaster's files, so only a generator run by the
    /// player, on their own copy of that game, offers it: the cloud agent sets this to false.
    /// </summary>
    public bool OfferBox { get; init; } = true;

    public RandomizerConfigurationDefinition ConfigurationDefinition =>
        _configurationDefinition ??= Re0ConfigurationDefinition.Create(Map, OfferBox);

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

        if (string.IsNullOrEmpty(options.GameInputPath))
            throw new RandomizerUserException("The game directory is not set.");
        CheckDoorGameData(options.GameInputPath, configuration);

        var generation = Generate(input, configuration);
        var mod = new ModBuilder(options.GameInputPath)
            .AddFile(MetadataFileName, CreateMetadata(input, configuration, options))
            .AddFile(LogFileName, Encoding.UTF8.GetBytes(generation.SpoilerLog));
        mod.ArrangeEdits.AddRange(ItemArrangeEdits.Create(Map, generation.Placements));
        mod.ArrangeEdits.AddRange(EnemyArrangeEdits.Create(generation.Enemies, except: options.TestOnlyRemoveEnemiesInRooms));
        mod.ArrangeEdits.AddRange(TestOnlyEdits.RemoveEnemies(mod, options.TestOnlyRemoveEnemiesInRooms));
        mod.MemoryPatches.AddRange(EnemyHealthPatches.Create(generation.Health));
        mod.DoorChanges.AddRange(generation.Doors);
        if (generation.DoorResult is { } doors)
            mod.AddFile(StartFileName, CreateStartFile(doors.Start));
        AddItemBox(mod, ItemBoxOptions.FromConfiguration(configuration), options.GameInputPath, options.Re1hdGamePath);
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
    /// The item box (biorand/re0#129): <see cref="ItemBoxOptions.SeedIniFileName"/> for the loader. With
    /// <see cref="ItemBoxMode.Typewriter"/>, the typewriter messages of every language; with
    /// <see cref="ItemBoxMode.Box"/> (biorand/re0#132), the box model from RE1HD and a box in every
    /// typewriter room (<see cref="ItemBoxRooms"/>). With RE1HD's files (<paramref name="re1hdGamePath"/>), in
    /// either mode, RE1HD's box list over the inventory's box window (<see cref="ItemBoxList"/>,
    /// biorand/re0#133); without them the box window is the game's own. Nothing with the item box set to None.
    /// A <paramref name="re1hdGamePath"/> whose list files are missing or differ is a user error in either mode:
    /// the path was given for them.
    /// </summary>
    internal static void AddItemBox(ModBuilder mod, ItemBoxOptions itemBox, string gamePath, string? re1hdGamePath = null)
    {
        if (!itemBox.Enabled)
            return;
        var seedIni = itemBox.ToSeedIni();
        if (itemBox.Mode == ItemBoxMode.Box)
        {
            if (string.IsNullOrEmpty(re1hdGamePath))
            {
                throw new RandomizerUserException(
                    "The Box item box isn't available here: it needs Resident Evil HD Remaster's files for the box model, " +
                    $"which this generator doesn't have (set {Re0RandomizerOptions.Re1hdGameDirVariable} to its install folder). " +
                    "Choose the Typewriter or None item box instead.");
            }
            mod.AddFile(ModBuilder.GetModPath(ItemBoxModel.ArcPath), ItemBoxModel.BuildArc(gamePath, re1hdGamePath));
            mod.ItemBoxes.AddRange(ItemBoxRooms.Placements);
        }
        else
        {
            foreach (var (path, data) in ItemBoxMessages.BuildArcs(gamePath))
                mod.AddFile(ModBuilder.GetModPath(path), data);
        }
        if (!string.IsNullOrEmpty(re1hdGamePath))
        {
            foreach (var (path, data) in ItemBoxList.BuildFiles(re1hdGamePath))
                mod.AddFile(ModBuilder.GetModPath(path), data);
        }
        mod.AddFile(ItemBoxOptions.SeedIniFileName, Encoding.ASCII.GetBytes(seedIni));
    }

    /// <summary>
    /// <c>start=&lt;room&gt;:&lt;entry&gt;</c>: on a new game the loader brings Billy into the party and
    /// warps to this room.
    /// </summary>
    internal static byte[] CreateStartFile(DoorStart start) =>
        Encoding.ASCII.GetBytes($"# BioRand: where a new game starts (door randomizer)\nstart={start.Room}:{start.Entry}\n");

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
