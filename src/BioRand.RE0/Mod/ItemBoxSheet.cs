using System.Buffers.Binary;
using IntelOrca.Biohazard.Mt.Arc;
using static IntelOrca.Biohazard.BioRand.RE0.Mod.ArcData;

namespace IntelOrca.Biohazard.BioRand.RE0.Mod;

/// <summary>
/// The texture the item box screen draws its sheet with (biorand/re0#160): RE1HD's box sheet, the
/// "Item box" title, its cursor rules and arrows, and the roller and rail of its frame, in one 1024x1024
/// plain DXT5 texture. It replaces
/// the map texture <c>other_box</c> draws as texture 1 (<see cref="ItemBoxList.TexturePaths"/>).
/// </summary>
/// <remarks>
/// RE1HD's art is YCoCg DXT5 (format 0x2B: luminance in alpha, Co in green, Cg in red, a scale in blue),
/// which RE0's GUI shader draws with the luminance as alpha: dark areas come out transparent. So the art
/// is decoded and encoded again as plain DXT5 (format 0x18, RE0's item icons' format). The sheet and the
/// frame's pieces are opaque; the rules, arrows and title take their alpha from their brightness, as the
/// loader draws them over the sheet. The loader's rectangles (<c>src/loader/src/itemboxscreen.cpp</c>, kSheetRect and the rest) are
/// this layout's.
/// </remarks>
public static class ItemBoxSheet
{
    /// <summary>RE1HD's sub screen archive with the status atlas (English), relative to <c>nativePC\arc</c>.</summary>
    public const string StatusArc = @"id\e_rom\subscr\subscr_eng.arc";

    /// <summary>The atlas with the item box sheet and its title (2048x2048).</summary>
    public const string StatusTexture = @"id\e_rom\common\tex\eng\sub\sub_status_00_ID_HQ";

    /// <summary>RE1HD's sub screen archive with <see cref="ItemTexture"/>, relative to <c>nativePC\arc</c>.</summary>
    public const string ItemArc = @"id\e_rom\subscr\subscr.arc";

    /// <summary>The list's rules and arrows (128x128), which RE1HD's <c>sub_item</c> GUI draws.</summary>
    public const string ItemTexture = @"id\e_rom\common\tex\common\sub\sub_item_00_ID_HQ";

    public const int Width = 1024;
    public const int Height = 1024;

    /// <summary>The GUI file's id for the texture (its map texture's), which <see cref="SetGuiTextureSize"/> resizes.</summary>
    public const uint GuiTextureId = 1;

    // Where each piece comes from (x, y, width, height in its texture) and goes (x, y here).
    private static readonly (int X, int Y, int W, int H) SheetSource = (144, 1344, 720, 512);
    private static readonly (int X, int Y, int W, int H) TitleSource = (1636, 1296, 160, 32);
    private static readonly (int X, int Y, int W, int H) RollerSource = (28, 928, 772, 80);  // under the sheet
    private static readonly (int X, int Y, int W, int H) RailSource = (50, 1452, 74, 526);   // beside it
    private static readonly (int X, int Y) SheetTarget = (0, 0);
    private static readonly (int X, int Y) ItemTarget = (768, 0);
    private static readonly (int X, int Y) TitleTarget = (768, 128);
    private static readonly (int X, int Y) RollerTarget = (0, 528);
    private static readonly (int X, int Y) RailTarget = (768, 176);

    private const uint TexMagic = 0x00584554; // "TEX\0"
    private const byte YCoCgFormat = 0x2B;
    private const byte Dxt5Format = 0x18;
    private const int TexHeaderSize = 0x14;
    private const int TexDimensionsOffset = 8;
    private const int TexFormatOffset = 13;
    private const int TexDataOffset = 16;

    private const int GuiTextureCountOffset = 0x70;
    private const int GuiSectionOffsets = 0xA4;
    private const int GuiTextureSection = 17; // entries of 0x40: id, ..., +12 (height << 16 | width), +32 1/width, +36 1/height
    private const int GuiTextureEntrySize = 0x40;

    /// <summary>
    /// The sheet texture from RE1HD's files: <paramref name="statusTex"/> (<see cref="StatusTexture"/>),
    /// <paramref name="itemTex"/> (<see cref="ItemTexture"/>), and <paramref name="templateTex"/>, the
    /// texture it replaces, whose header it keeps (with its size and format changed).
    /// </summary>
    public static byte[] Build(ReadOnlySpan<byte> statusTex, ReadOnlySpan<byte> itemTex, ReadOnlySpan<byte> templateTex)
    {
        var (status, statusW, statusH) = DecodeYCoCg(statusTex, "the status atlas");
        var (item, itemW, itemH) = DecodeYCoCg(itemTex, "sub_item");
        if (statusW < Math.Max(SheetSource.X + SheetSource.W, TitleSource.X + TitleSource.W) || statusH < RailSource.Y + RailSource.H)
            throw new InvalidDataException($"RE1HD's status atlas is {statusW}x{statusH}, too small for the item box sheet.");
        if (itemW != 128 || itemH != 128)
            throw new InvalidDataException($"RE1HD's sub_item is {itemW}x{itemH}, not 128x128.");
        var image = new byte[Width * Height * 4];
        Copy(status, statusW, SheetSource, image, SheetTarget, opaque: true);
        Copy(item, itemW, (0, 0, itemW, itemH), image, ItemTarget, opaque: false);
        Copy(status, statusW, TitleSource, image, TitleTarget, opaque: false);
        Copy(status, statusW, RollerSource, image, RollerTarget, opaque: true);
        Copy(status, statusW, RailSource, image, RailTarget, opaque: true);

        CheckTex(templateTex, "the map texture");
        var result = new byte[TexHeaderSize + Width * Height];
        templateTex[..TexHeaderSize].CopyTo(result);
        var dimensions = ReadUInt(templateTex, TexDimensionsOffset);
        WriteUInt(result, TexDimensionsOffset, (dimensions & 0x3F) | ((uint)Width << 6) | ((uint)Height << 19));
        result[TexFormatOffset] = Dxt5Format;
        WriteUInt(result, TexDataOffset, TexHeaderSize);
        Dxt5.Encode(image, Width, Height).CopyTo(result, TexHeaderSize);
        return result;
    }

    /// <summary>The texture from RE1HD's two sub screen archives and the template from its map archive.</summary>
    public static byte[] Build(ArcFile statusArc, ArcFile itemArc, ReadOnlySpan<byte> templateTex) =>
        Build(
            GetData(statusArc, StatusTexture, ItemBoxList.TextureType),
            GetData(itemArc, ItemTexture, ItemBoxList.TextureType),
            templateTex);

    /// <summary>
    /// Gives <paramref name="gui"/>'s texture <see cref="GuiTextureId"/> this texture's size (the GUI file
    /// keeps each texture's size and its reciprocal, which it maps rectangles with).
    /// </summary>
    public static void SetGuiTextureSize(byte[] gui)
    {
        if (gui.Length < GuiSectionOffsets + 32 * 4)
            throw new InvalidDataException("The box list is too short for a GUI file.");
        var count = ReadUInt(gui, GuiTextureCountOffset);
        var table = ReadUInt(gui, GuiSectionOffsets + GuiTextureSection * 4);
        if (table > (uint)gui.Length || count > ((uint)gui.Length - table) / GuiTextureEntrySize)
            throw new InvalidDataException("The box list's texture table is out of range.");
        var found = false;
        for (var i = 0; i < count; i++)
        {
            var entry = (int)table + i * GuiTextureEntrySize;
            if (ReadUInt(gui, entry) != GuiTextureId)
                continue;
            WriteUInt(gui, entry + 12, ((uint)Height << 16) | Width);
            BinaryPrimitives.WriteSingleLittleEndian(gui.AsSpan(entry + 32), 1.0f / Width);
            BinaryPrimitives.WriteSingleLittleEndian(gui.AsSpan(entry + 36), 1.0f / Height);
            found = true;
        }
        if (!found)
            throw new InvalidDataException($"The box list has no texture {GuiTextureId}.");
    }

    /// <summary>A YCoCg DXT5 texture's top image as RGBA bytes (alpha 255).</summary>
    internal static (byte[] Rgba, int Width, int Height) DecodeYCoCg(ReadOnlySpan<byte> tex, string name)
    {
        var (width, height) = CheckTex(tex, name);
        if (tex[TexFormatOffset] != YCoCgFormat)
            throw new InvalidDataException($"RE1HD's {name} is not a YCoCg DXT5 texture (format 0x{tex[TexFormatOffset]:X2}).");
        var offset = ReadUInt(tex, TexDataOffset);
        if (offset < TexHeaderSize || offset > (uint)tex.Length || (uint)tex.Length - offset < (uint)(width * height))
            throw new InvalidDataException($"RE1HD's {name} is shorter than its size.");
        var rgba = Dxt5.Decode(tex[(int)offset..], width, height);
        for (var i = 0; i < rgba.Length; i += 4)
        {
            var scale = rgba[i + 2] / 8.0f + 1.0f;
            var co = (rgba[i + 1] / 255.0f - 0.5f) / scale;
            var cg = (rgba[i] / 255.0f - 0.5f) / scale;
            var y = rgba[i + 3] / 255.0f;
            rgba[i] = ToByte(y + co - cg);
            rgba[i + 1] = ToByte(y + cg);
            rgba[i + 2] = ToByte(y - co - cg);
            rgba[i + 3] = 255;
        }
        return (rgba, width, height);
    }

    /// <summary>
    /// Copies a rectangle; opaque keeps alpha 255, otherwise alpha is the brightest channel (the art's
    /// black is its transparent background).
    /// </summary>
    private static void Copy(byte[] source, int sourceWidth, (int X, int Y, int W, int H) from, byte[] target, (int X, int Y) to, bool opaque)
    {
        for (var y = 0; y < from.H; y++)
        {
            for (var x = 0; x < from.W; x++)
            {
                var s = ((from.Y + y) * sourceWidth + from.X + x) * 4;
                var t = ((to.Y + y) * Width + to.X + x) * 4;
                target[t] = source[s];
                target[t + 1] = source[s + 1];
                target[t + 2] = source[s + 2];
                target[t + 3] = opaque ? (byte)255 : Math.Max(source[s], Math.Max(source[s + 1], source[s + 2]));
            }
        }
    }

    private static (int Width, int Height) CheckTex(ReadOnlySpan<byte> tex, string name)
    {
        if (tex.Length < TexHeaderSize || ReadUInt(tex, 0) != TexMagic)
            throw new InvalidDataException($"RE1HD's {name} is not a texture.");
        var dimensions = ReadUInt(tex, TexDimensionsOffset);
        int width = (int)((dimensions >> 6) & 0x1FFF), height = (int)((dimensions >> 19) & 0x1FFF);
        if (width == 0 || height == 0 || width % 4 != 0 || height % 4 != 0)
            throw new InvalidDataException($"RE1HD's {name} has an unexpected size ({width}x{height}).");
        return (width, height);
    }

    private static byte ToByte(float value) => (byte)Math.Clamp((int)(value * 255.0f + 0.5f), 0, 255);
    private static uint ReadUInt(ReadOnlySpan<byte> data, int offset) => BinaryPrimitives.ReadUInt32LittleEndian(data[offset..]);
    private static void WriteUInt(Span<byte> data, int offset, uint value) => BinaryPrimitives.WriteUInt32LittleEndian(data[offset..], value);
}
