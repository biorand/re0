using System.IO.Compression;
using System.Text.Json.Nodes;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.Mt.Arc;
using IntelOrca.Biohazard.Mt.EventScript;
using CliProgram = IntelOrca.Biohazard.BioRand.RE0.Cli.Program;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

public sealed class GenerateCommandTests : IDisposable
{
    private readonly string _tempDirectory = Path.Combine(Path.GetTempPath(), $"biorand-re0-tests-{Guid.NewGuid():N}");

    public GenerateCommandTests()
    {
        Directory.CreateDirectory(_tempDirectory);
    }

    public void Dispose()
    {
        Directory.Delete(_tempDirectory, recursive: true);
    }

    [GameDataFact]
    public void Generate_WritesValidZip()
    {
        var gameDirectory = GameData.RequiredDirectory;
        var configPath = Path.Combine(_tempDirectory, "config.json");
        File.WriteAllText(configPath, "{}");
        var outputPath = Path.Combine(_tempDirectory, "out", "biorand-re0-35825.zip");

        var exitCode = CliProgram.CreateApp().Run([
            "generate",
            "--seed", "35825",
            "--config", configPath,
            "-i", gameDirectory,
            "-o", outputPath
        ]);

        Assert.Equal(0, exitCode);
        Assert.True(File.Exists(outputPath));
        var seedZip = File.ReadAllBytes(outputPath);
        Assert.Equal(["dinput8.dll", "mods/biorand.zip"], SeedZip.ReadZip(seedZip).Keys.Order(StringComparer.Ordinal));
        var mod = SeedZip.ReadMod(seedZip);
        Assert.Contains("config.json", mod.Keys);
        Assert.Contains("mod.ini", mod.Keys);
        Assert.DoesNotContain("biorand-re0.json", mod.Keys);
        Assert.Contains("nativePC/arc/arrange/loctbl.arc", mod.Keys);
        Assert.True(File.Exists(Path.Combine(_tempDirectory, "out", "biorand-re0-35825-log.html")));
    }

    [GameDataFact]
    public void Generate_SpoilerJson_IsWrittenOnlyWhenAsked()
    {
        var gameDirectory = GameData.RequiredDirectory;
        var plain = Path.Combine(_tempDirectory, "plain", "biorand-re0-35825.zip");
        var withJson = Path.Combine(_tempDirectory, "json", "biorand-re0-35825.zip");

        Assert.Equal(0, CliProgram.CreateApp().Run(["generate", "--seed", "35825", "-i", gameDirectory, "-o", plain]));
        Assert.Equal(0, CliProgram.CreateApp().Run(["generate", "--seed", "35825", "-i", gameDirectory, "-o", withJson, "--spoiler-json"]));

        Assert.False(File.Exists(Path.Combine(_tempDirectory, "plain", "biorand-re0-35825-spoiler.json")));
        var jsonPath = Path.Combine(_tempDirectory, "json", "biorand-re0-35825-spoiler.json");
        var json = System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(jsonPath))!;
        Assert.Equal(35825, (int)json["seed"]!);
        Assert.NotEmpty(json["items"]!.AsArray());
        Assert.Empty(json["doors"]!.AsArray());
        // The option does not change the mod.
        AssertSameSeed(plain, withJson);
    }

    [GameDataFact]
    public void Generate_SpoilerJson_WithDoorRandomization_IncludesDoorsAndKeepsZipIdentical()
    {
        var gameDirectory = GameData.RequiredDirectory;
        foreach (var (seed, mode) in new[] { (35825, "small"), (7, "large") })
        {
            var rooms = mode == "small" ? 0.0 : 1.0;
            var configPath = Path.Combine(_tempDirectory, $"config-{mode}.json");
            File.WriteAllText(configPath, $$"""{"doors/randomize": true, "doors/rooms-percent": {{rooms * 100}}}""");
            var plain = Path.Combine(_tempDirectory, $"plain-{mode}", $"biorand-re0-{seed}.zip");
            var withJson = Path.Combine(_tempDirectory, $"json-{mode}", $"biorand-re0-{seed}.zip");

            Assert.Equal(0, CliProgram.CreateApp().Run(["generate", "--seed", seed.ToString(), "--config", configPath, "-i", gameDirectory, "-o", plain]));
            Assert.Equal(0, CliProgram.CreateApp().Run(["generate", "--seed", seed.ToString(), "--config", configPath, "-i", gameDirectory, "-o", withJson, "--spoiler-json"]));

            Assert.False(File.Exists(Path.Combine(_tempDirectory, $"plain-{mode}", $"biorand-re0-{seed}-spoiler.json")));
            var jsonPath = Path.Combine(_tempDirectory, $"json-{mode}", $"biorand-re0-{seed}-spoiler.json");
            Assert.True(File.Exists(jsonPath));
            AssertSameSeed(plain, withJson);

            var json = JsonNode.Parse(File.ReadAllText(jsonPath))!;
            var doors = json["doors"]!.AsArray();
            Assert.NotEmpty(doors);

            var mod = SeedZip.ReadMod(File.ReadAllBytes(withJson));
            var scripts = new Dictionary<string, EventScriptFile>(StringComparer.Ordinal);
            foreach (var entry in doors)
            {
                var room = (string)entry!["room"]!;
                if (!scripts.TryGetValue(room, out var script))
                {
                    Assert.True(mod.TryGetValue($"nativePC/arc/scene/{room}.arc", out var arcData), room);
                    scripts[room] = script = EventScriptSceneArc.ReadScript(new ArcFile(arcData), room);
                }

                var offsets = entry["offsets"]!.AsArray().Select(x => (int)x!).ToArray();
                Assert.NotEmpty(offsets);
                if ((bool)entry["sealed"]!)
                    continue;
                var newTarget = (string)entry["newTarget"]!;
                var newTargetEntry = (int)entry["newTargetEntry"]!;

                var expectedTarget = new EventScriptDoorTarget((ushort)RoomIds.GetIndex(newTarget), (byte)newTargetEntry);
                foreach (var offset in offsets)
                {
                    Assert.True(script.TryGetInstructionAtOffset(offset, out var instruction));
                    Assert.Equal(expectedTarget, instruction.DoorTarget);
                }
            }
        }
    }

    [Fact]
    public void Generate_FailsWithoutGameFiles()
    {
        var gameDirectory = Directory.CreateDirectory(Path.Combine(_tempDirectory, "game")).FullName;
        var outputPath = Path.Combine(_tempDirectory, "out", "biorand-re0-1.zip");
        var exitCode = CliProgram.CreateApp().Run(["generate", "--seed", "1", "-i", gameDirectory, "-o", outputPath]);
        Assert.NotEqual(0, exitCode);
        Assert.False(File.Exists(outputPath));
    }

    [Fact]
    public void Generate_FailsWithoutOutput()
    {
        var gameDirectory = Directory.CreateDirectory(Path.Combine(_tempDirectory, "game")).FullName;
        var exitCode = CliProgram.CreateApp().Run(["generate", "--seed", "1", "-i", gameDirectory]);
        Assert.NotEqual(0, exitCode);
    }

    /// <summary>
    /// Two runs of the same seed give the same zip, apart from the generation time in the log header (biorand/re0#147).
    /// </summary>
    private static void AssertSameSeed(string pathA, string pathB)
    {
        static Dictionary<string, string> Read(string path) => SeedZip.ReadMod(File.ReadAllBytes(path)).ToDictionary(
            x => x.Key,
            x => x.Key == Re0Randomizer.LogFileName
                ? System.Text.RegularExpressions.Regex.Replace(System.Text.Encoding.UTF8.GetString(x.Value), "(?m)^Generated: .*$", "Generated: -")
                : Convert.ToBase64String(x.Value));
        var a = Read(pathA);
        var b = Read(pathB);
        Assert.Equal(a.Keys.Order(StringComparer.Ordinal), b.Keys.Order(StringComparer.Ordinal));
        foreach (var key in a.Keys)
            Assert.True(a[key] == b[key], key);
        Assert.Equal(SeedZip.ReadZip(File.ReadAllBytes(pathA))["dinput8.dll"], SeedZip.ReadZip(File.ReadAllBytes(pathB))["dinput8.dll"]);
    }
}
