using System.IO.Compression;
using System.Text.Json;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

public class RandomizerTests
{
    private static Re0RandomizerOptions GameOptions => new() { GameInputPath = GameData.RequiredDirectory };

    [GameDataFact]
    public void Randomize_ProducesValidModZip()
    {
        var randomizer = new Re0Randomizer();
        var output = randomizer.Randomize(new RandomizerInput { Seed = 35825 }, GameOptions);

        var asset = output.Assets[0];
        Assert.Equal("biorand-re0-35825.zip", asset.FileName);

        using var archive = new ZipArchive(new MemoryStream(asset.Data), ZipArchiveMode.Read);
        using var json = JsonDocument.Parse(archive.GetEntry("biorand/biorand-re0.json")!.Open());
        Assert.Equal(35825, json.RootElement.GetProperty("seed").GetInt32());
        using var log = new StreamReader(archive.GetEntry(Re0Randomizer.LogFileName)!.Open());
        Assert.Contains("seed 35825", log.ReadToEnd());
    }

    [GameDataFact]
    public void Randomize_IncludesUserConfiguration()
    {
        var randomizer = new Re0Randomizer();
        var output = randomizer.Randomize(new RandomizerInput
        {
            Seed = 1,
            Configuration = RandomizerConfiguration.FromJson("""{ "test/value": 7 }""")
        }, GameOptions);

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
    public void EmbeddedMap_IsValid()
    {
        var map = new Re0Randomizer().Map;
        Assert.Empty(Mapping.MapValidator.GetErrors(map));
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
