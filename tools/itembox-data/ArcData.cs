using IntelOrca.Biohazard.Mt.Arc;

namespace IntelOrca.Biohazard.BioRand.RE0.ItemBox;

/// <summary>Reading the files the item box takes from the games' archives.</summary>
internal static class ArcData
{
    /// <summary>
    /// The data of <paramref name="path"/> (of <paramref name="type"/>) in <paramref name="arc"/>. Throws
    /// <see cref="InvalidDataException"/>, naming the file, if the archive has none: the callers turn that
    /// into a user error about the game file the archive came from.
    /// </summary>
    public static byte[] GetData(ArcFile arc, string path, uint type)
    {
        var index = arc.IndexOf(path, type);
        if (index == -1)
            throw new InvalidDataException($"The archive has no {path} (0x{type:X8}).");
        return arc.GetFileData(index).ToArray();
    }
}
