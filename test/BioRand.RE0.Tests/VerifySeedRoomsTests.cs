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

public sealed class PowerShellTheoryAttribute : TheoryAttribute
{
    public PowerShellTheoryAttribute()
    {
        if (PowerShellFactAttribute.Executable is null)
            Skip = "PowerShell (pwsh) is not on PATH.";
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

    private const string CoopStartLog = """
        [     1.140  1744] debug: warp=bt01:0 (room 133) after 1500 ms in the first room
        [     1.140  1744] debug: warp_list sh1a:0 (key 0x78)
        [     1.140  1744] start: a new game starts in sh1a:0
        [    99.812  1744] room=tr07
        [   100.812  1744] start: new game, warping to pl0f:0 to bring Billy into the party
        [   100.812  1744] debug: warp to pl0f:0
        [   102.094  1744] room=pl0f
        [   140.000  1744] start: warping to sh1a:0
        [   140.000  1744] debug: warp to sh1a:0
        [   141.000  1744] room=sh1a
        [   142.500  1744] debug: warp to bt01:0
        [   143.500  1744] room=bt01
        """;

    [PowerShellFact]
    public void RequestedWarp_IsMatchedAfterTheStartWarpLanded()
    {
        Assert.Equal("8 9 sh1a", Landing(CoopStartLog, "Find-SeedStartLanding $log 'sh1a:0'"));
        Assert.Equal("10 11 bt01", Landing(CoopStartLog, "Find-WarpLanding $log 'bt01' 9"));
        Assert.Equal("sh1a:0", RunWithLog(CoopStartLog, "Find-LoggedSeedStart $log"));
    }

    [PowerShellFact]
    public void RequestedWarp_IsNotTheStartSequencesOwnWarp()
    {
        string joining = string.Join('\n', CoopStartLog.Split('\n').Take(7));
        Assert.Equal("-1 -1", Landing(joining, "Find-SeedStartLanding $log 'sh1a:0'"));
        Assert.Equal("-1 -1", Landing(joining, "Find-WarpLanding $log 'bt01' 0"));

        string started = string.Join('\n', CoopStartLog.Split('\n').Take(10));
        Assert.Equal("-1 -1", Landing(started, "Find-WarpLanding $log 'sh1a' 9"));

        string warping = string.Join('\n', CoopStartLog.Split('\n').Take(11));
        Assert.Equal("10 -1", Landing(warping, "Find-WarpLanding $log 'bt01' 9"));
    }

    [PowerShellFact]
    public void RequestedWarp_WithoutASeedStartOrIntoARoomVariant()
    {
        const string log = "room=tr07\ndebug: warp to pl01:2 (variant pl21)\nroom=pl21";
        Assert.Equal("1 2 pl21", Landing(log, "Find-WarpLanding $log 'pl01' 0"));
        Assert.Equal("", RunWithLog(log, "Find-LoggedSeedStart $log"));
    }

    [PowerShellFact]
    public void SeedStartLanding_MatchesOnlyTheLastWarpOfTheStart()
    {
        Assert.Equal("1 2 ch01", Landing("start: new game, solo, warping to ch01:3\ndebug: warp to ch01:3\nroom=ch01", "Find-SeedStartLanding $log 'ch01:3'"));
        Assert.Equal("-1 -1", Landing("start: new game, warping to pl0f:0 to bring Billy into the party\ndebug: warp to pl0f:0\nroom=pl0f", "Find-SeedStartLanding $log 'pl0f:0'"));
        Assert.Equal("-1 -1", Landing("start: warp to sh1a:0 failed; trying again\nroom=sh1a", "Find-SeedStartLanding $log 'sh1a:0'"));
    }

    [PowerShellTheory]
    [InlineData("", "")]
    [InlineData("'stuck'", "")]
    [InlineData("'stuck','stuck'", "stuck")]
    [InlineData("'','stuck','stuck'", "stuck")]
    [InlineData("'stuck','','stuck'", "")]
    [InlineData("'stuck','crash'", "")]
    [InlineData("'stuck','stuck',''", "")]
    [InlineData("'',''", "")]
    public void RepeatedFailure_IsTheSameFailureInTheLastTwoLaunches(string launches, string expected)
    {
        Assert.Equal(expected, RunScript($"Find-RepeatedFailure @({launches})"));
    }

    [PowerShellTheory]
    [InlineData("the game exited after the warp", "tr05", "the game exited after the warp [tr05]")]
    [InlineData("F9 did not warp", "tr07", "F9 did not warp [tr07]")]
    [InlineData("first warp of a launch failed", "ch01", "first warp of a launch failed [ch01]")]
    [InlineData("boot step 'title' failed", "tr05", "boot step 'title' failed")]
    [InlineData("", "tr05", "")]
    public void LaunchSignature_NamesTheRoomOfARoomFailureNotOfABootFailure(string failure, string room, string expected)
    {
        Assert.Equal(expected, RunScript($"Resolve-LaunchSignature '{failure.Replace("'", "''")}' '{room}'"));
    }

    [PowerShellTheory]
    // The same failure in two different rooms is not a loop; in the same room twice it is.
    [InlineData("'the game exited after the warp [tr05]','the game exited after the warp [tr07]'", "")]
    [InlineData("'F9 did not warp [tr05]','F9 did not warp [tr07]'", "")]
    [InlineData("'the game exited after the warp [tr05]','the game exited after the warp [tr05]'", "the game exited after the warp [tr05]")]
    [InlineData("\"boot step 'title' failed\",\"boot step 'title' failed\"", "boot step 'title' failed")]
    public void RepeatedFailure_NeedsTheSameRoomForARoomFailure(string launches, string expected)
    {
        Assert.Equal(expected, RunScript($"Find-RepeatedFailure @({launches})"));
    }

    [PowerShellFact]
    public void LaunchFailure_IsNamedByTheBootStepNotByItsDetails()
    {
        Assert.Equal("boot step 'load-ok' failed", RunScript("Resolve-LaunchFailure 'boot: load-ok: the load-ok screen lasted longer than 30 s (a.png)'"));
        Assert.Equal("boot step 'start-warp' failed", RunScript("Resolve-LaunchFailure 'boot: start-warp: not logged within 90 s'"));
        Assert.Equal("first warp of a launch failed", RunScript("Resolve-LaunchFailure ''"));
    }

    private static string RunWithLog(string log, string command) =>
        RunScript($"$log = @'\n{log}\n'@ -split \"`r?`n\"; {command}");

    private static string Landing(string log, string command) =>
        RunWithLog(log, $"$found = {command}; \"$($found.Warped) $($found.Landed) $($found.Room)\"");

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

    private static (int Code, string Output, string Error) Run(string command) => PowerShellTool.Run("VerifySeedRooms.ps1", command);
}

public static class PowerShellTool
{
    public static (int Code, string Output, string Error) Run(string tool, string command)
    {
        string script = Path.Combine(Path.GetDirectoryName(Path.GetDirectoryName(DoorSweepTests.RoomsDirectory()))!, "tools", tool);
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
