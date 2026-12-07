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

        var mod = SeedZip.ReadMod(asset.Data);
        using var json = JsonDocument.Parse(mod[Re0Randomizer.MetadataFileName]);
        Assert.Equal(35825, json.RootElement.GetProperty("seed").GetInt32());
        Assert.Contains("seed 35825", System.Text.Encoding.UTF8.GetString(mod[Re0Randomizer.LogFileName]));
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

        using var json = JsonDocument.Parse(SeedZip.ReadModFile(output.Assets[0].Data, Re0Randomizer.MetadataFileName)!);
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
