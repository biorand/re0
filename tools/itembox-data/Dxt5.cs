namespace IntelOrca.Biohazard.BioRand.RE0.ItemBox;

/// <summary>
/// DXT5 (BC3) blocks to and from RGBA bytes, for the item box sheet (<see cref="ItemBoxSheet"/>). Images
/// are whole blocks: width and height multiples of 4. The encoder is simple and deterministic: each
/// block's colours and alphas span their bounding range.
/// </summary>
internal static class Dxt5
{
    private const int BlockSize = 16;

    /// <summary>Row-major blocks of a <paramref name="width"/> by <paramref name="height"/> image to RGBA bytes.</summary>
    public static byte[] Decode(ReadOnlySpan<byte> blocks, int width, int height)
    {
        CheckSize(width, height);
        if (blocks.Length < width * height)
            throw new InvalidDataException($"A {width}x{height} DXT5 image needs {width * height} bytes, not {blocks.Length}.");
        var rgba = new byte[width * height * 4];
        Span<byte> alphas = stackalloc byte[8];
        Span<int> colours = stackalloc int[12];
        var block = 0;
        for (var by = 0; by < height; by += 4)
        {
            for (var bx = 0; bx < width; bx += 4, block += BlockSize)
            {
                var b = blocks.Slice(block, BlockSize);
                AlphaPalette(b[0], b[1], alphas);
                ulong alphaBits = 0;
                for (var i = 0; i < 6; i++)
                    alphaBits |= (ulong)b[2 + i] << (8 * i);
                var c0 = b[8] | (b[9] << 8);
                var c1 = b[10] | (b[11] << 8);
                ColourPalette(c0, c1, colours);
                var colourBits = (uint)(b[12] | (b[13] << 8) | (b[14] << 16) | (b[15] << 24));
                for (var i = 0; i < 16; i++)
                {
                    var o = ((by + i / 4) * width + bx + i % 4) * 4;
                    var c = (int)((colourBits >> (2 * i)) & 3) * 3;
                    rgba[o] = (byte)colours[c];
                    rgba[o + 1] = (byte)colours[c + 1];
                    rgba[o + 2] = (byte)colours[c + 2];
                    rgba[o + 3] = alphas[(int)((alphaBits >> (3 * i)) & 7)];
                }
            }
        }
        return rgba;
    }

    /// <summary>RGBA bytes to row-major DXT5 blocks.</summary>
    public static byte[] Encode(ReadOnlySpan<byte> rgba, int width, int height)
    {
        CheckSize(width, height);
        if (rgba.Length != width * height * 4)
            throw new ArgumentException($"A {width}x{height} image has {width * height * 4} RGBA bytes, not {rgba.Length}.", nameof(rgba));
        var result = new byte[width * height];
        Span<byte> alphas = stackalloc byte[8];
        Span<int> colours = stackalloc int[12];
        Span<int> pixels = stackalloc int[64];
        var block = 0;
        for (var by = 0; by < height; by += 4)
        {
            for (var bx = 0; bx < width; bx += 4, block += BlockSize)
            {
                for (var i = 0; i < 16; i++)
                {
                    var o = ((by + i / 4) * width + bx + i % 4) * 4;
                    for (var k = 0; k < 4; k++)
                        pixels[i * 4 + k] = rgba[o + k];
                }
                EncodeBlock(pixels, result.AsSpan(block, BlockSize), alphas, colours);
            }
        }
        return result;
    }

    private static void EncodeBlock(ReadOnlySpan<int> pixels, Span<byte> output, Span<byte> alphas, Span<int> colours)
    {
        // Alpha: the 8-value mode (a0 > a1), or all index 0 when the block's alpha is flat.
        int a0 = 0, a1 = 255;
        for (var i = 0; i < 16; i++)
        {
            a0 = Math.Max(a0, pixels[i * 4 + 3]);
            a1 = Math.Min(a1, pixels[i * 4 + 3]);
        }
        output[0] = (byte)a0;
        output[1] = (byte)a1;
        ulong alphaBits = 0;
        if (a0 != a1)
        {
            AlphaPalette((byte)a0, (byte)a1, alphas);
            for (var i = 0; i < 16; i++)
                alphaBits |= (ulong)Nearest(alphas, pixels[i * 4 + 3]) << (3 * i);
        }
        for (var i = 0; i < 6; i++)
            output[2 + i] = (byte)(alphaBits >> (8 * i));

        // Colour: two corners of the block's bounding box as the endpoints, c0 > c1 (the four-colour
        // mode). The corners are on the diagonal the colours run along: a channel that falls as the
        // widest channel rises has its ends swapped.
        Span<int> lo = [255, 255, 255];
        Span<int> hi = [0, 0, 0];
        Span<int> mean = [0, 0, 0];
        for (var i = 0; i < 16; i++)
        {
            for (var k = 0; k < 3; k++)
            {
                lo[k] = Math.Min(lo[k], pixels[i * 4 + k]);
                hi[k] = Math.Max(hi[k], pixels[i * 4 + k]);
                mean[k] += pixels[i * 4 + k];
            }
        }
        var main = 0;
        for (var k = 1; k < 3; k++)
        {
            if (hi[k] - lo[k] > hi[main] - lo[main])
                main = k;
        }
        for (var k = 0; k < 3; k++)
        {
            if (k == main)
                continue;
            var covariance = 0;
            for (var i = 0; i < 16; i++)
                covariance += (pixels[i * 4 + main] * 16 - mean[main]) * (pixels[i * 4 + k] * 16 - mean[k]);
            if (covariance < 0)
                (lo[k], hi[k]) = (hi[k], lo[k]);
        }
        var c0 = To565(hi);
        var c1 = To565(lo);
        if (c0 < c1)
            (c0, c1) = (c1, c0);
        output[8] = (byte)c0;
        output[9] = (byte)(c0 >> 8);
        output[10] = (byte)c1;
        output[11] = (byte)(c1 >> 8);
        uint colourBits = 0;
        if (c0 != c1)
        {
            ColourPalette(c0, c1, colours);
            for (var i = 0; i < 16; i++)
            {
                int best = 0, bestDistance = int.MaxValue;
                for (var c = 0; c < 4; c++)
                {
                    var distance = 0;
                    for (var k = 0; k < 3; k++)
                    {
                        var d = pixels[i * 4 + k] - colours[c * 3 + k];
                        distance += d * d;
                    }
                    if (distance < bestDistance)
                    {
                        best = c;
                        bestDistance = distance;
                    }
                }
                colourBits |= (uint)best << (2 * i);
            }
        }
        for (var i = 0; i < 4; i++)
            output[12 + i] = (byte)(colourBits >> (8 * i));
    }

    private static int Nearest(ReadOnlySpan<byte> palette, int value)
    {
        int best = 0, bestDistance = int.MaxValue;
        for (var i = 0; i < palette.Length; i++)
        {
            var distance = Math.Abs(palette[i] - value);
            if (distance < bestDistance)
            {
                best = i;
                bestDistance = distance;
            }
        }
        return best;
    }

    private static void AlphaPalette(byte a0, byte a1, Span<byte> palette)
    {
        palette[0] = a0;
        palette[1] = a1;
        if (a0 > a1)
        {
            for (var i = 1; i < 7; i++)
                palette[1 + i] = (byte)(((7 - i) * a0 + i * a1) / 7);
        }
        else
        {
            for (var i = 1; i < 5; i++)
                palette[1 + i] = (byte)(((5 - i) * a0 + i * a1) / 5);
            palette[6] = 0;
            palette[7] = 255;
        }
    }

    /// <summary>The four colours (r, g, b each) of a block; DXT5 always uses the four-colour mode.</summary>
    private static void ColourPalette(int c0, int c1, Span<int> palette)
    {
        From565(c0, palette[..3]);
        From565(c1, palette.Slice(3, 3));
        for (var k = 0; k < 3; k++)
        {
            palette[6 + k] = (2 * palette[k] + palette[3 + k]) / 3;
            palette[9 + k] = (palette[k] + 2 * palette[3 + k]) / 3;
        }
    }

    private static int To565(ReadOnlySpan<int> rgb) =>
        ((rgb[0] * 31 + 127) / 255 << 11) | ((rgb[1] * 63 + 127) / 255 << 5) | ((rgb[2] * 31 + 127) / 255);

    private static void From565(int c, Span<int> rgb)
    {
        rgb[0] = ((c >> 11) & 31) * 255 / 31;
        rgb[1] = ((c >> 5) & 63) * 255 / 63;
        rgb[2] = (c & 31) * 255 / 31;
    }

    private static void CheckSize(int width, int height)
    {
        if (width <= 0 || height <= 0 || width % 4 != 0 || height % 4 != 0)
            throw new ArgumentException($"A DXT5 image is whole blocks: {width}x{height} is not.");
    }
}
