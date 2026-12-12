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

    [PowerShellFact]
    public void SeedStart_ComesFromModIniElseFromStartIni()
    {
        // mod.ini (biorand/re0#147) wins; start.ini is read only in a seed without mod.ini, as the loader does.
        Assert.Equal("sh1a:0", RunScript("Resolve-SeedStart -ModIni \"# BioRand`nname=x`nstart=sh1a:0`npartner=0`n\" -StartIni 'start=tr05:0'"));
        Assert.Equal("", RunScript("Resolve-SeedStart -ModIni \"name=x`nitem_box=1`n\" -StartIni 'start=tr05:0'"));
        Assert.Equal("pl0a:2", RunScript("Resolve-SeedStart -ModIni $null -StartIni \"start=pl0a:2`r`n\""));
        Assert.Equal("", RunScript("Resolve-SeedStart -ModIni $null -StartIni $null"));
    }

    [PowerShellFact]
    public void SeedStartWarpPattern_MatchesOnlyTheLastWarpOfTheStart()
    {
        Assert.Equal("sh1a", RunScript("if ('start: warping to sh1a:0' -match $SeedStartWarpPattern) { $Matches[1] }"));
        Assert.Equal("ch01", RunScript("if ('start: new game, solo, warping to ch01:3' -match $SeedStartWarpPattern) { $Matches[1] }"));
        Assert.Equal("", RunScript("if ('start: new game, warping to pl0f:0 to bring Billy into the party' -match $SeedStartWarpPattern) { $Matches[1] }"));
        Assert.Equal("", RunScript("if ('start: warp to sh1a:0 failed; trying again' -match $SeedStartWarpPattern) { $Matches[1] }"));
    }

    private static string[] Strings(JsonElement json, string name) =>
        [.. json.GetProperty(name).EnumerateArray().Select(x => x.GetString()!)];

    private static (int Code, JsonElement Json, string Error) Resolve(string arguments)
    {
        var (code, output, error) = Run($"Resolve-VerifySeedRooms {arguments} | ConvertTo-Json -Compress");
        JsonElement json = default;
        if (code == 0)
            json = JsonDocument.Parse(output).RootElement.Clone();
        return (code, json, error);
    }

    private static string RunScript(string command)
    {
        var (code, output, error) = Run(command);
        Assert.True(code == 0, error);
        return output.Trim();
    }

    private static (int Code, string Output, string Error) Run(string command)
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
        info.ArgumentList.Add($"$ErrorActionPreference = 'Stop'; . '{script}'; {command}");
        using var process = Process.Start(info)!;
        var error = process.StandardError.ReadToEndAsync();
        string output = process.StandardOutput.ReadToEnd();
        process.WaitForExit();
        return (process.ExitCode, output, error.Result);
    }
}
