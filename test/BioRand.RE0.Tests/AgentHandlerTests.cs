using IntelOrca.Biohazard.BioRand.RE0.Cli.Commands;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>The beta agent (<c>biorand-re0 agent</c>): only testers get seeds.</summary>
public sealed class AgentHandlerTests
{
    private static AgentCommand.RandomizerAgentHandler MakeHandler() => new(
        new Re0Randomizer(),
        // No game folder: a refused request must fail before the randomizer reads anything.
        new Re0RandomizerOptions { GameInputPath = Path.Combine(Path.GetTempPath(), "biorand-re0-no-game") });

    private static RandomizerInput Input(string mode) => new()
    {
        Seed = 132,
        Configuration = RandomizerConfiguration.FromJson($$"""{"{{ItemBoxOptions.ModeKey}}": "{{mode}}"}"""),
    };

    [Fact]
    public async Task Generate_ForNonTesters_IsRefused()
    {
        var ex = await Assert.ThrowsAsync<RandomizerUserException>(() => MakeHandler().GenerateAsync(new RandomizerAgent.QueueResponseItem(), Input("Box")));
        Assert.Contains("testers", ex.Message);
    }
}
