using System.Buffers.Binary;
using System.Text;
using IntelOrca.Biohazard.BioRand.RE0.Mod;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;
using IntelOrca.Biohazard.Mt.Arc;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

public sealed class ItemBoxListTests
{
    private const int StringSection = 0x130;
    private const int Length = 0x18A; // not a multiple of 16

    private static byte[] MakeGui(uint version = ItemBoxList.Re1hdGuiVersion, uint fonts = 0)
    {
        var data = new byte[Length];
        "GUI\0"u8.CopyTo(data);
        WriteUInt(data, 4, version);
        WriteUInt(data, 8, Length);
        WriteUInt(data, 0x74, fonts);
        for (var i = 0; i < 32; i++)
            WriteUInt(data, 0xA4 + i * 4, StringSection);
        Encoding.ASCII.GetBytes("a_panel\0txt_page\0").CopyTo(data, StringSection);
        for (var i = StringSection + 0x20; i < Length; i++)
            data[i] = (byte)i;
        return data;
    }

    [Fact]
    public void ConvertGui_SetsRe0sVersion_AndAddsTheFontAsFont0()
    {
        var gui = MakeGui();
        var result = ItemBoxList.ConvertGui(gui);

        Assert.Equal(ItemBoxList.Re0GuiVersion, ReadUInt(result, 4));
        Assert.Equal((uint)result.Length, ReadUInt(result, 8));
        Assert.Equal(1u, ReadUInt(result, 0x74));
        var table = (int)ReadUInt(result, 0xA4 + 18 * 4);
        Assert.Equal(0, table % 16);
        Assert.Equal(table + 0x10, result.Length);
        // The entry: id 0 (the font the file's messages use), no font yet, the path.
        Assert.Equal(0u, ReadUInt(result, table));
        Assert.Equal(0u, ReadUInt(result, table + 4));
        var path = StringSection + (int)ReadUInt(result, table + 8);
        var end = Array.IndexOf(result, (byte)0, path);
        Assert.Equal(ItemBoxList.FontPath, Encoding.ASCII.GetString(result, path, end - path));
        // Everything else is the file as it was.
        foreach (var offset in new[] { 4, 8, 0x74, 0xA4 + 18 * 4 })
            WriteUInt(result, offset, ReadUInt(gui, offset));
        Assert.Equal(gui, result.AsSpan(0, Length).ToArray());
    }

    [Fact]
    public void ConvertGui_RejectsOtherFiles()
    {
        Assert.Throws<InvalidDataException>(() => ItemBoxList.ConvertGui(MakeGui(version: ItemBoxList.Re0GuiVersion)));
        Assert.Throws<InvalidDataException>(() => ItemBoxList.ConvertGui(MakeGui(fonts: 1)));
        Assert.Throws<InvalidDataException>(() => ItemBoxList.ConvertGui(new byte[0x40]));
        var badStrings = MakeGui();
        WriteUInt(badStrings, 0xA4 + 24 * 4, 0x40); // inside the header
        Assert.Throws<InvalidDataException>(() => ItemBoxList.ConvertGui(badStrings));
        var gui = MakeGui();
        gui[0] = (byte)'X';
        Assert.Throws<InvalidDataException>(() => ItemBoxList.ConvertGui(gui));
    }

    [Fact]
    public void GuiPath_IsTheFileTheLoaderLooksFor()
    {
        // The loader turns the list on when the mod has this file, and loads it by this path.
        var dir = new DirectoryInfo(AppContext.BaseDirectory);
        while (dir != null && !File.Exists(Path.Combine(dir.FullName, "biorand-re0.slnx")))
            dir = dir.Parent;
        Assert.NotNull(dir);
        var src = Path.Combine(dir.FullName, "src", "loader", "src");
        var escaped = ItemBoxList.GuiPath.Replace(@"\", @"\\");
        Assert.Contains($"L\"nativePC\\\\{escaped}.gui\"", File.ReadAllText(Path.Combine(src, "itembox.cpp")));
        Assert.Contains($"\"{escaped}\"", File.ReadAllText(Path.Combine(src, "itemboxscreen.cpp")));
        Assert.Contains($"kGuiHash = 0x{ItemBoxList.GuiHash:X8};", File.ReadAllText(Path.Combine(src, "itemboxscreen.cpp")));
    }

    [Re1hdFact]
    public void BuildFiles_FromRe1hd_TheGuiAndItsTextures()
    {
        var path = ModBuilder.GetNativePath(Re1hdGameData.RequiredDirectory, Path.Combine("arc", ItemBoxList.Re1hdArc));
        var arc = new ArcFile(File.ReadAllBytes(path));
        var files = ItemBoxList.BuildFiles(arc);

        Assert.Equal(
            [ItemBoxList.GuiPath + ".gui", .. ItemBoxList.TexturePaths.Select(x => x + ".tex")],
            files.Select(x => x.Path));
        var gui = files[0].Data;
        Assert.Equal(ItemBoxList.Re0GuiVersion, ReadUInt(gui, 4));
        Assert.Equal(1u, ReadUInt(gui, 0x74));
        Assert.Equal(ItemBoxList.GuiHash, ReadUInt(gui, ItemBoxList.HashOffset));
        foreach (var (texture, data) in ItemBoxList.TexturePaths.Zip(files.Skip(1).Select(x => x.Data)))
            Assert.Equal(arc.GetFileData(arc.IndexOf(texture, ItemBoxList.TextureType)).ToArray(), data);
    }

    [Re1hdFact]
    public void AddItemBox_WithRe1hd_AddsTheListInBothModes()
    {
        foreach (var mode in new[] { ItemBoxMode.Typewriter, ItemBoxMode.Box })
        {
            var mod = new ModBuilder(GameData.RequiredDirectory);
            Re0Randomizer.AddItemBox(mod, new ItemBoxOptions { Mode = mode }, GameData.RequiredDirectory, Re1hdGameData.RequiredDirectory);
            var zip = mod.BuildModZip();
            using var archive = new System.IO.Compression.ZipArchive(new MemoryStream(zip));
            Assert.Contains(archive.Entries, x => x.FullName == "nativePC/id/e_rom/common/gui/sub/other_box.gui");
        }
    }

    private static uint ReadUInt(byte[] data, int offset) => BinaryPrimitives.ReadUInt32LittleEndian(data.AsSpan(offset));
    private static void WriteUInt(byte[] data, int offset, uint value) => BinaryPrimitives.WriteUInt32LittleEndian(data.AsSpan(offset), value);
}
