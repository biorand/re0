using System.Text;
using System.Text.RegularExpressions;
using IntelOrca.Biohazard.BioRand.RE0.Doors;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>
/// The mod layout of biorand/re0#147: mod.ini, config.json and the log header.
/// </summary>
public sealed class ModIniTests
{
    [Fact]
    public void ModIni_HasNameDescriptionAndOnlyTheSettingsInUse()
    {
        var plain = Encoding.ASCII.GetString(Re0Randomizer.CreateModIni(27003, "abc1234", null));
        Assert.Equal(
            "# BioRand: what the loader needs to know about this mod (see the Loader wiki page)\n" +
            "name=BioRand RE0 seed 27003\n" +
            "description=Resident Evil 0 randomizer seed 27003, BioRand abc1234\n",
            plain);

        var all = Encoding.ASCII.GetString(Re0Randomizer.CreateModIni(5, "abc1234",
            new DoorStart("sh03", 0, PartnerJoin: ("pl21", 1))));
        // No item_box: the item box is the loader's own feature.
        Assert.EndsWith("\nstart=sh03:0\npartner=0\npartner_join=pl21:1\n", all);
    }

    [Fact]
    public void LogHeader_HasVersionTimeSeedAndChangedOptions()
    {
        var randomizer = new Re0Randomizer();
        var input = new RandomizerInput
        {
            Seed = 89409,
            ProfileName = "Box test",
            // A profile saved when the generator had item box options: those keys are no options now, so not listed.
            Configuration = RandomizerConfiguration.FromJson("""{"itembox/mode": "Box", "itembox/list": false, "enemies/rooms": 0}"""),
        };
        var configuration = randomizer.DefaultConfiguration + input.Configuration;
        var header = randomizer.CreateLogHeader(input, configuration, new DateTimeOffset(2026, 12, 12, 13, 45, 1, TimeSpan.FromHours(2)));
        var lines = header.Split('\n');
        Assert.Equal("BioRand: A Resident Evil 0 HD Randomizer", lines[0]);
        Assert.Matches(new Regex("^Version: (unknown|[0-9a-f]{7})$"), lines[1]);
        Assert.Equal("Generated: 2026-12-12 11:45:01 UTC", lines[2]);
        Assert.Equal("Seed: 89409", lines[3]);
        Assert.Equal("Profile: Box test", lines[4]);
        Assert.Equal("Configuration (changed from the defaults):", lines[5]);
        Assert.Equal("  enemies/rooms: 0", lines[6]);
        Assert.StartsWith("=====", lines[7]);
        Assert.DoesNotContain("itembox", header);

        var defaults = randomizer.CreateLogHeader(new RandomizerInput { Seed = 1 }, randomizer.DefaultConfiguration, DateTimeOffset.UnixEpoch);
        Assert.Contains("\nConfiguration: defaults\n", defaults);
        Assert.DoesNotContain("Profile:", defaults);
    }

    [Fact]
    public void BuildVersion_IsTheShortGitSha()
    {
        // Stamped from the git commit at build time (InformationalVersion "+<sha>"), locally and in CI. A build
        // from a source export without .git has no commit; the log header then says "unknown".
        var version = new Re0Randomizer().BuildVersion;
        if (!File.Exists(Path.Combine(FindRepositoryRoot(), ".git")) && !Directory.Exists(Path.Combine(FindRepositoryRoot(), ".git")))
            return;
        Assert.Matches(new Regex("^[0-9a-f]{7}$"), version);
    }

    private static string FindRepositoryRoot()
    {
        var dir = new DirectoryInfo(AppContext.BaseDirectory);
        while (dir != null && !File.Exists(Path.Combine(dir.FullName, "biorand-re0.slnx")))
            dir = dir.Parent;
        return dir?.FullName ?? AppContext.BaseDirectory;
    }
}
