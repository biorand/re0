using System.IO.Compression;
using IntelOrca.Biohazard.BioRand.RE0.Mod;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>
/// Reads a seed zip: <c>dinput8.dll</c> and the mod <c>mods/biorand.zip</c>.
/// </summary>
internal static class SeedZip
{
    /// <summary>
    /// Every entry of a zip by its full name.
    /// </summary>
    public static Dictionary<string, byte[]> ReadZip(byte[] zip)
    {
        using var archive = new ZipArchive(new MemoryStream(zip), ZipArchiveMode.Read);
        return archive.Entries.ToDictionary(x => x.FullName, x =>
        {
            using var stream = x.Open();
            using var ms = new MemoryStream();
            stream.CopyTo(ms);
            return ms.ToArray();
        });
    }

    /// <summary>
    /// The files of the mod (<c>mods/biorand.zip</c>) in a seed zip, by path in the mod.
    /// </summary>
    public static Dictionary<string, byte[]> ReadMod(byte[] seedZip) => ReadZip(ReadZip(seedZip)[ModBuilder.ModZipPath]);

    /// <summary>
    /// One file of the mod in a seed zip, or null.
    /// </summary>
    public static byte[]? ReadModFile(byte[] seedZip, string path) => ReadMod(seedZip).GetValueOrDefault(path);
}
