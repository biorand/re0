using System.Buffers.Binary;
using IntelOrca.Biohazard.BioRand.RE0.ItemBox;
using IntelOrca.Biohazard.Mt.Arc;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>
/// The item box files built from RE1HD (biorand/re0#158), committed in the loader's resources
/// (<see cref="ItemBoxData.ResDirectory"/>), which the loader embeds.
/// </summary>
public sealed class ItemBoxDataTests
{
    private static string ResDirectory => Path.Combine(FindRepositoryRoot(), ItemBoxData.ResDirectory);

    private static byte[] ReadCommitted(string gamePath) => File.ReadAllBytes(Path.Combine(ResDirectory, gamePath));

    [Fact]
    public void Committed_HasEveryFile_AtItsGamePath()
    {
        Assert.Equal(
            [
                "nativePC/arc/game/ia/ia7f/ia7f.arc",
                "nativePC/id/e_rom/common/gui/sub/other_box.gui",
                "nativePC/id/e_rom/common/tex/jpn/sub/map/map_00_ID_HQ.tex",
                "nativePC/id/e_rom/common/tex/common/dummy/dummy_00_ID.tex",
            ],
            ItemBoxData.Paths);
        var committed = Directory.EnumerateFiles(ResDirectory, "*", SearchOption.AllDirectories)
            .Select(x => Path.GetRelativePath(ResDirectory, x).Replace('\\', '/'));
        Assert.Equal(ItemBoxData.Paths.Order(StringComparer.Ordinal), committed.Order(StringComparer.Ordinal));
    }

    [Fact]
    public void Committed_BoxArc_HasTheModelMaterialAndMotion()
    {
        var arc = new ArcFile(ReadCommitted(ItemBoxData.BoxArcPath));
        Assert.True(arc.IndexOf(ItemBoxModel.ModelPath, ItemBoxModel.ModelType) >= 0);
        Assert.True(arc.IndexOf(ItemBoxModel.ModelPath, ItemBoxModel.MaterialType) >= 0);
        Assert.True(arc.IndexOf(ItemBoxModel.MotionPath, ItemBoxModel.MotionType) >= 0);
    }

    [Fact]
    public void Committed_Gui_IsTheConvertedFile()
    {
        var gui = ReadCommitted(ItemBoxData.ListPaths[0]);
        Assert.Equal(ItemBoxList.Re0GuiVersion, BitConverter.ToUInt32(gui, 4));
        Assert.Equal(ItemBoxList.GuiHash, BitConverter.ToUInt32(gui, ItemBoxList.HashOffset));
    }

    /// <summary>
    /// The committed files are what <c>tools/itembox-data</c> makes from the games today: run it again after changing
    /// ItemBoxModel, ItemBoxList or ItemBoxSheet. The box archive is compared by its files (path, type, data), not its
    /// bytes, which depend on the zlib build.
    /// </summary>
    [Re1hdFact]
    public void Committed_MatchesAFreshBuild()
    {
        var built = ItemBoxData.Build(GameData.RequiredDirectory, Re1hdGameData.RequiredDirectory);
        Assert.Equal(ItemBoxData.Paths, built.Select(x => x.GamePath));
        Assert.Equal(Files(new ArcFile(built[0].Data)), Files(new ArcFile(ReadCommitted(ItemBoxData.BoxArcPath))));
        foreach (var (path, data) in built.Skip(1))
            Assert.True(data.AsSpan().SequenceEqual(ReadCommitted(path)), path);
    }

    private static List<(string, uint, string)> Files(ArcFile arc) =>
        Enumerable.Range(0, arc.Count)
            .Select(i => (arc[i].Path, arc[i].TypeHash, Convert.ToHexString(arc.GetFileData(i).Span)))
            .ToList();

    private static System.Numerics.Vector3 ReadVector(byte[] data, int offset) => new(
        BinaryPrimitives.ReadSingleLittleEndian(data.AsSpan(offset)),
        BinaryPrimitives.ReadSingleLittleEndian(data.AsSpan(offset + 4)),
        BinaryPrimitives.ReadSingleLittleEndian(data.AsSpan(offset + 8)));

    private static void AssertNear((float X, float Y, float Z) expected, System.Numerics.Vector3 actual)
    {
        Assert.Equal(expected.X, actual.X, 1f);
        Assert.Equal(expected.Y, actual.Y, 1f);
        Assert.Equal(expected.Z, actual.Z, 1f);
    }

    private static string FindRepositoryRoot()
    {
        for (var dir = new DirectoryInfo(AppContext.BaseDirectory); dir != null; dir = dir.Parent)
        {
            if (File.Exists(Path.Combine(dir.FullName, "biorand-re0.slnx")))
                return dir.FullName;
        }
        throw new DirectoryNotFoundException("Could not locate repository root containing biorand-re0.slnx.");
    }
}
