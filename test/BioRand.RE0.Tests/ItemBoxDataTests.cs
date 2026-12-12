using IntelOrca.Biohazard.BioRand.RE0.Mod;
using IntelOrca.Biohazard.Mt.Arc;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>The embedded item box files built from RE1HD (biorand/re0#158).</summary>
public sealed class ItemBoxDataTests
{
    [Fact]
    public void Embedded_HasEveryFile_AtItsModPath()
    {
        Assert.Equal(
            [
                "nativePC/arc/game/ia/ia7f/ia7f.arc",
                "nativePC/id/e_rom/common/gui/sub/other_box.gui",
                "nativePC/id/e_rom/common/tex/jpn/sub/map/map_00_ID_HQ.tex",
                "nativePC/id/e_rom/common/tex/common/dummy/dummy_00_ID.tex",
            ],
            ItemBoxData.Paths);
        var embedded = EmbeddedData.GetPaths().Where(x => x.StartsWith(ItemBoxData.Directory + "/", StringComparison.Ordinal));
        Assert.Equal(ItemBoxData.Paths.Order(StringComparer.Ordinal), embedded.Select(x => x[(ItemBoxData.Directory.Length + 1)..]));
    }

    [Fact]
    public void Embedded_BoxArc_HasTheModelMaterialAndMotion()
    {
        var arc = new ArcFile(ItemBoxData.GetBoxArc());
        Assert.True(arc.IndexOf(ItemBoxModel.ModelPath, ItemBoxModel.ModelType) >= 0);
        Assert.True(arc.IndexOf(ItemBoxModel.ModelPath, ItemBoxModel.MaterialType) >= 0);
        Assert.True(arc.IndexOf(ItemBoxModel.MotionPath, ItemBoxModel.MotionType) >= 0);
    }

    [Fact]
    public void Embedded_Gui_IsTheConvertedFile()
    {
        var gui = ItemBoxData.GetListFiles().First().Data;
        Assert.Equal(ItemBoxList.Re0GuiVersion, BitConverter.ToUInt32(gui, 4));
        Assert.Equal(ItemBoxList.GuiHash, BitConverter.ToUInt32(gui, ItemBoxList.HashOffset));
    }

    /// <summary>
    /// The committed files are what tools/itembox-data/build.cs makes from the games today: run it again
    /// after changing ItemBoxModel or ItemBoxList. The box archive is compared by its files (path, type,
    /// data), not its bytes, which depend on the zlib build.
    /// </summary>
    [Re1hdFact]
    public void Embedded_MatchesAFreshBuild()
    {
        var built = ItemBoxData.Build(GameData.RequiredDirectory, Re1hdGameData.RequiredDirectory);
        Assert.Equal(ItemBoxData.Paths, built.Select(x => x.ModPath));
        Assert.Equal(Files(new ArcFile(built[0].Data)), Files(new ArcFile(ItemBoxData.GetBoxArc())));
        foreach (var ((path, data), (_, embedded)) in built.Skip(1).Zip(ItemBoxData.GetListFiles()))
            Assert.True(data.AsSpan().SequenceEqual(embedded), path);
    }

    private static List<(string, uint, string)> Files(ArcFile arc) =>
        Enumerable.Range(0, arc.Count)
            .Select(i => (arc[i].Path, arc[i].TypeHash, Convert.ToHexString(arc.GetFileData(i).Span)))
            .ToList();
}
