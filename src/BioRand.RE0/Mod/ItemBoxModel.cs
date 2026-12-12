using System.Buffers.Binary;
using System.Text;
using IntelOrca.Biohazard.Mt;
using IntelOrca.Biohazard.Mt.Arc;

namespace IntelOrca.Biohazard.BioRand.RE0.Mod;

/// <summary>
/// The item box model of Resident Evil HD Remaster (RE1HD, <c>ido012</c>) as an RE0 obstacle model
/// (biorand/re0#132). RE0 loads the model of an animated obstacle, subtype <c>0x20 + n</c>, from
/// <c>arc\game\ia\ia&lt;n&gt;\ia&lt;n&gt;.arc</c>: resource <c>model\ia\ia&lt;n&gt;\ia&lt;n&gt;</c> and its
/// motions <c>motion\ia\ia&lt;n&gt;\ia&lt;n&gt;</c>, which room scripts play with <c>anim_settype2</c>.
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
    /// <summary>
    /// Obstacle subtype of the box: <c>0x9F</c>, animated obstacle model <c>ia7f</c> (the game's go up to
    /// <c>ia74</c>).
    /// </summary>
    public const byte ObstacleSubType = 0x9F;

    /// <summary>
    /// The lid's motions in the box's motion list (<see cref="BuildMotion"/>). A new obstacle shows the first
    /// frame of motion 0 without playing it, so motion 0 is the one that starts closed: opening.
    /// </summary>
    public const ushort OpenMotion = 0, CloseMotion = 1;

    /// <summary>The last frame of <see cref="CloseMotion"/> (62 frames).</summary>
    public const float CloseMotionLastFrame = 61;

    /// <summary>
    /// Size of the box in RE0. RE1HD's box (140 x 85 x 91 units) is built for RE1's larger rooms and
    /// covers a typewriter table in RE0's train; at half size it fits beside one.
    /// </summary>
    public const float DefaultScale = 0.5f;

    /// <summary>The box's length (model X, -70..70) at full size.</summary>
    public const float FullLength = 140;

    /// <summary>How far the box reaches from its origin along model Z at full size (-50..41): 50.</summary>
    public const float FullDepthExtent = 50;

    public const string Re1hdRoomArc = @"room\st01\r100.arc";
    public const string Re1hdModel = @"model\ido\ido012\ido012";
    public const string Re0TemplateArc = @"game\na\na02\na02.arc";
    public const string Re0TemplateModel = @"model\na\na02\na02";
    public const string Re1hdMotion = @"motion\ido\ido012";

    public const uint ModelType = 0x58A15856;    // rModel (.mod)
    public const uint MaterialType = 0x2749C8A8; // rMaterial (.mrl)
    public const uint TextureType = 0x241F5DEB;  // rTexture (.tex)
    public const uint MotionType = 0x76820D81;   // rMotionList (.lmt)

    private const uint MrlMagic = 0x004C524D;    // "MRL\0"
    private const uint MrlVersion = 0x22;
    private const uint LmtMagic = 0x00544D4C;    // "LMT\0"
    private const ushort LmtVersion = 0x43;
    private const int MaterialSize = 0x3C;
    private const int TextureEntrySize = 0x4C;
    private const int TexturePathOffset = 12;
    private const int TexturePathSize = 64;

    public static string ObstacleName => $"ia{ObstacleSubType - 0x20:x2}";

    /// <summary>The archive path relative to <c>nativePC</c>: <c>arc\game\ia\ia7f\ia7f.arc</c>.</summary>
    public static string ArcPath => $@"arc\game\ia\{ObstacleName}\{ObstacleName}.arc";

    public static string ModelPath => $@"model\ia\{ObstacleName}\{ObstacleName}";

    /// <summary>The lid's motions (<see cref="BuildMotion"/>).</summary>
    public static string MotionPath => $@"motion\ia\{ObstacleName}\{ObstacleName}";

    /// <summary>
    /// The box's motion list from RE1HD's <c>motion\ido\ido012</c>. It is an LMT of RE0's version (0x43)
    /// with two motions. In RE1HD's file, motion 0 closes the lid (62 frames, from open) and motion 1 opens
    /// it (65 frames, from closed). The two entries of the offset table are swapped, so in the result
    /// motion 0 opens the lid (<see cref="OpenMotion"/>) and motion 1 closes it (<see cref="CloseMotion"/>):
    /// a new obstacle shows the first frame of motion 0, the closed lid.
    /// </summary>
    /// <remarks>
    /// <code>
    /// 0x00 "LMT\0", u16 version 0x43, u16 motionCount, u32 motionOffset[motionCount]
    /// motion (0x40): u32 trackOffset, u32 trackCount, u32 frameCount, s32 loopFrame, ...
    /// </code>
    /// </remarks>
    public static byte[] BuildMotion(byte[] lmt)
    {
        if (lmt.Length < 0x10 || ReadUInt(lmt, 0) != LmtMagic || BinaryPrimitives.ReadUInt16LittleEndian(lmt.AsSpan(4)) != LmtVersion ||
            BinaryPrimitives.ReadUInt16LittleEndian(lmt.AsSpan(6)) != 2)
        {
            throw new InvalidDataException("Not a version 0x43 motion list with two motions.");
        }
        foreach (var offset in new[] { ReadUInt(lmt, 0x08), ReadUInt(lmt, 0x0C) })
        {
            if (offset < 0x10 || offset > lmt.Length - 0x40)
                throw new InvalidDataException("The motion list's motions are out of range.");
        }
        var result = (byte[])lmt.Clone();
        lmt.AsSpan(0x08, 4).CopyTo(result.AsSpan(0x0C));
        lmt.AsSpan(0x0C, 4).CopyTo(result.AsSpan(0x08));
        return result;
    }

    /// <summary>
    /// Builds the box archive from RE1HD's room archive with the box (<see cref="Re1hdRoomArc"/>) and
    /// RE0's crate archive (<see cref="Re0TemplateArc"/>).
    /// </summary>
    public static byte[] BuildArc(ArcFile re0Template, ArcFile re1hdRoom, float scale = DefaultScale)
    {
        var model = GetData(re1hdRoom, Re1hdModel, ModelType);
        if (scale != 1)
            model = ScaleModel(model, scale);
        var re1Material = GetData(re1hdRoom, Re1hdModel, MaterialType);
        var template = GetData(re0Template, Re0TemplateModel, MaterialType);
        var material = BuildMaterial(template, re1Material, Re1hdModel);

        var builder = new ArcFile.Builder();
        var boxTextures = 0;
        foreach (var texture in GetTexturePaths(material))
        {
            if (texture.StartsWith(Re1hdModel, StringComparison.Ordinal))
            {
                builder.Add(texture, TextureType, GetData(re1hdRoom, texture, TextureType));
                boxTextures++;
            }
        }
        // Without them the box would have the crate's textures.
        if (boxTextures == 0)
            throw new InvalidDataException($"The crate's material has no <model>_00_ textures to replace with {Re1hdModel}'s.");
        builder.Add(ModelPath, MaterialType, material);
        builder.Add(ModelPath, ModelType, model);
        builder.Add(MotionPath, MotionType, BuildMotion(GetData(re1hdRoom, Re1hdMotion, MotionType)));
        return builder.ToArcFile().Data.ToArray();
    }

    public static byte[] BuildArc(string re0GamePath, string re1hdGamePath, float scale = DefaultScale)
    {
        var re1 = ModBuilder.GetNativePath(re1hdGamePath, Path.Combine("arc", Re1hdRoomArc));
        var re0 = ModBuilder.GetNativePath(re0GamePath, Path.Combine("arc", Re0TemplateArc));
        if (!File.Exists(re1))
            throw new RandomizerUserException($"The item box model needs Resident Evil HD Remaster's nativePC/arc/{Re1hdRoomArc.Replace('\\', '/')}, which is missing.");
        if (!File.Exists(re0))
            throw new RandomizerUserException($"The item box model needs the game's nativePC/arc/{Re0TemplateArc.Replace('\\', '/')}, which is missing.");
        try
        {
            return BuildArc(new ArcFile(File.ReadAllBytes(re0)), new ArcFile(File.ReadAllBytes(re1)), scale);
        }
        catch (Exception ex) when (ex is InvalidDataException or NotSupportedException or IOException or UnauthorizedAccessException
                                       or ArgumentOutOfRangeException)
        {
            // An incomplete or different archive (another version of either game), or one that can't be read.
            // (ArgumentOutOfRangeException: a read past the end of a file shorter than its tables say.)
            throw new RandomizerUserException(
                $"The item box model could not be built from Resident Evil HD Remaster's nativePC/arc/{Re1hdRoomArc.Replace('\\', '/')} " +
                $"and the game's nativePC/arc/{Re0TemplateArc.Replace('\\', '/')}: {ex.Message}");
        }
    }

    /// <summary>
    /// Scales a version 210 model about its origin. Vertex positions are 16-bit values that each bone's
    /// second matrix turns into model space (<c>scale * v / 32768 + offset</c>), so scaling those
    /// matrices, the bone transforms and the bounding volumes scales the model; the vertices stay as they are.
    /// </summary>
    /// <remarks>
    /// <code>
    /// 0x06 u16 boneCount, 0x08 u16 meshCount, 0x24 u32 boneOffset, 0x28 u32 groupOffset, 0x30 u32 meshOffset, 0x34 u32 vertexOffset
    /// 0x40 f32 sphere[4], 0x50 f32 min[4], 0x60 f32 max[4]
    /// bones: info (24 bytes: u8 index, parent, mirror, palette, f32 length, f32 offset[3]) [boneCount],
    ///   local matrix [boneCount], decode matrix [boneCount] (64 bytes each)
    /// group (32 bytes at groupOffset): u32 id, 3 x pad, f32 sphere[4]
    /// after the meshes (48 bytes each) up to the vertices: one 144-byte record per mesh:
    ///   u32 bone, 3 x pad, f32 sphere[4], f32 min[4], f32 max[4], matrix[16], f32 extent[4]
    /// </code>
    /// </remarks>
    public static byte[] ScaleModel(byte[] model, float scale)
    {
        var d = (byte[])model.Clone();
        if (d.Length < 0x70 || ReadUInt(d, 0) != 0x00444F4D || BinaryPrimitives.ReadUInt16LittleEndian(d.AsSpan(4)) != 210)
            throw new InvalidDataException("Not a version 210 model.");
        var boneCount = BinaryPrimitives.ReadUInt16LittleEndian(d.AsSpan(6));
        var meshCount = BinaryPrimitives.ReadUInt16LittleEndian(d.AsSpan(8));
        var boneOffset = ReadInt(d, 0x24);
        var groupOffset = ReadInt(d, 0x28);
        var meshOffset = ReadInt(d, 0x30);
        var vertexOffset = ReadInt(d, 0x34);
        var meshEnd = (long)meshOffset + meshCount * 48;
        // The blocks rewritten below: the bones (info, local and decode matrices), the group and the
        // mesh records between the meshes and the vertices.
        if (meshOffset < 0 || vertexOffset - meshEnd != meshCount * 144 || !InRange(d, vertexOffset, 0) ||
            !InRange(d, boneOffset, boneCount * (24L + 64 + 64)) || !InRange(d, groupOffset, 32))
        {
            throw new InvalidDataException("Unexpected model layout.");
        }

        void Scale(int offset, int count)
        {
            for (var i = 0; i < count; i++)
            {
                var o = offset + i * 4;
                BinaryPrimitives.WriteSingleLittleEndian(d.AsSpan(o), BinaryPrimitives.ReadSingleLittleEndian(d.AsSpan(o)) * scale);
            }
        }

        Scale(0x40, 4);  // sphere (centre, radius)
        Scale(0x50, 3);  // min
        Scale(0x60, 3);  // max
        for (var b = 0; b < boneCount; b++)
        {
            Scale(boneOffset + b * 24 + 4, 4);                                  // length, offset
            Scale(boneOffset + boneCount * 24 + b * 64 + 48, 3);                // local translation
            var decode = boneOffset + boneCount * 24 + boneCount * 64 + b * 64;
            Scale(decode, 3); Scale(decode + 16, 3); Scale(decode + 32, 3);     // decode scale
            Scale(decode + 48, 3);                                              // decode offset
        }
        Scale(groupOffset + 16, 4);
        for (var m = 0; m < meshCount; m++)
        {
            var r = (int)meshEnd + m * 144;
            Scale(r + 16, 4);       // sphere
            Scale(r + 32, 3);       // min
            Scale(r + 48, 3);       // max
            Scale(r + 64 + 48, 3);  // matrix translation
            Scale(r + 128, 3);      // extent
        }
        return d;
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
        // The textures are rewritten in the copy of the template's header (up to its first material).
        if (count <= 0 || !InRange(template, materialOffset, MaterialSize) || !InRange(namesFrom, namesOffset, (long)count * MaterialSize) ||
            !InRange(template, textureOffset, (long)textureCount * TextureEntrySize) ||
            textureOffset + (long)textureCount * TextureEntrySize > materialOffset)
        {
            throw new InvalidDataException("Unexpected material file layout.");
        }
        var listOffset = ReadInt(template, materialOffset + 0x34);
        var listSize = ReadInt(template, materialOffset + 0x08);
        if (listOffset < materialOffset + MaterialSize || !InRange(template, listOffset, listSize))
            throw new InvalidDataException("Unexpected material file layout.");

        var block = template[listOffset..(listOffset + listSize)];
        var blockStride = Align16(listSize);
        var firstList = (materialOffset + (long)count * MaterialSize + 15) & ~15L;
        var size = firstList + (long)count * blockStride;
        if (size > MaxMaterialSize)
            throw new InvalidDataException("Unexpected material file layout.");
        var result = new byte[size];
        template[..materialOffset].CopyTo(result);
        BinaryPrimitives.WriteInt32LittleEndian(result.AsSpan(0x08), count);

        var modelName = GetModelNameOfTextures(template, textureCount, textureOffset);
        for (var t = 0; t < textureCount; t++)
        {
            var field = result.AsSpan(textureOffset + t * TextureEntrySize + TexturePathOffset, TexturePathSize);
            var path = ReadPath(field);
            if (modelName != null && path.StartsWith(modelName + "_", StringComparison.Ordinal))
            {
                var renamed = Encoding.ASCII.GetBytes(textureBase + path[modelName.Length..]);
                if (renamed.Length >= TexturePathSize)
                    throw new InvalidDataException($"The texture path {path} is too long once renamed to {textureBase}.");
                field.Clear();
                renamed.CopyTo(field);
            }
        }

        for (var m = 0; m < count; m++)
        {
            var record = result.AsSpan(materialOffset + m * MaterialSize, MaterialSize);
            template.Slice(materialOffset, MaterialSize).CopyTo(record);
            BinaryPrimitives.WriteUInt32LittleEndian(record[0x04..], ReadUInt(namesFrom, namesOffset + m * MaterialSize + 0x04));
            BinaryPrimitives.WriteInt32LittleEndian(record[0x34..], (int)firstList + m * blockStride);
            block.CopyTo(result.AsSpan((int)firstList + m * blockStride));
        }
        return result;
    }

    /// <summary>The texture paths a material file names.</summary>
    public static IReadOnlyList<string> GetTexturePaths(ReadOnlySpan<byte> material)
    {
        CheckMaterialFile(material, nameof(material));
        var count = ReadInt(material, 0x0C);
        var offset = ReadInt(material, 0x14);
        if (!InRange(material, offset, (long)count * TextureEntrySize))
            throw new InvalidDataException("The material file's textures are out of range.");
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
        if (!InRange(material, offset, (long)count * MaterialSize))
            throw new InvalidDataException("The material file's materials are out of range.");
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

    /// <summary>Whether <paramref name="length"/> bytes at <paramref name="offset"/> are inside the data.</summary>
    private static bool InRange(ReadOnlySpan<byte> data, int offset, long length) =>
        offset >= 0 && length >= 0 && offset + length <= data.Length;

    // Far more than a material file needs (the crate's is about 3 KB): with it, every offset in the result fits an int.
    private const long MaxMaterialSize = 16 * 1024 * 1024;

    private static int Align16(int value) => (value + 15) & ~15;
    private static int ReadInt(ReadOnlySpan<byte> data, int offset) => BinaryPrimitives.ReadInt32LittleEndian(data[offset..]);
    private static uint ReadUInt(ReadOnlySpan<byte> data, int offset) => BinaryPrimitives.ReadUInt32LittleEndian(data[offset..]);
}
