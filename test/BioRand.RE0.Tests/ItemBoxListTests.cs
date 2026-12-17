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

    private static byte[] MakeGui(uint version = ItemBoxList.Re1hdGuiVersion, uint fonts = 0, uint hash = ItemBoxList.GuiHash)
    {
        var data = new byte[Length];
        "GUI\0"u8.CopyTo(data);
        WriteUInt(data, 4, version);
        WriteUInt(data, 8, Length);
        WriteUInt(data, ItemBoxList.HashOffset, hash);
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
        Assert.Throws<InvalidDataException>(() => ItemBoxList.ConvertGui(MakeGui(hash: 0x12345678)));
        Assert.Throws<InvalidDataException>(() => ItemBoxList.ConvertGui(new byte[0x40]));
        var badStrings = MakeGui();
        WriteUInt(badStrings, 0xA4 + 24 * 4, 0x40); // inside the header
        Assert.Throws<InvalidDataException>(() => ItemBoxList.ConvertGui(badStrings));
        WriteUInt(badStrings, 0xA4 + 24 * 4, Length + 1); // past the end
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
        var src = Path.Combine(dir.FullName, "src", "loader", "src", "enhanced");
        var escaped = ItemBoxList.GuiPath.Replace(@"\", @"\\");
        Assert.Contains($"L\"nativePC\\\\{escaped}.gui\"", File.ReadAllText(Path.Combine(src, "itembox.cpp")));
        Assert.Contains($"\"{escaped}\"", File.ReadAllText(Path.Combine(src, "itemboxscreen.cpp")));
        Assert.Contains($"kGuiHash = 0x{ItemBoxList.GuiHash:X8};", File.ReadAllText(Path.Combine(src, "itemboxscreen.cpp")));
    }

    [Fact]
    public void BuildFiles_WithoutMapArc_IsAUserError()
    {
        var dir = Directory.CreateTempSubdirectory("biorand-re0-re1hd-");
        try
        {
            var ex = Assert.Throws<RandomizerUserException>(() => ItemBoxList.BuildFiles(dir.FullName));
            Assert.Contains("missing", ex.Message);
        }
        finally
        {
            dir.Delete(true);
        }
    }

    [Fact]
    public void BuildFiles_WithoutTheSubScreenArcs_IsAUserErrorNamingThem()
    {
        var dir = Directory.CreateTempSubdirectory("biorand-re0-re1hd-");
        try
        {
            foreach (var missing in ItemBoxList.Re1hdArcs.Skip(1))
            {
                foreach (var arc in ItemBoxList.Re1hdArcs)
                {
                    var path = ModBuilder.GetNativePath(dir.FullName, Path.Combine("arc", arc));
                    Directory.CreateDirectory(Path.GetDirectoryName(path)!);
                    if (arc == missing)
                        File.Delete(path);
                    else
                        File.WriteAllBytes(path, new ArcFile.Builder().ToArcFile().Data.ToArray());
                }
                var ex = Assert.Throws<RandomizerUserException>(() => ItemBoxList.BuildFiles(dir.FullName));
                Assert.Contains(missing.Replace('\\', '/') + ", which is missing", ex.Message);
            }
        }
        finally
        {
            dir.Delete(true);
        }
    }

    [Theory]
    [InlineData(0)]   // not an ARC (InvalidDataException)
    [InlineData(1)]   // an ARC of another version (NotSupportedException)
    [InlineData(2)]   // an ARC without the list's files
    public void BuildFiles_WithBrokenArcs_IsAUserError(int kind)
    {
        var dir = Directory.CreateTempSubdirectory("biorand-re0-re1hd-");
        try
        {
            var data = kind switch
            {
                0 => new byte[64],
                1 => [(byte)'A', (byte)'R', (byte)'C', 0, 8, 0, 0, 0, .. new byte[56]],
                _ => new ArcFile.Builder().ToArcFile().Data.ToArray(),
            };
            foreach (var arc in ItemBoxList.Re1hdArcs)
            {
                var path = ModBuilder.GetNativePath(dir.FullName, Path.Combine("arc", arc));
                Directory.CreateDirectory(Path.GetDirectoryName(path)!);
                File.WriteAllBytes(path, data);
            }
            var ex = Assert.Throws<RandomizerUserException>(() => ItemBoxList.BuildFiles(dir.FullName));
            Assert.Contains("not as expected", ex.Message);
        }
        finally
        {
            dir.Delete(true);
        }
    }

    [GameDataFact]
    public void AddItemBox_AddsTheEmbeddedList_WithOrWithoutBoxes()
    {
        // Every seed has the list (the loader's typewriter box uses it too), unless the list is off.
        foreach (var mode in new[] { ItemBoxMode.None, ItemBoxMode.Box })
        {
            var mod = new ModBuilder(GameData.RequiredDirectory);
            Re0Randomizer.AddItemBox(mod, new ItemBoxOptions { Mode = mode });
            using var archive = new System.IO.Compression.ZipArchive(new MemoryStream(mod.BuildModZip()));
            foreach (var (path, data) in ItemBoxData.GetListFiles())
            {
                var entry = Assert.Single(archive.Entries, x => x.FullName == path);
                using var stream = entry.Open();
                using var ms = new MemoryStream();
                stream.CopyTo(ms);
                Assert.Equal(data, ms.ToArray());
            }
        }
    }

    [GameDataFact]
    public void AddItemBox_NoneWithoutList_AddsNothing()
    {
        var mod = new ModBuilder(GameData.RequiredDirectory);
        Re0Randomizer.AddItemBox(mod, new ItemBoxOptions { Mode = ItemBoxMode.None, List = false });
        using var archive = new System.IO.Compression.ZipArchive(new MemoryStream(mod.BuildModZip()));
        Assert.DoesNotContain(archive.Entries, x => x.FullName.StartsWith("nativePC/id/", StringComparison.Ordinal));
        Assert.DoesNotContain(archive.Entries, x => x.FullName == ItemBoxData.BoxArcPath);
    }

    [Re1hdFact]
    public void BuildFiles_FromRe1hd_TheGuiAndItsTextures()
    {
        var arcs = ItemBoxList.Re1hdArcs
            .Select(x => new ArcFile(File.ReadAllBytes(ModBuilder.GetNativePath(Re1hdGameData.RequiredDirectory, Path.Combine("arc", x)))))
            .ToArray();
        var files = ItemBoxList.BuildFiles(arcs[0], arcs[1], arcs[2]);

        Assert.Equal(
            [ItemBoxList.GuiPath + ".gui", .. ItemBoxList.TexturePaths.Select(x => x + ".tex")],
            files.Select(x => x.Path));
        var gui = files[0].Data;
        Assert.Equal(ItemBoxList.Re0GuiVersion, ReadUInt(gui, 4));
        Assert.Equal(1u, ReadUInt(gui, 0x74));
        Assert.Equal(ItemBoxList.GuiHash, ReadUInt(gui, ItemBoxList.HashOffset));
        // Texture 1 is the sheet: 1024x512 plain DXT5, at the map texture's path.
        var sheet = files[1].Data;
        Assert.Equal((uint)ItemBoxSheet.Width << 6 | (uint)ItemBoxSheet.Height << 19 | 1, ReadUInt(sheet, 8));
        Assert.Equal(0x18, sheet[13]);
        Assert.Equal(0x14 + ItemBoxSheet.Width * ItemBoxSheet.Height, sheet.Length);
        var dummy = arcs[0].GetFileData(arcs[0].IndexOf(ItemBoxList.TexturePaths[1], ItemBoxList.TextureType)).ToArray();
        Assert.Equal(dummy, files[2].Data);
    }

    private static uint ReadUInt(byte[] data, int offset) => BinaryPrimitives.ReadUInt32LittleEndian(data.AsSpan(offset));
    private static void WriteUInt(byte[] data, int offset, uint value) => BinaryPrimitives.WriteUInt32LittleEndian(data.AsSpan(offset), value);
}
