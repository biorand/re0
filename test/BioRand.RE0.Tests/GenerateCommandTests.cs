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
        using var archive = ZipFile.OpenRead(outputPath);
        Assert.NotNull(archive.GetEntry("biorand/biorand-re0.json"));
        Assert.NotNull(archive.GetEntry("biorand/arc/arrange/loctbl.arc"));
        Assert.NotNull(archive.GetEntry("dinput8.dll"));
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
        Assert.Equal(File.ReadAllBytes(plain), File.ReadAllBytes(withJson));
    }

    [GameDataFact]
    public void Generate_SpoilerJson_WithDoorRandomization_IncludesDoorsAndKeepsZipIdentical()
    {
        var gameDirectory = GameData.RequiredDirectory;
        foreach (var (seed, mode) in new[] { (35825, "coop"), (7, "solo") })
        {
            var configPath = Path.Combine(_tempDirectory, $"config-{mode}.json");
            File.WriteAllText(configPath, $$"""{"doors/randomize": true, "doors/mode": "{{mode}}"}""");
            var plain = Path.Combine(_tempDirectory, $"plain-{mode}", $"biorand-re0-{seed}.zip");
            var withJson = Path.Combine(_tempDirectory, $"json-{mode}", $"biorand-re0-{seed}.zip");

            Assert.Equal(0, CliProgram.CreateApp().Run(["generate", "--seed", seed.ToString(), "--config", configPath, "-i", gameDirectory, "-o", plain]));
            Assert.Equal(0, CliProgram.CreateApp().Run(["generate", "--seed", seed.ToString(), "--config", configPath, "-i", gameDirectory, "-o", withJson, "--spoiler-json"]));

            Assert.False(File.Exists(Path.Combine(_tempDirectory, $"plain-{mode}", $"biorand-re0-{seed}-spoiler.json")));
            var jsonPath = Path.Combine(_tempDirectory, $"json-{mode}", $"biorand-re0-{seed}-spoiler.json");
            Assert.True(File.Exists(jsonPath));
            Assert.Equal(File.ReadAllBytes(plain), File.ReadAllBytes(withJson));

            var json = JsonNode.Parse(File.ReadAllText(jsonPath))!;
            var doors = json["doors"]!.AsArray();
            Assert.NotEmpty(doors);

            using var archive = ZipFile.OpenRead(withJson);
            var scripts = new Dictionary<string, EventScriptFile>(StringComparer.Ordinal);
            foreach (var entry in doors)
            {
                var room = (string)entry!["room"]!;
                if (!scripts.TryGetValue(room, out var script))
                {
                    var arcEntry = archive.GetEntry($"biorand/arc/scene/{room}.arc");
                    Assert.NotNull(arcEntry);
                    using var stream = arcEntry.Open();
                    using var ms = new MemoryStream();
                    stream.CopyTo(ms);
                    scripts[room] = script = EventScriptSceneArc.ReadScript(new ArcFile(ms.ToArray()), room);
                }

                var offsets = entry["offsets"]!.AsArray().Select(x => (int)x!).ToArray();
                Assert.NotEmpty(offsets);
                if ((bool)entry["sealed"]!)
                {
                    // A sealed door keeps its opcode; its trigger shows "It is locked." instead.
                    var oldTarget = new EventScriptDoorTarget((ushort)RoomIds.GetIndex((string)entry["oldTarget"]!), (byte)(int)entry["oldTargetEntry"]!);
                    Assert.True(script.TryGetInstructionAtOffset(offsets.Single(), out var door));
                    Assert.Equal(oldTarget, door.DoorTarget);
                    continue;
                }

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
}
