namespace IntelOrca.Biohazard.BioRand.RE0.Mod;

/// <summary>
/// The <c>dinput8.dll</c> loader (<c>src/loader</c>), embedded from <c>data/dinput8.dll</c>.
/// The DLL is not in git: CI builds it and embeds it, <c>src/loader/build.ps1</c> builds it on
/// Windows, and <c>tools/fetch-loader.sh</c> downloads the latest CI build.
/// </summary>
public static class LoaderDll
{
    public const string EmbeddedPath = "dinput8.dll";

    public static bool IsAvailable => EmbeddedData.Exists(EmbeddedPath);

    public static byte[] GetBytes()
    {
        if (!IsAvailable)
        {
            throw new InvalidOperationException(
                "This build of the randomizer does not contain the loader (dinput8.dll), so it can not make a mod. " +
                "Build it with src/loader/build.ps1 (Windows) or download the CI build with tools/fetch-loader.sh, " +
                "then rebuild.");
        }
        return EmbeddedData.GetBytes(EmbeddedPath);
    }
}
