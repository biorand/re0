namespace IntelOrca.Biohazard.BioRand.RE0.Rooms;

/// <summary>
/// Compares generated text with a file in the repository. Git may check text files out with CRLF
/// (<c>core.autocrlf</c>), so line endings are not compared.
/// </summary>
internal static class TextCompare
{
    public static bool SameText(string actual, string expected) =>
        string.Equals(actual.ReplaceLineEndings("\n"), expected.ReplaceLineEndings("\n"), StringComparison.Ordinal);
}
