using IntelOrca.Biohazard.BioRand.RE0.Cli.Commands;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>
/// The beta agent (<c>biorand-re0 agent</c>) never makes a Box seed: those carry files built from
/// Resident Evil HD Remaster's (biorand/re0#132).
/// </summary>
public sealed class AgentHandlerTests
{
    private static AgentCommand.RandomizerAgentHandler MakeHandler() => new(
        new Re0Randomizer { OfferBox = false },
        // No game folder: a refused request must fail before the randomizer reads anything.
        new Re0RandomizerOptions { GameInputPath = Path.Combine(Path.GetTempPath(), "biorand-re0-no-game"), Re1hdGamePath = null });

    private static RandomizerAgent.QueueResponseItem Tester() => new() { UserTags = [Re0Randomizer.TesterTag] };

    private static RandomizerInput Input(string mode) => new()
    {
        Seed = 132,
        Configuration = RandomizerConfiguration.FromJson($$"""{"{{ItemBoxOptions.ModeKey}}": "{{mode}}"}"""),
    };

    [Fact]
    public async Task Generate_Box_IsRefused()
    {
        var ex = await Assert.ThrowsAsync<RandomizerUserException>(() => MakeHandler().GenerateAsync(Tester(), Input("Box")));
        Assert.Contains("Box item box", ex.Message);
        Assert.Contains("Typewriter", ex.Message);
    }

    [Fact]
    public async Task Generate_ForNonTesters_IsRefusedFirst()
    {
        var ex = await Assert.ThrowsAsync<RandomizerUserException>(() => MakeHandler().GenerateAsync(new RandomizerAgent.QueueResponseItem(), Input("Box")));
        Assert.Contains("testers", ex.Message);
    }
}
