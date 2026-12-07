using System.Reflection;
using System.Text;

namespace IntelOrca.Biohazard.BioRand.RE0;

/// <summary>
/// Access to files under <c>src/BioRand.RE0/data/</c>, which are embedded
/// into the assembly as resources named <c>data/&lt;path&gt;</c>.
/// </summary>
internal static class EmbeddedData
{
    private static readonly Assembly Assembly = typeof(EmbeddedData).Assembly;

    public static IEnumerable<string> GetPaths()
    {
        return Assembly
            .GetManifestResourceNames()
            .Where(x => x.StartsWith("data/", StringComparison.Ordinal))
            .Select(x => x["data/".Length..])
            .Order(StringComparer.Ordinal);
    }

    public static bool Exists(string path) => Assembly.GetManifestResourceInfo($"data/{path}") != null;

    public static byte[] GetBytes(string path)
    {
        using var stream = Assembly.GetManifestResourceStream($"data/{path}")
            ?? throw new FileNotFoundException($"Embedded data file not found: {path}", path);
        using var ms = new MemoryStream();
        stream.CopyTo(ms);
        return ms.ToArray();
    }

    public static string GetText(string path) => Encoding.UTF8.GetString(GetBytes(path));
}
