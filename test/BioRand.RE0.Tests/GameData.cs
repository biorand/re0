using IntelOrca.Biohazard.BioRand.RE0.Mod;
using IntelOrca.Biohazard.Mt.Arrange;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

internal static class GameData
{
    public static string? Directory
    {
        get
        {
            var path = Environment.GetEnvironmentVariable("RE0_GAME_DIR");
            if (string.IsNullOrEmpty(path))
                return null;
            return File.Exists(ModBuilder.GetNativePath(path, LocTbl.ArcPath)) ? path : null;
        }
    }

    public static string RequiredDirectory => Directory ?? throw new InvalidOperationException("RE0_GAME_DIR is not set.");
}

public sealed class GameDataFactAttribute : FactAttribute
{
    public GameDataFactAttribute()
    {
        if (GameData.Directory is null)
            Skip = "Set RE0_GAME_DIR to the Resident Evil 0 HD install folder to run this test.";
    }
}

public sealed class GameDataTheoryAttribute : TheoryAttribute
{
    public GameDataTheoryAttribute()
    {
        if (GameData.Directory is null)
            Skip = "Set RE0_GAME_DIR to the Resident Evil 0 HD install folder to run this test.";
    }
}

public sealed class LoaderFactAttribute : FactAttribute
{
    public LoaderFactAttribute()
    {
        if (!LoaderDll.IsAvailable && string.IsNullOrEmpty(Environment.GetEnvironmentVariable("RE0_REQUIRE_LOADER")))
            Skip = "The loader is not embedded (src/BioRand.RE0/data/dinput8.dll). Run src/loader/build.ps1 or tools/fetch-loader.sh.";
    }
}
