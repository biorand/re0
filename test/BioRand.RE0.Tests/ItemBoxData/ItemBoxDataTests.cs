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

    /// <summary>
    /// The committed box is full size, RE1HD's: its bounding box is the footprint the loader's collision entry and the
    /// placements (<c>itembox_places.h</c>, <see cref="ItemBoxReachabilityTests"/>) use, x -70..70, y 0..85,
    /// z -50..41. The half-size box (the generator's) was x -35..35, y 0..42.5, z -25.3..20.3.
    /// </summary>
    [Fact]
    public void Committed_BoxModel_IsFullSize()
    {
        var arc = new ArcFile(ReadCommitted(ItemBoxData.BoxArcPath));
        var model = arc.GetFileData(arc.IndexOf(ItemBoxModel.ModelPath, ItemBoxModel.ModelType)).ToArray();
        // The header's bounding box and sphere.
        AssertNear((-70, 0, -50.6f), ReadVector(model, 0x50));
        AssertNear((70, 84.9f, 40.7f), ReadVector(model, 0x60));
        AssertNear((0, 42.5f, -5), ReadVector(model, 0x40));
        Assert.Equal(93.3f, BinaryPrimitives.ReadSingleLittleEndian(model.AsSpan(0x4C)), 0.1f);
        Assert.Equal(ItemBoxModel.FullLength, ReadVector(model, 0x60).X - ReadVector(model, 0x50).X, 0.01f);
        Assert.Equal(ItemBoxModel.FullDepthExtent, -ReadVector(model, 0x50).Z, 1f);

        // Mesh 0, the base, spans the footprint (the 144-byte records after the meshes: sphere, min, max, ...).
        var meshCount = BinaryPrimitives.ReadUInt16LittleEndian(model.AsSpan(8));
        var records = BinaryPrimitives.ReadInt32LittleEndian(model.AsSpan(0x30)) + meshCount * 48;
        AssertNear((-70, 1.1f, -50.6f), ReadVector(model, records + 32));
        AssertNear((70, 1.1f, 40.7f), ReadVector(model, records + 48));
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
        Assert.Equal(expected.X, actual.X, 0.1f);
        Assert.Equal(expected.Y, actual.Y, 0.1f);
        Assert.Equal(expected.Z, actual.Z, 0.1f);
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
