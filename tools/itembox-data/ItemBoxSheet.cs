using System.Buffers.Binary;
using IntelOrca.Biohazard.Mt.Arc;
using static IntelOrca.Biohazard.BioRand.RE0.ItemBox.ArcData;

namespace IntelOrca.Biohazard.BioRand.RE0.ItemBox;

/// <summary>
/// The texture the item box screen draws itself with (biorand/re0#160, #172): RE1HD's whole sub screen atlas,
/// with RE1HD's <c>sub_item</c> (the list's cursor rules and arrows) in a black corner of it, as one 2048x2048
/// plain DXT5 texture. It replaces the map texture <c>other_box</c> draws as texture 1
/// (<see cref="ItemBoxList.TexturePaths"/>). The loader draws the sheet, the title and the frame's pieces
/// (the roller, the rail, the title bar, ...) from it by rectangle, so its look can change without a new
/// texture (Tune in <c>src/loader/src/enhanced/itemboxscreen.cpp</c>).
/// </summary>
/// <remarks>
/// RE1HD's art is YCoCg DXT5 (format 0x2B: luminance in alpha, Co in green, Cg in red, a scale in blue),
/// which RE0's GUI shader draws with the luminance as alpha: dark areas come out transparent. So the art
/// is decoded and encoded again as plain DXT5 (format 0x18, RE0's item icons' format). The atlas is opaque;
/// <c>sub_item</c>, the title and the gradient take their alpha from their brightness, as the loader draws them
/// over other art.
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

    public const int Width = 2048;
    public const int Height = 2048;

    /// <summary>The GUI file's id for the texture (its map texture's), which <see cref="SetGuiTextureSize"/> resizes.</summary>
    public const uint GuiTextureId = 1;

    /// <summary>Where <c>sub_item</c> (128x128) goes: a black corner of the atlas.</summary>
    public static readonly (int X, int Y) ItemTarget = (1920, 1920);

    /// <summary>The "Item box" title in the atlas: it takes its alpha from its brightness, so it can sit on any bar.</summary>
    public static readonly (int X, int Y, int W, int H) Title = (1636, 1296, 160, 32);

    /// <summary>
    /// The atlas's white-to-black gradient: it also takes its alpha from its brightness, so a slice of it,
    /// tinted black, is a soft shadow (above the roller, under the title strip).
    /// </summary>
    public static readonly (int X, int Y, int W, int H) Gradient = (860, 1404, 520, 472);

    /// <summary>RE0's inventory background (1280x720, plain DXT5), in <see cref="Re0Arc"/>.</summary>
    public const string Re0Background = @"ui\20_sub\tex\sub_bg00_ID";

    /// <summary>RE0's archive with <see cref="Re0Background"/>, relative to <c>nativePC\arc</c>.</summary>
    public const string Re0Arc = @"ui\sub_menu_eng.arc";

    /// <summary>
    /// A plain strip of RE0's frame metal (above the inventory's tab buttons), which the box screen
    /// draws over the tab buttons, and where it goes here (a black area of the atlas).
    /// </summary>
    public static readonly (int X, int Y, int W, int H) FrameStripSource = (215, 31, 835, 16);
    public static readonly (int X, int Y, int W, int H) FrameStripTarget = (1400, 1512, 600, 32);

    /// <summary>
    /// RE0's portrait bezel (a stone frame around a dark screen), which frames the box screen's item
    /// preview, copied as it is to a black area of the atlas.
    /// </summary>
    public static readonly (int X, int Y, int W, int H) BezelSource = (918, 86, 132, 112);
    public static readonly (int X, int Y) BezelTarget = (1540, 1350);

    /// <summary>
    /// A patch of RE0's plain frame stone (the header's, above its tab buttons: rows 34-42), for where the
    /// box screen covers RE0's status screen. It is made of bands of those rows from along the header,
    /// every other one upside down so that their shading runs on, and copied 1:1, not stretched.
    /// </summary>
    public static readonly (int X, int Y, int W, int H) StonePatchTarget = (1400, 1560, 100, 100);
    private const int StoneRowFirst = 34, StoneRows = 9, StoneColumnFirst = 300, StoneColumnStep = 59; // rows 34-42 are evenly lit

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
    public static byte[] Build(ReadOnlySpan<byte> statusTex, ReadOnlySpan<byte> itemTex, ReadOnlySpan<byte> templateTex,
        ReadOnlySpan<byte> re0Background = default)
    {
        var (status, statusW, statusH) = DecodeYCoCg(statusTex, "the status atlas");
        var (item, itemW, itemH) = DecodeYCoCg(itemTex, "sub_item");
        if (statusW != Width || statusH != Height)
            throw new InvalidDataException($"RE1HD's status atlas is {statusW}x{statusH}, not {Width}x{Height}.");
        if (itemW != 128 || itemH != 128)
            throw new InvalidDataException($"RE1HD's sub_item is {itemW}x{itemH}, not 128x128.");
        var image = status; // opaque (DecodeYCoCg gives alpha 255)
        Copy(item, itemW, (0, 0, itemW, itemH), image, ItemTarget, opaque: false);
        Copy(status, statusW, Title, image, (Title.X, Title.Y), opaque: false);
        Brighten(image, Title);
        Copy(status, statusW, Gradient, image, (Gradient.X, Gradient.Y), opaque: false);
        if (!re0Background.IsEmpty)
            CopyFrameStrip(re0Background, image);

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

    /// <summary>
    /// The texture from RE1HD's two sub screen archives, the template from its map archive and, if given,
    /// RE0's inventory archive (<see cref="Re0Arc"/>) for the frame strip.
    /// </summary>
    public static byte[] Build(ArcFile statusArc, ArcFile itemArc, ReadOnlySpan<byte> templateTex, ArcFile? re0Arc = null) =>
        Build(
            GetData(statusArc, StatusTexture, ItemBoxList.TextureType),
            GetData(itemArc, ItemTexture, ItemBoxList.TextureType),
            templateTex,
            re0Arc != null ? GetData(re0Arc, Re0Background, ItemBoxList.TextureType) : default);

    private static void CopyStonePatch(byte[] source, int width, int height, byte[] image)
    {
        var (tx, ty, tw, th) = StonePatchTarget;
        for (var y = 0; y < th; y++)
        {
            var band = y / StoneRows;
            var row = y % StoneRows;
            var sy = StoneRowFirst + (band % 2 == 0 ? row : StoneRows - 1 - row);
            var sx = StoneColumnFirst + band * StoneColumnStep;
            if (sx + tw > width || sy >= height)
                throw new InvalidDataException($"RE0's inventory background is {width}x{height}, too small.");
            for (var x = 0; x < tw; x++)
            {
                var s = (sy * width + sx + x) * 4;
                var t = ((ty + y) * Width + tx + x) * 4;
                image[t] = source[s];
                image[t + 1] = source[s + 1];
                image[t + 2] = source[s + 2];
                image[t + 3] = 255;
            }
        }
    }

    /// <summary>
    /// Stretches a rectangle's brightness (and alpha): RE1HD's title art is mid grey, which drawn as it is looks
    /// dim and soft.
    /// </summary>
    private static void Brighten(byte[] image, (int X, int Y, int W, int H) rect)
    {
        // Its 95th percentile brightness (its strokes) to 230; the brightest texels clip.
        var values = new List<int>(rect.W * rect.H);
        for (var y = rect.Y; y < rect.Y + rect.H; y++)
            for (var x = rect.X; x < rect.X + rect.W; x++)
                values.Add(image[(y * Width + x) * 4 + 3]);
        values.Sort();
        var p95 = Math.Max(1, values[values.Count * 95 / 100]);
        for (var y = rect.Y; y < rect.Y + rect.H; y++)
        {
            for (var x = rect.X; x < rect.X + rect.W; x++)
            {
                var t = (y * Width + x) * 4;
                for (var k = 0; k < 4; k++)
                    image[t + k] = (byte)Math.Min(255, image[t + k] * 230 / p95);
            }
        }
    }

    /// <summary>RE0's background's frame strip, resampled (bilinear) into <see cref="FrameStripTarget"/>, opaque.</summary>
    private static void CopyFrameStrip(ReadOnlySpan<byte> background, byte[] image)
    {
        var (width, height) = CheckTex(background, "RE0's inventory background");
        if (background[TexFormatOffset] != Dxt5Format)
            throw new InvalidDataException($"RE0's inventory background is not DXT5 (format 0x{background[TexFormatOffset]:X2}).");
        var (sx, sy, sw, sh) = FrameStripSource;
        if (width < sx + sw || height < sy + sh)
            throw new InvalidDataException($"RE0's inventory background is {width}x{height}, too small.");
        var offset = (int)ReadUInt(background, TexDataOffset);
        if (offset < TexHeaderSize || background.Length - offset < width * height)
            throw new InvalidDataException("RE0's inventory background is shorter than its size.");
        var source = Dxt5.Decode(background[offset..], width, height);
        if (width < BezelSource.X + BezelSource.W || height < BezelSource.Y + BezelSource.H)
            throw new InvalidDataException($"RE0's inventory background is {width}x{height}, too small.");
        Copy(source, width, BezelSource, image, BezelTarget, opaque: true);
        CopyStonePatch(source, width, height, image);
        var (tx, ty, tw, th) = FrameStripTarget;
        for (var y = 0; y < th; y++)
        {
            var fy = sy + (y + 0.5f) * sh / th - 0.5f;
            var y0 = Math.Clamp((int)MathF.Floor(fy), 0, height - 1);
            var y1 = Math.Min(y0 + 1, height - 1);
            var wy = Math.Clamp(fy - y0, 0f, 1f);
            for (var x = 0; x < tw; x++)
            {
                var fx = sx + (x + 0.5f) * sw / tw - 0.5f;
                var x0 = Math.Clamp((int)MathF.Floor(fx), 0, width - 1);
                var x1 = Math.Min(x0 + 1, width - 1);
                var wx = Math.Clamp(fx - x0, 0f, 1f);
                var t = ((ty + y) * Width + tx + x) * 4;
                for (var k = 0; k < 3; k++)
                {
                    float Sample(int px, int py) => source[(py * width + px) * 4 + k];
                    var top = Sample(x0, y0) * (1 - wx) + Sample(x1, y0) * wx;
                    var bottom = Sample(x0, y1) * (1 - wx) + Sample(x1, y1) * wx;
                    image[t + k] = (byte)Math.Clamp((int)(top * (1 - wy) + bottom * wy + 0.5f), 0, 255);
                }
                image[t + 3] = 255;
            }
        }
    }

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
