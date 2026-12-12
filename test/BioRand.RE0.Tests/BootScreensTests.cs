namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

public class BootScreensTests
{
    private const string Backdrop = "Mean=13;LoadOk=210;ControlLabel=207;ControlOriginal=238;LoadGameHeader=94;LoadGameGap=53";
    private const string LoadDialog = "Mean=6;LoadFrameTop=171;LoadFrameBottom=161;ControlLabel=169;ControlOriginal=225";
    private const string Setup = "Mean=28;SetupLine1=122;SetupLine2=122;Copyright=172;BelowCopyright=162;StartGame=198;Quit=233;LoadGameBack=109;LoadGameGap=193;MenuNew=165;MenuOptions=238;MenuExtras=145";
    private const string Title = "Mean=20;LoadOk=238;Copyright=174;ControlLabel=207;ControlOriginal=238;LoadGameHeader=138;LoadGameGap=78";

    [PowerShellTheory]
    [InlineData("Mean=7;NoticeFrame=171;NoticeOk=219;StartGame=198;ControlLabel=196", "notice:-1:Enter")]
    [InlineData(LoadDialog + ";LoadOk=24", "loading:-1:")]
    [InlineData(LoadDialog + ";LoadOk=219", "load-ok:-1:Enter")]
    // The "Load successful" logo as measured live: 224 (a gate of 220 or more would miss it).
    [InlineData(LoadDialog + ";LoadOk=224", "load-ok:-1:Enter")]
    [InlineData(Title + ";StartGame=227;Quit=101", "title:0:Enter")]
    [InlineData(Title + ";StartGame=71;Quit=101", "title:-1:")]
    [InlineData(Title + ";StartGame=101;Quit=227", "title:1:Up")]
    [InlineData(Backdrop + ";StartGame=43;Quit=43;MenuLoad=199;MenuEasy=11", "main-menu:0:Down")]
    [InlineData(Backdrop + ";StartGame=199;Quit=43;MenuNew=199;MenuEasy=11", "main-menu:1:Enter")]
    [InlineData(Backdrop + ";MenuExtras=199", "main-menu:3:Up")]
    [InlineData(Backdrop + ";StartGame=199;MenuNormal=199", "difficulty:1:Enter")]
    [InlineData(Backdrop + ";MenuHard=199", "difficulty:2:Up")]
    [InlineData("Mean=35;Copyright=201;BelowCopyright=172;LoadGameHeader=227;LoadGameBack=193;LoadGameGap=7;ControlLabel=246", "load-game:-1:Esc")]
    [InlineData(Setup + ";ControlLabel=90;ControlOriginal=93", "game-setup:0:Enter")]
    public void RecordedScreens_AreRecognisedAndGetTheirKey(string luma, string expected) =>
        Assert.Equal(expected, Resolve(luma));

    [PowerShellTheory]
    [InlineData("Mean=0")]
    [InlineData("Mean=0;MenuHard=211;Copyright=221;Quit=224")]
    [InlineData("Mean=6;MenuNormal=230;MenuOptions=241;MenuHard=251;StartGame=244")]
    [InlineData("Mean=214;NoticeFrame=216;NoticeOk=220;LoadFrameTop=217;LoadFrameBottom=214;LoadOk=239;SetupLine1=215;SetupLine2=216;MenuNormal=214;MenuNew=214")]
    [InlineData("Mean=31;Copyright=80;BelowCopyright=152;LoadGameHeader=233;LoadGameBack=67;LoadGameGap=94;ControlOriginal=116;LoadOk=54")]
    public void BlackCaptionOpeningFlashAndRoom_GetNoKey(string luma) =>
        Assert.Equal("unknown:-1:", Resolve(luma));

    [PowerShellTheory]
    [InlineData("ControlLabel=90;ControlOriginal=93", "game-setup:0:Down")]
    [InlineData("ControlLabel=255;ControlOriginal=93", "game-setup:1:Right")]
    [InlineData("ControlLabel=255;ControlOriginal=255", "game-setup:2:Enter")]
    public void TankControls_AreChosenBeforeGameSetupIsConfirmed(string control, string expected) =>
        Assert.Equal(expected, Resolve(Setup + ";" + control, "-TankControls"));

    [PowerShellFact]
    public void GameSetupWithAnUnknownRow_GetsNoKey()
    {
        // Two reads that disagree on the row (the highlight pulses) give Row -1: no key, with or without tank controls.
        foreach (var options in new[] { "", "-TankControls" })
        {
            var (code, output, error) = PowerShellTool.Run("BootScreens.ps1", $"$k = Resolve-BootKey (New-BootScreen 'game-setup' -1) {options}; \"[$k]\"");
            Assert.True(code == 0, error);
            Assert.Equal("[]", output.Trim());
        }
    }

    [PowerShellFact]
    public void BootErrorsWithoutAStep_AreNamedAfterTheStep()
    {
        Assert.Equal("boot: opening: The game window does not stay in the foreground", Run("Format-BootError 'opening' 'The game window does not stay in the foreground'"));
        Assert.Equal("boot: title: the title screen lasted longer than 30 s (a.png)", Run("Format-BootError 'opening' 'boot: title: the title screen lasted longer than 30 s (a.png)'"));
    }

    // The menu loop with a fake clock (each screen read takes 0.3 s) and scripted screens. Output: the events.
    private const string LoopHarness = """
        $global:t = 0.0; $global:reads = 0; $global:events = [Collections.Generic.List[string]]::new()
        function Screen($name, $row = -1) { New-BootScreen $name $row }
        $io = @{
            Now = { $global:t }
            ReadScreen = { $global:t += 0.3; $global:reads++; & $global:script $global:reads }
            PeekScreen = { Screen 'main-menu' 1 }
            LoadGameOpens = { & $global:opens $global:reads }
            SetStep = { param($n) }
            Shot = { param($n) }
            Note = { param($x) $global:events.Add("note $x") }
            Fail = { param($r) $global:events.Add("fail $r"); throw 'stop' }
            Send = { param($k) $global:events.Add("send $k") }
            SkipIntro = { $global:events.Add('skip intro'); $global:t += 0.6 }
            Press = { param($k, $s) $global:events.Add("press $k") }
        }
        try { Invoke-BootMenuLoop $io } catch { if ("$_" -ne 'stop') { throw } }
        $global:events -join "`n"
        """;

    private static string Loop(string screens, string opens = "0") =>
        Run($"$global:script = {{ param($n) {screens} }}; $global:opens = {{ param($n) {opens} }}; {LoopHarness}");

    [PowerShellFact]
    public void MenuLoop_PressesEnterOnceOnAnUnknownScreenAfter10sAndFailsAfter30s()
    {
        // The title is seen once (Enter), then the screen stays unknown.
        var events = Loop("if ($n -eq 1) { Screen 'title' 0 } else { Screen 'unknown' }").Split('\n');

        Assert.Equal(1, events.Count(e => e == "send Enter"));
        Assert.Equal("fail the unknown screen lasted longer than 30 s", events[^1]);
        Assert.True(events.ToList().IndexOf("send Enter") < events.Length - 1);
    }

    [PowerShellFact]
    public void MenuLoop_SkipsTheIntroWithEscAndFailsWithoutATitleAfter60s()
    {
        var events = Loop("Screen 'unknown'").Split('\n');

        Assert.Equal("skip intro", events[0]);
        Assert.DoesNotContain("send Enter", events);
        Assert.Equal("fail no title screen within 60 s", events[^1]);
    }

    [PowerShellFact]
    public void MenuLoop_TreatsAnUnknownReadAfterTheLoadGameScreenOpenedAsLoadGame()
    {
        // The Load Game textures load while the screen read is still the title; the next reads, during the
        // fade-in, are unknown. They must get Esc, not the unknown-screen Enter.
        var events = Loop(
            "switch ($n) { 1 { Screen 'title' 0 } 2 { Screen 'title' } 3 { Screen 'unknown' } 4 { Screen 'unknown' } default { Screen 'game-setup' 2 } }",
            "if ($n -ge 2) { 1 } else { 0 }").Split('\n');

        Assert.Contains("press Esc", events);
        Assert.DoesNotContain("send Enter", events);
        Assert.DoesNotContain(events, e => e.StartsWith("fail"));
    }

    [PowerShellFact]
    public void MenuLoop_StopsWhenTheLoadGameScreenComesBackAfterTwoEscs()
    {
        var events = Loop("if ($n -eq 1) { Screen 'title' 0 } else { Screen 'load-game' }").Split('\n');

        Assert.Equal(2, events.Count(e => e == "press Esc"));
        Assert.Equal("fail the Load Game screen came back after 2 x Esc", events[^1]);
    }

    private static string Run(string command)
    {
        var (code, output, error) = PowerShellTool.Run("BootScreens.ps1", command);
        Assert.True(code == 0, error);
        return output.Trim();
    }

    private static string Resolve(string luma, string options = "")
    {
        var (code, output, error) = PowerShellTool.Run("BootScreens.ps1",
            $"$luma = @{{}}; $BootScreenRegions.Keys | ForEach-Object {{ $luma[$_] = 0 }}; '{luma}' -split ';' | ForEach-Object {{ $name, $value = $_ -split '='; $luma[$name] = [double]$value }}; " +
            $"$screen = Resolve-BootScreen $luma; \"$($screen.Name):$($screen.Row):$(Resolve-BootKey $screen {options})\"");
        Assert.True(code == 0, error);
        return output.Trim();
    }
}
