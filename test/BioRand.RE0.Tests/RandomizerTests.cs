using System.IO.Compression;
using System.Text.Json;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

public class RandomizerTests
{
    [Fact]
    public void Randomize_ProducesValidModZip()
    {
        var randomizer = new Re0Randomizer();
        var output = randomizer.Randomize(new RandomizerInput { Seed = 35825 });

        var asset = Assert.Single(output.Assets);
        Assert.Equal("biorand-re0-35825.zip", asset.FileName);

        using var archive = new ZipArchive(new MemoryStream(asset.Data), ZipArchiveMode.Read);
        var entry = Assert.Single(archive.Entries);
        Assert.Equal("biorand/biorand-re0.json", entry.FullName);
        using var json = JsonDocument.Parse(entry.Open());
        Assert.Equal(35825, json.RootElement.GetProperty("seed").GetInt32());
    }

    [Fact]
    public void Randomize_IncludesUserConfiguration()
    {
        var randomizer = new Re0Randomizer();
        var output = randomizer.Randomize(new RandomizerInput
        {
            Seed = 1,
            Configuration = RandomizerConfiguration.FromJson("""{ "test/value": 7 }""")
        });

        using var archive = new ZipArchive(new MemoryStream(output.Assets[0].Data), ZipArchiveMode.Read);
        using var json = JsonDocument.Parse(archive.GetEntry("biorand/biorand-re0.json")!.Open());
        Assert.Equal(7, json.RootElement.GetProperty("config").GetProperty("test/value").GetInt32());
    }

    [Fact]
    public void DefaultConfiguration_IsAvailable()
    {
        var randomizer = new Re0Randomizer();
        Assert.NotNull(randomizer.ConfigurationDefinition);
        Assert.NotNull(randomizer.DefaultConfiguration);
    }

    [Fact]
    public void EmbeddedData_ContainsMap()
    {
        Assert.Contains("map.json", EmbeddedData.GetPaths());
        using var json = JsonDocument.Parse(EmbeddedData.GetText("map.json"));
        Assert.Equal(JsonValueKind.Object, json.RootElement.ValueKind);
    }

    [Fact]
    public void EmbeddedData_UsesForwardSlashes()
    {
        Assert.All(EmbeddedData.GetPaths(), path => Assert.DoesNotContain('\\', path));
    }
}
