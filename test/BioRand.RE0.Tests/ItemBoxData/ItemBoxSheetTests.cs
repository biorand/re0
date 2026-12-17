using System.Buffers.Binary;
using IntelOrca.Biohazard.BioRand.RE0.ItemBox;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>The item box screen's sheet texture (biorand/re0#160) and its DXT5 codec.</summary>
public sealed class ItemBoxSheetTests
{
    [Fact]
    public void Dxt5_FlatBlocks_RoundTripExactly()
    {
        // Colours a 565 endpoint holds exactly, and any alpha.
        var rgba = new byte[8 * 4 * 4];
        for (var i = 0; i < 32; i++)
        {
            byte[] pixel = i % 8 < 4 ? [255, 0, 0, 17] : [0, 255, 255, 255];
            pixel.CopyTo(rgba, i * 4);
        }
        Assert.Equal(rgba, Dxt5.Decode(Dxt5.Encode(rgba, 8, 4), 8, 4));
    }

    [Fact]
    public void Dxt5_Gradient_RoundTripsClosely()
    {
        // A block's colours are interpolated between two endpoints: a gradient along one line in colour
        // space (as the sheet's browns are) comes back within the 565 endpoints' rounding and the thirds between them.
        const int W = 32, H = 16;
        var rgba = new byte[W * H * 4];
        for (var y = 0; y < H; y++)
        {
            for (var x = 0; x < W; x++)
            {
                var v = x * 4 + y * 8;
                byte[] pixel = [(byte)v, (byte)(v / 2 + 40), (byte)(255 - v), (byte)(x * 4 + y * 8)];
                pixel.CopyTo(rgba, (y * W + x) * 4);
            }
        }
        var decoded = Dxt5.Decode(Dxt5.Encode(rgba, W, H), W, H);
        for (var i = 0; i < rgba.Length; i++)
            Assert.True(Math.Abs(decoded[i] - rgba[i]) <= 12, $"{i / 4 % W},{i / 4 / W} ch{i % 4}: {decoded[i]} vs {rgba[i]}");
    }

    [Fact]
    public void Dxt5_RejectsPartialBlocks()
    {
        Assert.Throws<ArgumentException>(() => Dxt5.Encode(new byte[6 * 4 * 4], 6, 4));
        Assert.Throws<InvalidDataException>(() => Dxt5.Decode(new byte[8], 4, 4));
    }

    [Fact]
    public void Build_LaysOutTheSheetTitleAndRules_AsPlainDxt5()
    {
        // The atlas: grey 100, with the title's area 200. sub_item: black, with a white rule.
        var status = YCoCgTex(2048, 2048, (x, y) => x >= 1636 && x < 1796 && y >= 1296 && y < 1328 ? (byte)200 : (byte)100);
        var item = YCoCgTex(128, 128, (x, y) => y >= 100 && y < 108 ? (byte)255 : (byte)0);
        var template = Tex(64, 32, 0x2B, new byte[64 * 32]);
        template[4] = 0x9D; // kept

        // RE0's inventory background: plain DXT5, grey 150.
        var background = Tex(1280, 720, 0x18, Dxt5.Encode(Enumerable.Repeat(new byte[] { 150, 150, 150, 255 }, 1280 * 720).SelectMany(x => x).ToArray(), 1280, 720));

        var result = ItemBoxSheet.Build(status, item, template, background);

        Assert.Equal(0x14 + ItemBoxSheet.Width * ItemBoxSheet.Height, result.Length);
        Assert.Equal(template.AsSpan(0, 8).ToArray(), result.AsSpan(0, 8).ToArray());
        Assert.Equal(1u | (uint)ItemBoxSheet.Width << 6 | (uint)ItemBoxSheet.Height << 19, ReadUInt(result, 8));
        Assert.Equal(0x18, result[13]);
        Assert.Equal(0x14u, ReadUInt(result, 16));
        var image = Dxt5.Decode(result.AsSpan(0x14), ItemBoxSheet.Width, ItemBoxSheet.Height);
        AssertPixel(image, 10, 10, 100, 255);        // the atlas: opaque
        AssertPixel(image, 719, 511, 100, 255);
        AssertPixel(image, 1920 + 32, 1920 + 50, 0, 0);       // sub_item's black: transparent
        AssertPixel(image, 1920 + 32, 1920 + 103, 255, 255);  // its rule
        AssertPixel(image, 1700, 1310, 230, 230);    // the title: alpha is its brightness, stretched (its 95th percentile to 230)
        AssertPixel(image, 1000, 1600, 100, 100);    // the gradient's area too
        AssertPixel(image, 1500, 1520, 150, 255);    // RE0's frame strip: opaque
        AssertPixel(image, 1600, 1400, 150, 255);    // RE0's portrait bezel
    }

    [Fact]
    public void Build_RejectsOtherTextures()
    {
        var item = YCoCgTex(128, 128, (_, _) => 0);
        var template = Tex(64, 32, 0x2B, new byte[64 * 32]);
        var small = YCoCgTex(1024, 1024, (_, _) => 0);
        Assert.Throws<InvalidDataException>(() => ItemBoxSheet.Build(small, item, template));
        var plain = Tex(128, 128, 0x18, new byte[128 * 128]);
        var status = YCoCgTex(2048, 2048, (_, _) => 0);
        Assert.Throws<InvalidDataException>(() => ItemBoxSheet.Build(status, plain, template));
        Assert.Throws<InvalidDataException>(() => ItemBoxSheet.Build(status, item, new byte[8]));
        Assert.Throws<InvalidDataException>(() => ItemBoxSheet.Build(status, YCoCgTex(64, 64, (_, _) => 0), template));
    }

    [Fact]
    public void SetGuiTextureSize_ResizesTexture1Only()
    {
        const int Table = 0x200;
        var gui = new byte[Table + 3 * 0x40];
        WriteUInt(gui, 0x70, 3);
        WriteUInt(gui, 0xA4 + 17 * 4, Table);
        for (var i = 0; i < 3; i++)
        {
            WriteUInt(gui, Table + i * 0x40, (uint)i);
            WriteUInt(gui, Table + i * 0x40 + 12, 1024u << 16 | 2048);
        }
        var before = gui.ToArray();

        ItemBoxSheet.SetGuiTextureSize(gui);

        var entry = Table + 0x40;
        Assert.Equal((uint)ItemBoxSheet.Height << 16 | (uint)ItemBoxSheet.Width, ReadUInt(gui, entry + 12));
        Assert.Equal(1.0f / ItemBoxSheet.Width, BinaryPrimitives.ReadSingleLittleEndian(gui.AsSpan(entry + 32)));
        Assert.Equal(1.0f / ItemBoxSheet.Height, BinaryPrimitives.ReadSingleLittleEndian(gui.AsSpan(entry + 36)));
        for (var i = 0; i < gui.Length; i++)
        {
            if (i < entry || i >= entry + 0x40)
                Assert.Equal(before[i], gui[i]);
        }

        WriteUInt(gui, entry, 7); // no texture 1
        Assert.Throws<InvalidDataException>(() => ItemBoxSheet.SetGuiTextureSize(gui));
        WriteUInt(gui, 0x70, 4); // past the end
        Assert.Throws<InvalidDataException>(() => ItemBoxSheet.SetGuiTextureSize(gui));
    }

    /// <summary>A grey YCoCg texture (Co and Cg 0, scale 1) with luminance <paramref name="luma"/>.</summary>
    private static byte[] YCoCgTex(int width, int height, Func<int, int, byte> luma)
    {
        var rgba = new byte[width * height * 4];
        for (var y = 0; y < height; y++)
        {
            for (var x = 0; x < width; x++)
            {
                byte[] pixel = [128, 128, 0, luma(x, y)];
                pixel.CopyTo(rgba, (y * width + x) * 4);
            }
        }
        return Tex(width, height, 0x2B, Dxt5.Encode(rgba, width, height));
    }

    private static byte[] Tex(int width, int height, byte format, byte[] data)
    {
        var tex = new byte[0x14 + data.Length];
        "TEX\0"u8.CopyTo(tex);
        WriteUInt(tex, 8, 1u | (uint)width << 6 | (uint)height << 19);
        tex[12] = 1;
        tex[13] = format;
        WriteUInt(tex, 16, 0x14);
        data.CopyTo(tex, 0x14);
        return tex;
    }

    /// <summary>
    /// Within 12: the art goes through DXT5 twice (the test's YCoCg texture, then the sheet), and the test's
    /// 565 endpoints cannot hold Co and Cg 0.5 exactly (a grey's red and green come back 131 and 129).
    /// </summary>
    private static void AssertPixel(byte[] image, int x, int y, int grey, int alpha)
    {
        var o = (y * ItemBoxSheet.Width + x) * 4;
        for (var k = 0; k < 3; k++)
            Assert.InRange(image[o + k], Math.Max(0, grey - 12), Math.Min(255, grey + 12));
        Assert.InRange(image[o + 3], Math.Max(0, alpha - 12), Math.Min(255, alpha + 12));
    }

    private static uint ReadUInt(byte[] data, int offset) => BinaryPrimitives.ReadUInt32LittleEndian(data.AsSpan(offset));
    private static void WriteUInt(byte[] data, int offset, uint value) => BinaryPrimitives.WriteUInt32LittleEndian(data.AsSpan(offset), value);
}
