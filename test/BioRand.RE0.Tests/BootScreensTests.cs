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

    private static string Resolve(string luma, string options = "")
    {
        var (code, output, error) = PowerShellTool.Run("BootScreens.ps1",
            $"$luma = @{{}}; $BootScreenRegions.Keys | ForEach-Object {{ $luma[$_] = 0 }}; '{luma}' -split ';' | ForEach-Object {{ $name, $value = $_ -split '='; $luma[$name] = [double]$value }}; " +
            $"$screen = Resolve-BootScreen $luma; \"$($screen.Name):$($screen.Row):$(Resolve-BootKey $screen {options})\"");
        Assert.True(code == 0, error);
        return output.Trim();
    }
}
