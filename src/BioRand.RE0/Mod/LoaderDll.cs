namespace IntelOrca.Biohazard.BioRand.RE0.Mod;

/// <summary>
/// Resident Evil 0: Enhanced, the <c>dinput8.dll</c> mod loader (<c>src/loader</c>) that every seed ships with,
/// embedded from <c>data/dinput8.dll</c>.
/// The DLL is not in git: the Dockerfile (and so CI) builds it with MinGW, <c>tools/build-loader.sh</c>
/// runs that build locally, and <c>src/loader/build.ps1</c> builds it with MSVC on Windows.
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
                "Build it with tools/build-loader.sh (Docker) or src/loader/build.ps1 (Windows), " +
                "then rebuild.");
        }
        return EmbeddedData.GetBytes(EmbeddedPath);
    }
}
