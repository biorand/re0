using System.IO.Compression;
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
