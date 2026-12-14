using IntelOrca.Biohazard.BioRand.RE0.Mod;
using IntelOrca.Biohazard.Mt.Arrange;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>
/// The game install given by <c>RE0_GAME_DIR</c>. Tests that need it use
/// <see cref="GameDataFactAttribute"/> and are skipped when it is not set.
/// </summary>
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

/// <summary>
/// A test that reads the game files from <c>RE0_GAME_DIR</c>, skipped when it is not set.
/// </summary>
public sealed class GameDataFactAttribute : FactAttribute
{
    public GameDataFactAttribute()
    {
        if (GameData.Directory is null)
            Skip = "Set RE0_GAME_DIR to the Resident Evil 0 HD install folder to run this test.";
    }
}

/// <summary>
/// A theory that reads the game files from <c>RE0_GAME_DIR</c>, skipped when it is not set.
/// </summary>
public sealed class GameDataTheoryAttribute : TheoryAttribute
{
    public GameDataTheoryAttribute()
    {
        if (GameData.Directory is null)
            Skip = "Set RE0_GAME_DIR to the Resident Evil 0 HD install folder to run this test.";
    }
}

/// <summary>
/// A test that needs the embedded loader. Skipped when it is missing, unless
/// <c>RE0_REQUIRE_LOADER</c> is set (CI), so a CI build without the loader fails.
/// </summary>
public sealed class LoaderFactAttribute : FactAttribute
{
    public LoaderFactAttribute()
    {
        if (!LoaderDll.IsAvailable && string.IsNullOrEmpty(Environment.GetEnvironmentVariable("RE0_REQUIRE_LOADER")))
            Skip = "The loader is not embedded (src/BioRand.RE0/data/dinput8.dll). Run tools/build-loader.sh or src/loader/build.ps1.";
    }
}
