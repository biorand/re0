using System.Diagnostics;
using System.Text.Json;
using IntelOrca.Biohazard.BioRand.RE0.Tests.Bot;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

public sealed class PowerShellFactAttribute : FactAttribute
{
    public static string? Executable { get; } = Find();

    public PowerShellFactAttribute()
    {
        if (Executable is null)
            Skip = "PowerShell (pwsh) is not on PATH.";
    }

    private static string? Find()
    {
        var names = OperatingSystem.IsWindows() ? new[] { "pwsh.exe", "powershell.exe" } : ["pwsh"];
        var dirs = (Environment.GetEnvironmentVariable("PATH") ?? "").Split(Path.PathSeparator, StringSplitOptions.RemoveEmptyEntries);
        return names.SelectMany(n => dirs.Select(d => Path.Combine(d, n))).FirstOrDefault(File.Exists);
    }
}

public class VerifySeedRoomsTests
{
    [PowerShellFact]
    public void DoorSweepOnly_FallsBackToThePlacementRoomsWhenNoDoorChanged()
    {
        var (code, json, error) = Resolve("-PlacementRooms tr05,tr05 -DoorSweepOnly");
        Assert.True(code == 0, error);
        Assert.Equal(["tr05"], Strings(json, "SweepRooms"));
        Assert.Empty(Strings(json, "Rooms"));
        Assert.True(json.GetProperty("Sweep").GetBoolean());
    }

    [PowerShellFact]
    public void DoorSweepOnly_FallbackFollowsTheRoomsFilter()
    {
        var (code, json, error) = Resolve("-PlacementRooms tr05,tr07,ch01 -Rooms tr07,ch01 -DoorSweepOnly");
        Assert.True(code == 0, error);
        Assert.Equal(["ch01", "tr07"], Strings(json, "SweepRooms"));
        Assert.Empty(Strings(json, "Rooms"));
    }

    [PowerShellFact]
    public void DoorSweep_PrefersExplicitRoomsThenChangedDoors()
    {
        var (code, json, error) = Resolve("-PlacementRooms tr05 -DoorChangeRooms tr07,tr02,tr07 -DoorSweep");
        Assert.True(code == 0, error);
        Assert.Equal(["tr02", "tr07"], Strings(json, "SweepRooms"));
        Assert.Equal(["tr05"], Strings(json, "Rooms"));

        (code, json, error) = Resolve("-PlacementRooms tr05 -DoorChangeRooms tr07 -DoorSweepRooms tr04 -DoorSweepOnly");
        Assert.True(code == 0, error);
        Assert.Equal(["tr04"], Strings(json, "SweepRooms"));
    }

    [PowerShellFact]
    public void ThrowsWhenThereIsNothingToCheck()
    {
        var (code, _, error) = Resolve("-DoorSweepOnly");
        Assert.NotEqual(0, code);
        Assert.Contains("No rooms for the door sweep", error);

        (code, _, error) = Resolve("-PlacementRooms tr05 -Rooms tr07");
        Assert.NotEqual(0, code);
        Assert.Contains("No rooms to check", error);
    }

    private static string[] Strings(JsonElement json, string name) =>
        [.. json.GetProperty(name).EnumerateArray().Select(x => x.GetString()!)];

    private static (int Code, JsonElement Json, string Error) Resolve(string arguments)
    {
        string script = Path.Combine(Path.GetDirectoryName(Path.GetDirectoryName(DoorSweepTests.RoomsDirectory()))!, "tools", "VerifySeedRooms.ps1");
        var info = new ProcessStartInfo(PowerShellFactAttribute.Executable!)
        {
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            UseShellExecute = false,
        };
        info.ArgumentList.Add("-NoProfile");
        info.ArgumentList.Add("-NonInteractive");
        info.ArgumentList.Add("-Command");
        info.ArgumentList.Add($"$ErrorActionPreference = 'Stop'; . '{script}'; Resolve-VerifySeedRooms {arguments} | ConvertTo-Json -Compress");
        using var process = Process.Start(info)!;
        var error = process.StandardError.ReadToEndAsync();
        string output = process.StandardOutput.ReadToEnd();
        process.WaitForExit();
        JsonElement json = default;
        if (process.ExitCode == 0)
            json = JsonDocument.Parse(output).RootElement.Clone();
        return (process.ExitCode, json, error.Result);
    }
}
