using System.Buffers.Binary;
using System.Text;
using IntelOrca.Biohazard.BioRand.RE0.ItemBox;
using IntelOrca.Biohazard.Mt.Arc;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

public sealed class ItemBoxModelTests
{
    [Fact]
    public void MaterialNameHash_IsJamCrcOfTheName()
    {
        // na02.mod names its material sm_oldtree; na02.mrl stores 0xD8218DEB.
        Assert.Equal(0xD8218DEBu, ItemBoxModel.GetMaterialNameHash("sm_oldtree"));
        // RE1HD ido012: S001_AlbedoAlpha__3 -> 0x8C968010.
        Assert.Equal(0x8C968010u, ItemBoxModel.GetMaterialNameHash("S001_AlbedoAlpha__3"));
    }

    [Fact]
    public void Paths_UseAnUnusedAnimatedObstacleId()
    {
        Assert.Equal(0x9F, ItemBoxModel.ObstacleSubType);
        Assert.Equal(@"arc\game\ia\ia7f\ia7f.arc", ItemBoxModel.ArcPath);
        Assert.Equal(@"model\ia\ia7f\ia7f", ItemBoxModel.ModelPath);
        Assert.Equal(@"motion\ia\ia7f\ia7f", ItemBoxModel.MotionPath);
    }

    [Fact]
    public void ObstacleSubType_MatchesTheLoadersCollisionEntry()
    {
        // The loader adds the box's collision under its own copy of the subtype; if the two differ, the box
        // has no collision and nothing else fails.
        var dir = new DirectoryInfo(AppContext.BaseDirectory);
        while (dir != null && !File.Exists(Path.Combine(dir.FullName, "biorand-re0.slnx")))
            dir = dir.Parent;
        Assert.NotNull(dir);
        var source = File.ReadAllText(Path.Combine(dir.FullName, "src", "loader", "src", "enhanced", "itembox.cpp"));
        Assert.Contains($"constexpr int kBoxObstacleSubType = 0x{ItemBoxModel.ObstacleSubType:X2};", source);
    }

    private static byte[] MakeMotionList(ushort version, params uint[] offsets)
    {
        var data = new byte[0x10 + offsets.Length * 4 + 0x100];
        "LMT\0"u8.CopyTo(data);
        BinaryPrimitives.WriteUInt16LittleEndian(data.AsSpan(4), version);
        BinaryPrimitives.WriteUInt16LittleEndian(data.AsSpan(6), (ushort)offsets.Length);
        for (var i = 0; i < offsets.Length; i++)
            BinaryPrimitives.WriteUInt32LittleEndian(data.AsSpan(8 + i * 4), offsets[i]);
        for (var i = 8 + offsets.Length * 4; i < data.Length; i++)
            data[i] = (byte)i;
        return data;
    }

    [Fact]
    public void BuildMotion_SwapsTheTwoMotions_AndKeepsTheRest()
    {
        var lmt = MakeMotionList(0x43, 0x10, 0x50);
        var result = ItemBoxModel.BuildMotion(lmt);
        Assert.Equal(lmt.Length, result.Length);
        Assert.Equal(0x50u, BinaryPrimitives.ReadUInt32LittleEndian(result.AsSpan(8)));
        Assert.Equal(0x10u, BinaryPrimitives.ReadUInt32LittleEndian(result.AsSpan(12)));
        Assert.Equal(lmt.AsSpan(0, 8).ToArray(), result.AsSpan(0, 8).ToArray());
        Assert.Equal(lmt.AsSpan(0x10).ToArray(), result.AsSpan(0x10).ToArray());
    }

    [Fact]
    public void BuildMotion_RejectsMotionsOutOfRange()
    {
        Assert.Throws<InvalidDataException>(() => ItemBoxModel.BuildMotion(MakeMotionList(0x43, 0x10, 0x1000)));
        Assert.Throws<InvalidDataException>(() => ItemBoxModel.BuildMotion(MakeMotionList(0x43, 0x4, 0x50)));
    }

    [Fact]
    public void BuildMotion_RejectsOtherFiles()
    {
        Assert.Throws<InvalidDataException>(() => ItemBoxModel.BuildMotion(MakeMotionList(0x42, 0x10, 0x50)));
        Assert.Throws<InvalidDataException>(() => ItemBoxModel.BuildMotion(MakeMotionList(0x43, 0x10, 0x50, 0x90)));
        Assert.Throws<InvalidDataException>(() => ItemBoxModel.BuildMotion(new byte[0x20]));
    }

    [Fact]
    public void BuildMaterial_OneTemplateMaterialPerName_AlignedListsAndBoxTextures()
    {
        var template = MakeMaterialFile(
            [@"model\na\na02\na02_00_NM", @"model\na\na02\na02_00_BM", @"model\textures\BH_boing_fs_BM", @"model\na\na02\na02_00_MM"],
            [0xD8218DEB], listData: Enumerable.Range(0, 0x34).Select(x => (byte)x).ToArray());
        var names = MakeMaterialFile([@"model\ido\ido012\ido012_00_BM"], [0x8C968010, 0x32F0EE00, 0x11FD7F19, 0x19733453], listData: new byte[12]);

        var result = ItemBoxModel.BuildMaterial(template, names, @"model\ido\ido012\ido012");

        Assert.Equal([0x8C968010u, 0x32F0EE00u, 0x11FD7F19u, 0x19733453u], ItemBoxModel.GetMaterialNameHashes(result));
        Assert.Equal(
            [@"model\ido\ido012\ido012_00_NM", @"model\ido\ido012\ido012_00_BM", @"model\textures\BH_boing_fs_BM", @"model\ido\ido012\ido012_00_MM"],
            ItemBoxModel.GetTexturePaths(result));

        var materialOffset = BinaryPrimitives.ReadInt32LittleEndian(result.AsSpan(0x18));
        var templateList = BinaryPrimitives.ReadInt32LittleEndian(template.AsSpan(materialOffset + 0x34));
        var listSize = BinaryPrimitives.ReadInt32LittleEndian(template.AsSpan(materialOffset + 0x08));
        var previous = 0;
        for (var m = 0; m < 4; m++)
        {
            var record = result.AsSpan(materialOffset + m * 0x3C, 0x3C);
            var list = BinaryPrimitives.ReadInt32LittleEndian(record[0x34..]);
            Assert.Equal(0, list % 16);
            Assert.True(list >= materialOffset + 4 * 0x3C && list >= previous + listSize, $"material {m} list at 0x{list:X}");
            previous = list;
            // Same record as the template apart from the name and the list offset.
            var expected = template.AsSpan(materialOffset, 0x3C).ToArray();
            BinaryPrimitives.WriteUInt32LittleEndian(expected.AsSpan(0x04), BinaryPrimitives.ReadUInt32LittleEndian(record[0x04..]));
            BinaryPrimitives.WriteInt32LittleEndian(expected.AsSpan(0x34), list);
            Assert.Equal(expected, record.ToArray());
            Assert.Equal(template.AsSpan(templateList, listSize).ToArray(), result.AsSpan(list, listSize).ToArray());
        }
        // The header apart from the material count is the template's.
        Assert.Equal(4, BinaryPrimitives.ReadInt32LittleEndian(result.AsSpan(0x08)));
        Assert.Equal(template.AsSpan(0x0C, 0x10).ToArray(), result.AsSpan(0x0C, 0x10).ToArray());
    }

    [Fact]
    public void BuildMaterial_RejectsOtherFiles()
    {
        var names = MakeMaterialFile([@"a_00_BM"], [1], new byte[12]);
        Assert.Throws<InvalidDataException>(() => ItemBoxModel.BuildMaterial(new byte[0x40], names, "b"));
    }

    [Fact]
    public void BuildMaterial_RejectsTablesOutOfRange()
    {
        var template = MakeMaterialFile([@"a_00_BM"], [1], new byte[12]);
        var names = MakeMaterialFile([@"b_00_BM"], [2], new byte[12]);
        BinaryPrimitives.WriteInt32LittleEndian(names.AsSpan(8), 1000); // more materials than the file has
        Assert.Throws<InvalidDataException>(() => ItemBoxModel.BuildMaterial(template, names, "b"));

        names = MakeMaterialFile([@"b_00_BM"], [2], new byte[12]);
        BinaryPrimitives.WriteInt32LittleEndian(template.AsSpan(0x0C), 1000); // more textures than the file has
        Assert.Throws<InvalidDataException>(() => ItemBoxModel.BuildMaterial(template, names, "b"));
        Assert.Throws<InvalidDataException>(() => ItemBoxModel.GetTexturePaths(template));
    }

    [Fact]
    public void BuildMaterial_RejectsTexturesRunningIntoTheMaterials()
    {
        // Two textures where the file has one: the second is the material record, still inside the file.
        var template = MakeMaterialFile([@"a_00_BM"], [1], new byte[12]);
        BinaryPrimitives.WriteInt32LittleEndian(template.AsSpan(0x0C), 2);
        var names = MakeMaterialFile([@"b_00_BM"], [2], new byte[12]);
        Assert.Throws<InvalidDataException>(() => ItemBoxModel.BuildMaterial(template, names, "b"));
    }

    [Theory]
    [InlineData(300)]   // about 19 MB: more than a material file needs
    [InlineData(40000)] // 40000 x 64 KiB is past 2^31: the size must not wrap around
    public void BuildMaterial_RejectsAHugeResult(int materials)
    {
        var template = MakeMaterialFile([@"a_00_BM"], [1], new byte[0x10000]);
        var names = MakeMaterialFile([@"b_00_BM"], Enumerable.Range(0, materials).Select(x => (uint)x).ToArray(), new byte[12]);
        Assert.Throws<InvalidDataException>(() => ItemBoxModel.BuildMaterial(template, names, "b"));
    }

    [Fact]
    public void BuildMaterial_RejectsATexturePathTooLongOnceRenamed()
    {
        var template = MakeMaterialFile([@"a_00_BM"], [1], new byte[12]);
        var names = MakeMaterialFile([@"b_00_BM"], [2], new byte[12]);
        // "a_00_BM" renamed: the base, then "_00_BM". The path field is 64 bytes with its terminating 0.
        Assert.Throws<InvalidDataException>(() => ItemBoxModel.BuildMaterial(template, names, new string('b', 62)));
        Assert.Throws<InvalidDataException>(() => ItemBoxModel.BuildMaterial(template, names, new string('b', 58))); // 64 bytes
        var fits = ItemBoxModel.BuildMaterial(template, names, new string('b', 57));                                   // 63 bytes
        Assert.Equal(new string('b', 57) + "_00_BM", ItemBoxModel.GetTexturePaths(fits)[0]);
    }

    [Fact]
    public void GetMaterialNameHashes_RejectsMaterialsOutOfRange()
    {
        var material = MakeMaterialFile([@"a_00_BM"], [1, 2], new byte[12]);
        Assert.Equal([1u, 2u], ItemBoxModel.GetMaterialNameHashes(material));
        BinaryPrimitives.WriteInt32LittleEndian(material.AsSpan(8), 1000);
        Assert.Throws<InvalidDataException>(() => ItemBoxModel.GetMaterialNameHashes(material));
        BinaryPrimitives.WriteInt32LittleEndian(material.AsSpan(8), -1);
        Assert.Throws<InvalidDataException>(() => ItemBoxModel.GetMaterialNameHashes(material));
    }

    [Fact]
    public void DefaultScale_IsFullSize()
    {
        // The box is RE1HD's size (140 x 85 x 91): the loader's collision entry and placements (itembox_places.h) are
        // for it.
        Assert.Equal(1f, ItemBoxModel.DefaultScale);
        Assert.Equal(140f, ItemBoxModel.FullLength);
        Assert.Equal(50f, ItemBoxModel.FullDepthExtent);
    }

    private static readonly string[] BoxTextures = ["_00_NM", "_00_BM", "_00_MM"];

    /// <summary>A stand-in for RE1HD's room archive: the box's model, materials, textures and motions.</summary>
    private static ArcFile MakeRoomArc(bool withMotion = true)
    {
        var builder = new ArcFile.Builder();
        builder.Add(ItemBoxModel.Re1hdModel, ItemBoxModel.ModelType, Enumerable.Range(0, 0x40).Select(x => (byte)x).ToArray());
        builder.Add(ItemBoxModel.Re1hdModel, ItemBoxModel.MaterialType,
            MakeMaterialFile([ItemBoxModel.Re1hdModel + "_00_BM"], [0x8C968010, 0x32F0EE00], new byte[12]));
        foreach (var suffix in BoxTextures)
            builder.Add(ItemBoxModel.Re1hdModel + suffix, ItemBoxModel.TextureType, Encoding.ASCII.GetBytes(suffix));
        if (withMotion)
            builder.Add(ItemBoxModel.Re1hdMotion, ItemBoxModel.MotionType, MakeMotionList(0x43, 0x10, 0x50));
        return builder.ToArcFile();
    }

    /// <summary>A stand-in for RE0's crate archive: its material file.</summary>
    private static ArcFile MakeTemplateArc(params string[] textures)
    {
        var builder = new ArcFile.Builder();
        builder.Add(ItemBoxModel.Re0TemplateModel, ItemBoxModel.MaterialType,
            MakeMaterialFile(textures, [0xD8218DEB], Enumerable.Range(0, 0x34).Select(x => (byte)x).ToArray()));
        return builder.ToArcFile();
    }

    [Fact]
    public void BuildArc_FromStandIns_HasTheBoxsFilesUnderTheObstaclesNames()
    {
        var room = MakeRoomArc();
        var template = MakeTemplateArc(
            ItemBoxModel.Re0TemplateModel + "_00_NM", ItemBoxModel.Re0TemplateModel + "_00_BM", @"model\textures\BH_boing_fs_BM",
            ItemBoxModel.Re0TemplateModel + "_00_MM");

        var arc = new ArcFile(ItemBoxModel.BuildArc(template, room, scale: 1));

        Assert.Equal(
            room.GetFileData(room.IndexOf(ItemBoxModel.Re1hdModel, ItemBoxModel.ModelType)).ToArray(),
            arc.GetFileData(arc.IndexOf(ItemBoxModel.ModelPath, ItemBoxModel.ModelType)).ToArray());
        var material = arc.GetFileData(arc.IndexOf(ItemBoxModel.ModelPath, ItemBoxModel.MaterialType)).ToArray();
        Assert.Equal([0x8C968010u, 0x32F0EE00u], ItemBoxModel.GetMaterialNameHashes(material));
        foreach (var suffix in BoxTextures)
        {
            var index = arc.IndexOf(ItemBoxModel.Re1hdModel + suffix, ItemBoxModel.TextureType);
            Assert.True(index >= 0, suffix);
            Assert.Equal(Encoding.ASCII.GetBytes(suffix), arc.GetFileData(index).ToArray());
        }
        // RE0's shared texture stays RE0's: not in the archive.
        Assert.Equal(-1, arc.IndexOf(@"model\textures\BH_boing_fs_BM", ItemBoxModel.TextureType));
        var motion = arc.GetFileData(arc.IndexOf(ItemBoxModel.MotionPath, ItemBoxModel.MotionType)).ToArray();
        Assert.Equal(ItemBoxModel.BuildMotion(MakeMotionList(0x43, 0x10, 0x50)), motion);
    }

    [Fact]
    public void BuildArc_WithoutTheCratesTextures_Fails()
    {
        // No <model>_00_ texture in the crate's material: nothing would be the box's.
        var template = MakeTemplateArc(@"model\textures\BH_boing_fs_BM");
        Assert.Throws<InvalidDataException>(() => ItemBoxModel.BuildArc(template, MakeRoomArc(), scale: 1));
    }

    [Fact]
    public void BuildArc_FromAnIncompleteRoomArchive_Fails()
    {
        var template = MakeTemplateArc(ItemBoxModel.Re0TemplateModel + "_00_BM");
        var ex = Assert.Throws<InvalidDataException>(() => ItemBoxModel.BuildArc(template, MakeRoomArc(withMotion: false), scale: 1));
        Assert.Contains(ItemBoxModel.Re1hdMotion, ex.Message);
    }

    /// <summary>A game folder with one archive at nativePC/arc/<paramref name="arc"/>.</summary>
    private static string MakeGameFolder(string root, string arc, byte[] data)
    {
        var path = ItemBoxData.GetNativePath(root, Path.Combine("arc", arc));
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        File.WriteAllBytes(path, data);
        return root;
    }

    [Theory]
    [InlineData(0)] // RE1HD's archive is not an ARC
    [InlineData(1)] // an ARC of another version
    [InlineData(2)] // an ARC without the box's files
    public void BuildArc_FromFolders_WithABrokenArchive_IsAUserError(int kind)
    {
        var dir = Directory.CreateTempSubdirectory("biorand-itembox-");
        try
        {
            var re0 = MakeGameFolder(Path.Combine(dir.FullName, "re0"), ItemBoxModel.Re0TemplateArc,
                MakeTemplateArc(ItemBoxModel.Re0TemplateModel + "_00_BM").Data.ToArray());
            var room = new ArcFile.Builder().ToArcFile().Data.ToArray();
            if (kind == 1)
                BinaryPrimitives.WriteUInt16LittleEndian(room.AsSpan(4), 8);
            var re1 = MakeGameFolder(Path.Combine(dir.FullName, "re1hd"), ItemBoxModel.Re1hdRoomArc,
                kind == 0 ? Encoding.ASCII.GetBytes("not an archive") : room);
            var ex = Assert.Throws<ItemBoxDataException>(() => ItemBoxModel.BuildArc(re0, re1));
            Assert.Contains("nativePC/arc/room/st01/r100.arc", ex.Message);
            if (kind == 2)
                Assert.Contains(@"The archive has no model\ido\ido012\ido012", ex.Message); // what was wrong
        }
        finally
        {
            dir.Delete(recursive: true);
        }
    }

    [Fact]
    public void BuildArc_FromFolders_WithAnArchiveThatCantBeRead_IsAUserError()
    {
        var dir = Directory.CreateTempSubdirectory("biorand-itembox-");
        try
        {
            var re0 = MakeGameFolder(Path.Combine(dir.FullName, "re0"), ItemBoxModel.Re0TemplateArc,
                MakeTemplateArc(ItemBoxModel.Re0TemplateModel + "_00_BM").Data.ToArray());
            var re1 = MakeGameFolder(Path.Combine(dir.FullName, "re1hd"), ItemBoxModel.Re1hdRoomArc, MakeRoomArc().Data.ToArray());
            // Held open without sharing (another program has it): reading it fails with an IOException.
            using (File.Open(ItemBoxData.GetNativePath(re1, Path.Combine("arc", ItemBoxModel.Re1hdRoomArc)), FileMode.Open, FileAccess.ReadWrite, FileShare.None))
            {
                var ex = Assert.Throws<ItemBoxDataException>(() => ItemBoxModel.BuildArc(re0, re1));
                Assert.Contains("nativePC/arc/room/st01/r100.arc", ex.Message);
            }
        }
        finally
        {
            dir.Delete(recursive: true);
        }
    }

    [Fact]
    public void BuildArc_FromFolders_WithoutRe1hdsArchive_IsAUserError()
    {
        var dir = Directory.CreateTempSubdirectory("biorand-itembox-");
        try
        {
            var re0 = MakeGameFolder(Path.Combine(dir.FullName, "re0"), ItemBoxModel.Re0TemplateArc,
                MakeTemplateArc(ItemBoxModel.Re0TemplateModel + "_00_BM").Data.ToArray());
            var ex = Assert.Throws<ItemBoxDataException>(() => ItemBoxModel.BuildArc(re0, Path.Combine(dir.FullName, "re1hd")));
            Assert.Contains("missing", ex.Message);
        }
        finally
        {
            dir.Delete(recursive: true);
        }
    }

    [Re1hdFact]
    public void BuildArc_FromBothGames_HasTheModelItsMaterialsAndTextures()
    {
        var data = ItemBoxModel.BuildArc(GameData.RequiredDirectory, Re1hdGameData.RequiredDirectory);
        var arc = new ArcFile(data);
        var room = new ArcFile(File.ReadAllBytes(ItemBoxData.GetNativePath(Re1hdGameData.RequiredDirectory, Path.Combine("arc", ItemBoxModel.Re1hdRoomArc))));

        var model = arc.GetFileData(arc.IndexOf(ItemBoxModel.ModelPath, ItemBoxModel.ModelType)).ToArray();
        var material = arc.GetFileData(arc.IndexOf(ItemBoxModel.ModelPath, ItemBoxModel.MaterialType)).ToArray();

        // Full size: RE1HD's model as it is.
        Assert.Equal(room.GetFileData(room.IndexOf(ItemBoxModel.Re1hdModel, ItemBoxModel.ModelType)).ToArray(), model);

        // Every material the model names has a material, by JAMCRC of the name.
        var names = GetModelMaterialNames(model);
        Assert.Equal(4, names.Count);
        Assert.Equal(names.Select(ItemBoxModel.GetMaterialNameHash), ItemBoxModel.GetMaterialNameHashes(material));

        // The box's textures are in the archive; the shared one is RE0's own.
        var textures = ItemBoxModel.GetTexturePaths(material);
        Assert.Contains(@"model\textures\BH_boing_fs_BM", textures);
        foreach (var texture in textures.Where(x => x.StartsWith(ItemBoxModel.Re1hdModel, StringComparison.Ordinal)))
            Assert.True(arc.IndexOf(texture, ItemBoxModel.TextureType) >= 0, texture);
        Assert.Equal(3, textures.Count(x => x.StartsWith(ItemBoxModel.Re1hdModel, StringComparison.Ordinal)));

        // The lid's motions: RE1HD's list with its two motions swapped (open first), the rest as it is.
        var motion = arc.GetFileData(arc.IndexOf(ItemBoxModel.MotionPath, ItemBoxModel.MotionType)).ToArray();
        var original = room.GetFileData(room.IndexOf(ItemBoxModel.Re1hdMotion, ItemBoxModel.MotionType)).ToArray();
        Assert.Equal(ItemBoxModel.BuildMotion(original), motion);
        uint FrameCount(byte[] lmt, int index) =>
            BinaryPrimitives.ReadUInt32LittleEndian(lmt.AsSpan((int)BinaryPrimitives.ReadUInt32LittleEndian(lmt.AsSpan(8 + index * 4)) + 8));
        Assert.Equal(65u, FrameCount(motion, ItemBoxModel.OpenMotion));
        Assert.Equal(62u, FrameCount(motion, ItemBoxModel.CloseMotion));
        Assert.Equal(ItemBoxModel.CloseMotionLastFrame, FrameCount(motion, ItemBoxModel.CloseMotion) - 1);
    }

    [Fact]
    public void ScaleModel_RejectsOtherFiles()
    {
        Assert.Throws<InvalidDataException>(() => ItemBoxModel.ScaleModel(new byte[0x100], 0.5f));
    }

    /// <summary>
    /// A minimal version 210 model with one bone and one mesh: header, bones (0x70), group (0x108),
    /// meshes (0x128), mesh records (0x158), vertices (0x1E8).
    /// </summary>
    private static byte[] MakeModel(int boneOffset = 0x70, int groupOffset = 0x108, int meshOffset = 0x128)
    {
        var data = new byte[0x1F0];
        BinaryPrimitives.WriteUInt32LittleEndian(data, 0x00444F4D);
        BinaryPrimitives.WriteUInt16LittleEndian(data.AsSpan(4), 210);
        BinaryPrimitives.WriteUInt16LittleEndian(data.AsSpan(6), 1);
        BinaryPrimitives.WriteUInt16LittleEndian(data.AsSpan(8), 1);
        BinaryPrimitives.WriteInt32LittleEndian(data.AsSpan(0x24), boneOffset);
        BinaryPrimitives.WriteInt32LittleEndian(data.AsSpan(0x28), groupOffset);
        BinaryPrimitives.WriteInt32LittleEndian(data.AsSpan(0x30), meshOffset);
        BinaryPrimitives.WriteInt32LittleEndian(data.AsSpan(0x34), meshOffset + 48 + 144);
        return data;
    }

    [Fact]
    public void ScaleModel_RejectsBlocksOutOfRange()
    {
        Assert.Equal(0x1F0, ItemBoxModel.ScaleModel(MakeModel(), 0.5f).Length);
        Assert.Throws<InvalidDataException>(() => ItemBoxModel.ScaleModel(MakeModel(boneOffset: 0x1F0 - 100), 0.5f));
        Assert.Throws<InvalidDataException>(() => ItemBoxModel.ScaleModel(MakeModel(boneOffset: -8), 0.5f));
        Assert.Throws<InvalidDataException>(() => ItemBoxModel.ScaleModel(MakeModel(groupOffset: 0x1F0 - 16), 0.5f));
        Assert.Throws<InvalidDataException>(() => ItemBoxModel.ScaleModel(MakeModel(meshOffset: 0x1F0), 0.5f));
        Assert.Throws<InvalidDataException>(() => ItemBoxModel.ScaleModel(MakeModel(meshOffset: -48), 0.5f));
    }

    [Re1hdFact]
    public void ScaleModel_HalvesTheBoxAndKeepsItsVertices()
    {
        var room = new ArcFile(File.ReadAllBytes(ItemBoxData.GetNativePath(Re1hdGameData.RequiredDirectory, Path.Combine("arc", ItemBoxModel.Re1hdRoomArc))));
        var model = room.GetFileData(room.IndexOf(ItemBoxModel.Re1hdModel, ItemBoxModel.ModelType)).ToArray();

        var half = ItemBoxModel.ScaleModel(model, 0.5f);

        Assert.Equal(model.Length, half.Length);
        // Bounding box and sphere: x -70..70, y 0..85 becomes -35..35, 0..42.5.
        foreach (var offset in new[] { 0x40, 0x44, 0x48, 0x4C, 0x50, 0x54, 0x58, 0x60, 0x64, 0x68 })
            Assert.Equal(ReadSingle(model, offset) / 2, ReadSingle(half, offset));
        // The vertices and indices are not touched; each bone's decode matrix is halved.
        var vertexOffset = BinaryPrimitives.ReadInt32LittleEndian(model.AsSpan(0x34));
        Assert.Equal(model.AsSpan(vertexOffset).ToArray(), half.AsSpan(vertexOffset).ToArray());
        var boneCount = BinaryPrimitives.ReadUInt16LittleEndian(model.AsSpan(6));
        var decode = BinaryPrimitives.ReadInt32LittleEndian(model.AsSpan(0x24)) + boneCount * (24 + 64);
        for (var b = 0; b < boneCount; b++)
        {
            foreach (var cell in new[] { 0, 5, 10, 12, 13, 14 })
                Assert.Equal(ReadSingle(model, decode + b * 64 + cell * 4) / 2, ReadSingle(half, decode + b * 64 + cell * 4));
            Assert.Equal(ReadSingle(model, decode + b * 64 + 60), ReadSingle(half, decode + b * 64 + 60));
        }
        // Scaling by powers of two is exact: back to the original bytes.
        Assert.Equal(model, ItemBoxModel.ScaleModel(half, 2));
    }

    private static float ReadSingle(byte[] data, int offset) => BinaryPrimitives.ReadSingleLittleEndian(data.AsSpan(offset));

    /// <summary>Material names of a version 210 model: 128-byte names at the material offset (header +0x2C).</summary>
    private static List<string> GetModelMaterialNames(byte[] model)
    {
        var count = BinaryPrimitives.ReadUInt16LittleEndian(model.AsSpan(0x0A));
        var offset = BinaryPrimitives.ReadInt32LittleEndian(model.AsSpan(0x2C));
        var result = new List<string>();
        for (var i = 0; i < count; i++)
        {
            var field = model.AsSpan(offset + i * 128, 128);
            result.Add(Encoding.ASCII.GetString(field[..field.IndexOf((byte)0)]));
        }
        return result;
    }

    /// <summary>A minimal version 0x22 material file: textures, then material records, then one command list.</summary>
    private static byte[] MakeMaterialFile(string[] textures, uint[] names, byte[] listData)
    {
        const int textureOffset = 0x1C;
        var materialOffset = textureOffset + textures.Length * 0x4C;
        var listOffset = (materialOffset + names.Length * 0x3C + 15) & ~15;
        var data = new byte[listOffset + listData.Length];
        BinaryPrimitives.WriteUInt32LittleEndian(data, 0x004C524D);
        BinaryPrimitives.WriteUInt32LittleEndian(data.AsSpan(4), 0x22);
        BinaryPrimitives.WriteInt32LittleEndian(data.AsSpan(8), names.Length);
        BinaryPrimitives.WriteInt32LittleEndian(data.AsSpan(0x0C), textures.Length);
        BinaryPrimitives.WriteUInt32LittleEndian(data.AsSpan(0x10), 0x419A398D);
        BinaryPrimitives.WriteInt32LittleEndian(data.AsSpan(0x14), textureOffset);
        BinaryPrimitives.WriteInt32LittleEndian(data.AsSpan(0x18), materialOffset);
        for (var t = 0; t < textures.Length; t++)
        {
            var entry = data.AsSpan(textureOffset + t * 0x4C, 0x4C);
            BinaryPrimitives.WriteUInt32LittleEndian(entry, ItemBoxModel.TextureType);
            entry[12..].Fill(0xCD);
            Encoding.ASCII.GetBytes(textures[t] + "\0").CopyTo(entry[12..]);
        }
        for (var m = 0; m < names.Length; m++)
        {
            var record = data.AsSpan(materialOffset + m * 0x3C, 0x3C);
            BinaryPrimitives.WriteUInt32LittleEndian(record, 0x5FB0EBE4);
            BinaryPrimitives.WriteUInt32LittleEndian(record[4..], names[m]);
            BinaryPrimitives.WriteInt32LittleEndian(record[8..], listData.Length);
            BinaryPrimitives.WriteUInt32LittleEndian(record[0x18..], 0xA00DC000 | (uint)(listData.Length / 12));
            BinaryPrimitives.WriteInt32LittleEndian(record[0x34..], listOffset);
        }
        listData.CopyTo(data, listOffset);
        return data;
    }
}

/// <summary>The Resident Evil HD Remaster install given by <c>RE1HD_GAME_DIR</c>.</summary>
internal static class Re1hdGameData
{
    public static string? Directory
    {
        get
        {
            var path = Environment.GetEnvironmentVariable("RE1HD_GAME_DIR");
            if (string.IsNullOrEmpty(path))
                return null;
            // Set but wrong runs the tests, which then fail on the missing files: a typo must not look
            // like a pass.
            return path;
        }
    }

    public static string RequiredDirectory => Directory ?? throw new InvalidOperationException("RE1HD_GAME_DIR is not set.");
}

/// <summary>A test that reads both RE0 (<c>RE0_GAME_DIR</c>) and RE1HD (<c>RE1HD_GAME_DIR</c>) files; skipped without them.</summary>
public sealed class Re1hdFactAttribute : FactAttribute
{
    public Re1hdFactAttribute()
    {
        if (GameData.Directory is null || Re1hdGameData.Directory is null)
            Skip = "Set RE0_GAME_DIR and RE1HD_GAME_DIR (Resident Evil HD Remaster) to run this test.";
    }
}
