using System.Buffers.Binary;
using System.Text;
using IntelOrca.Biohazard.Mt;
using IntelOrca.Biohazard.Mt.Arc;

namespace IntelOrca.Biohazard.BioRand.RE0.Mod;

/// <summary>
/// The item box model of Resident Evil HD Remaster (RE1HD, <c>ido012</c>) as an RE0 obstacle model
/// (biorand/re0#132). RE0 loads the model of obstacle subtype <c>n</c> (below 0x20) from
/// <c>arc\game\na\na&lt;n&gt;\na&lt;n&gt;.arc</c>, resource <c>model\na\na&lt;n&gt;\na&lt;n&gt;</c>.
/// See the Item Box Model wiki page.
/// </summary>
/// <remarks>
/// RE1HD's model (<c>.mod</c> version 210) and textures (<c>.tex</c> 0x209D) load in RE0 as they are.
/// Its material file (<c>.mrl</c>) does not: materials name shader objects by hash and by the game's
/// own index, RE1HD's indices are 6 to 8 lower, and some of the box's materials use shader objects
/// that RE0 does not have. So the box gets an RE0 material file: one copy of RE0's crate material
/// (<c>na02</c>, the standard shader) per material of the box, named like the box's materials and
/// using the box's textures.
/// </remarks>
public static class ItemBoxModel
{
    /// <summary>Obstacle subtype of the box model: <c>na1f</c>, the last static obstacle model id (unused by the game).</summary>
    public const byte ObstacleSubType = 0x1F;

    public const string Re1hdRoomArc = @"room\st01\r100.arc";
    public const string Re1hdModel = @"model\ido\ido012\ido012";
    public const string Re0TemplateArc = @"game\na\na02\na02.arc";
    public const string Re0TemplateModel = @"model\na\na02\na02";

    public const uint ModelType = 0x58A15856;    // rModel (.mod)
    public const uint MaterialType = 0x2749C8A8; // rMaterial (.mrl)
    public const uint TextureType = 0x241F5DEB;  // rTexture (.tex)

    private const uint MrlMagic = 0x004C524D;    // "MRL\0"
    private const uint MrlVersion = 0x22;
    private const int MaterialSize = 0x3C;
    private const int TextureEntrySize = 0x4C;
    private const int TexturePathOffset = 12;
    private const int TexturePathSize = 64;

    public static string ObstacleName => $"na{ObstacleSubType:x2}";

    /// <summary>The archive path relative to <c>nativePC</c>, e.g. <c>arc\game\na\na1f\na1f.arc</c>.</summary>
    public static string ArcPath => $@"arc\game\na\{ObstacleName}\{ObstacleName}.arc";

    public static string ModelPath => $@"model\na\{ObstacleName}\{ObstacleName}";

    /// <summary>
    /// Builds the box archive from RE1HD's room archive with the box (<see cref="Re1hdRoomArc"/>) and
    /// RE0's crate archive (<see cref="Re0TemplateArc"/>).
    /// </summary>
    public static byte[] BuildArc(ArcFile re1hdRoom, ArcFile re0Template)
    {
        var model = GetData(re1hdRoom, Re1hdModel, ModelType);
        var re1Material = GetData(re1hdRoom, Re1hdModel, MaterialType);
        var template = GetData(re0Template, Re0TemplateModel, MaterialType);
        var material = BuildMaterial(template, re1Material, Re1hdModel);

        var builder = new ArcFile.Builder();
        foreach (var texture in GetTexturePaths(material))
        {
            if (texture.StartsWith(Re1hdModel, StringComparison.Ordinal))
                builder.Add(texture, TextureType, GetData(re1hdRoom, texture, TextureType));
        }
        builder.Add(ModelPath, MaterialType, material);
        builder.Add(ModelPath, ModelType, model);
        return builder.ToArcFile().Data.ToArray();
    }

    public static byte[] BuildArc(string re0GamePath, string re1hdGamePath)
    {
        var re1 = ModBuilder.GetNativePath(re1hdGamePath, Path.Combine("arc", Re1hdRoomArc));
        var re0 = ModBuilder.GetNativePath(re0GamePath, Path.Combine("arc", Re0TemplateArc));
        if (!File.Exists(re1))
            throw new RandomizerUserException($"The item box model needs Resident Evil HD Remaster's nativePC/arc/{Re1hdRoomArc.Replace('\\', '/')}, which is missing.");
        return BuildArc(new ArcFile(File.ReadAllBytes(re1)), new ArcFile(File.ReadAllBytes(re0)));
    }

    /// <summary>
    /// An RE0 material file for a model whose materials are those of <paramref name="namesFrom"/>:
    /// <paramref name="template"/>'s first material once per material, renamed, with the template's
    /// own textures (<c>&lt;model&gt;_00_BM/NM/MM</c>) replaced by <paramref name="textureBase"/>'s.
    /// </summary>
    /// <remarks>
    /// <code>
    /// 0x00 "MRL\0", u32 version 0x22, u32 materialCount, u32 textureCount, u32 (hash), u32 textureOffset, u32 materialOffset
    /// texture (0x4C): u32 type (rTexture), u32, u32, char path[64]
    /// material (0x3C): u32 type, u32 nameHash (JAMCRC of the name in the model), u32 commandListSize,
    ///   u32 states[3], u32 0x200DC000 | commandCount, ..., u32 commandListOffset (+0x34), u32
    /// command list: 16-byte aligned, commands of 3 words, then their data (offsets are relative to the list)
    /// </code>
    /// </remarks>
    public static byte[] BuildMaterial(ReadOnlySpan<byte> template, ReadOnlySpan<byte> namesFrom, string textureBase)
    {
        CheckMaterialFile(template, nameof(template));
        CheckMaterialFile(namesFrom, nameof(namesFrom));
        var count = ReadInt(namesFrom, 0x08);
        var textureCount = ReadInt(template, 0x0C);
        var textureOffset = ReadInt(template, 0x14);
        var materialOffset = ReadInt(template, 0x18);
        var namesOffset = ReadInt(namesFrom, 0x18);
        var listOffset = ReadInt(template, materialOffset + 0x34);
        var listSize = ReadInt(template, materialOffset + 0x08);
        if (count <= 0 || listOffset < materialOffset + MaterialSize || listOffset + listSize > template.Length)
            throw new InvalidDataException("Unexpected material file layout.");

        var block = template[listOffset..(listOffset + listSize)];
        var blockStride = Align16(listSize);
        var firstList = Align16(materialOffset + count * MaterialSize);
        var result = new byte[firstList + count * blockStride];
        template[..materialOffset].CopyTo(result);
        BinaryPrimitives.WriteInt32LittleEndian(result.AsSpan(0x08), count);

        var modelName = GetModelNameOfTextures(template, textureCount, textureOffset);
        for (var t = 0; t < textureCount; t++)
        {
            var field = result.AsSpan(textureOffset + t * TextureEntrySize + TexturePathOffset, TexturePathSize);
            var path = ReadPath(field);
            if (modelName != null && path.StartsWith(modelName + "_", StringComparison.Ordinal))
            {
                field.Clear();
                Encoding.ASCII.GetBytes(textureBase + path[modelName.Length..]).CopyTo(field);
            }
        }

        for (var m = 0; m < count; m++)
        {
            var record = result.AsSpan(materialOffset + m * MaterialSize, MaterialSize);
            template.Slice(materialOffset, MaterialSize).CopyTo(record);
            BinaryPrimitives.WriteUInt32LittleEndian(record[0x04..], ReadUInt(namesFrom, namesOffset + m * MaterialSize + 0x04));
            BinaryPrimitives.WriteInt32LittleEndian(record[0x34..], firstList + m * blockStride);
            block.CopyTo(result.AsSpan(firstList + m * blockStride));
        }
        return result;
    }

    /// <summary>The texture paths a material file names.</summary>
    public static IReadOnlyList<string> GetTexturePaths(ReadOnlySpan<byte> material)
    {
        CheckMaterialFile(material, nameof(material));
        var count = ReadInt(material, 0x0C);
        var offset = ReadInt(material, 0x14);
        var result = new List<string>(count);
        for (var t = 0; t < count; t++)
            result.Add(ReadPath(material.Slice(offset + t * TextureEntrySize + TexturePathOffset, TexturePathSize)));
        return result;
    }

    /// <summary>The material name hashes of a material file.</summary>
    public static IReadOnlyList<uint> GetMaterialNameHashes(ReadOnlySpan<byte> material)
    {
        CheckMaterialFile(material, nameof(material));
        var count = ReadInt(material, 0x08);
        var offset = ReadInt(material, 0x18);
        var result = new uint[count];
        for (var m = 0; m < count; m++)
            result[m] = ReadUInt(material, offset + m * MaterialSize + 0x04);
        return result;
    }

    /// <summary>The hash a material file stores for a material name of the model: JAMCRC (CRC-32 without the final XOR).</summary>
    public static uint GetMaterialNameHash(string name) => MtHash.Crc32NoFinalXor(Encoding.ASCII.GetBytes(name));

    private static string? GetModelNameOfTextures(ReadOnlySpan<byte> material, int count, int offset)
    {
        for (var t = 0; t < count; t++)
        {
            var path = ReadPath(material.Slice(offset + t * TextureEntrySize + TexturePathOffset, TexturePathSize));
            var i = path.LastIndexOf("_00_", StringComparison.Ordinal);
            if (i > 0)
                return path[..i];
        }
        return null;
    }

    private static byte[] GetData(ArcFile arc, string path, uint type)
    {
        var index = arc.IndexOf(path, type);
        if (index == -1)
            throw new InvalidDataException($"The archive has no {path} (0x{type:X8}).");
        return arc.GetFileData(index).ToArray();
    }

    private static void CheckMaterialFile(ReadOnlySpan<byte> data, string name)
    {
        if (data.Length < 0x1C || ReadUInt(data, 0) != MrlMagic || ReadUInt(data, 4) != MrlVersion)
            throw new InvalidDataException($"{name} is not a version 0x22 material file.");
    }

    private static string ReadPath(ReadOnlySpan<byte> field)
    {
        var end = field.IndexOf((byte)0);
        return Encoding.ASCII.GetString(end == -1 ? field : field[..end]);
    }

    private static int Align16(int value) => (value + 15) & ~15;
    private static int ReadInt(ReadOnlySpan<byte> data, int offset) => BinaryPrimitives.ReadInt32LittleEndian(data[offset..]);
    private static uint ReadUInt(ReadOnlySpan<byte> data, int offset) => BinaryPrimitives.ReadUInt32LittleEndian(data[offset..]);
}
