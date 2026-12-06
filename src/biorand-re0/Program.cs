using IntelOrca.Biohazard.BioRand.RE0.Cli.Commands;
using Spectre.Console.Cli;

namespace IntelOrca.Biohazard.BioRand.RE0.Cli;

public static class Program
{
    public static int Main(string[] args) => CreateApp().Run(args);

    public static CommandApp CreateApp()
    {
        var app = new CommandApp();
        app.Configure(config =>
        {
            config.Settings.ApplicationName = "biorand-re0";
            config.Settings.ApplicationVersion = new Re0Randomizer().BuildVersion;
            config.AddCommand<AgentCommand>("agent")
                .WithDescription("Runs a remote generator agent for generating randos")
                .WithExample("agent", "localhost:8080", "-k", "<api key>", "-i", "<game dir>");
            config.AddCommand<GenerateCommand>("generate")
                .WithDescription("Generates a new rando")
                .WithExample("generate", "--seed", "35825", "--config", "config.json", "-i", "<game dir>", "-o", "biorand-re0-35825.zip");
        });
        return app;
    }
}
