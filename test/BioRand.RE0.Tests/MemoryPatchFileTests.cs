using System.Buffers.Binary;
using System.IO.Compression;
using IntelOrca.Biohazard.BioRand.RE0.Mod;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

public class MemoryPatchFileTests
{
    [Fact]
    public void Write_EncodesExactLittleEndianWireFormat()
    {
        var patches = new[]
        {
            new MemoryPatch(0x00410BB0u, [0x90, 0x90, 0x90], "nop"),
            new MemoryPatch(0x00610C60u, [0xB8, 0x01], [0x55, 0x8B], "guarded"),
        };

        var bytes = MemoryPatchFile.Write(patches);

        byte[] expected =
        [
            // Header: "BRPT", version=1, flags=0, patchCount=2
            (byte)'B', (byte)'R', (byte)'P', (byte)'T',
            0x01, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00,
            0x02, 0x00, 0x00, 0x00,

            // Entry 0: address=0x00410BB0, size=3, flags=0, bytes=[90 90 90]
            0xB0, 0x0B, 0x41, 0x00,
            0x03, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00,
            0x90, 0x90, 0x90,

            // Entry 1: address=0x00610C60, size=2, flags=1, bytes=[B8 01], expected=[55 8B]
            0x60, 0x0C, 0x61, 0x00,
            0x02, 0x00, 0x00, 0x00,
            0x01, 0x00, 0x00, 0x00,
            0xB8, 0x01,
            0x55, 0x8B,
        ];

        Assert.Equal(expected, bytes);
    }

    [Fact]
    public void WriteAndRead_RoundTripsEmptyAndMixedPatches()
    {
        var emptyData = MemoryPatchFile.Write([]);
        Assert.Equal(MemoryPatchFile.HeaderSize, emptyData.Length);
        Assert.Empty(MemoryPatchFile.Read(emptyData));

        var patches = new[]
        {
            new MemoryPatch(0x00401000u, [0xEB, 0x10]),
            new MemoryPatch(0x00401002u, [0x01, 0x02, 0x03, 0x04], [0xAA, 0xBB, 0xCC, 0xDD]),
            new MemoryPatch(0xFFFFFFFEu, [0xCC, 0xCC]),
        };

        var data = MemoryPatchFile.Write(patches);
        var roundTripped = MemoryPatchFile.Read(data);
        Assert.Equal(patches, roundTripped);

        // Stream overload produces identical output and parses back identically.
        using var ms = new MemoryStream();
        MemoryPatchFile.Write(ms, patches);
        Assert.Equal(data, ms.ToArray());

        ms.Position = 0;
        Assert.Equal(patches, MemoryPatchFile.Read(ms));
    }

    [Fact]
    public void Write_AllowsAdjacentNonOverlappingAndIsDeterministic()
    {
        var patches = new[]
        {
            new MemoryPatch(0x00401000u, [0x01, 0x02]),
            new MemoryPatch(0x00401002u, [0x03, 0x04]),
        };

        var a = MemoryPatchFile.Write(patches);
        var b = MemoryPatchFile.Write(patches);
        Assert.Equal(a, b);
        Assert.Equal(patches, MemoryPatchFile.Read(a));
    }

    [Fact]
    public void Constructor_RejectsInvalidArguments()
    {
        Assert.Throws<ArgumentException>(() => new MemoryPatch(0x00401000u, []));
        Assert.Throws<ArgumentOutOfRangeException>(() => new MemoryPatch(0x00401000u, new byte[MemoryPatchFile.MaxPatchSize + 1]));
        Assert.Throws<ArgumentOutOfRangeException>(() => new MemoryPatch(0xFFFFFFFCu, [1, 2, 3, 4, 5, 6, 7, 8]));
        Assert.Throws<ArgumentException>(() => new MemoryPatch(0x00401000u, [1, 2, 3], [1, 2]));
    }

    [Fact]
    public void Write_RejectsNullsAndOverlaps()
    {
        Assert.Throws<ArgumentNullException>(() => MemoryPatchFile.Write(null!));
        Assert.Throws<ArgumentException>(() => MemoryPatchFile.Write([null!]));

        // Identical start
        Assert.Throws<InvalidOperationException>(() => MemoryPatchFile.Write([
            new MemoryPatch(0x00401000u, [0x90, 0x90]),
            new MemoryPatch(0x00401000u, [0xCC]),
        ]));

        // Partial overlap regardless of input order
        Assert.Throws<InvalidOperationException>(() => MemoryPatchFile.Write([
            new MemoryPatch(0x00401003u, [0x90, 0x90]),
            new MemoryPatch(0x00401000u, [0x90, 0x90, 0x90, 0x90]),
        ]));

        // Contained range
        Assert.Throws<InvalidOperationException>(() => MemoryPatchFile.Write([
            new MemoryPatch(0x00401000u, [1, 2, 3, 4, 5, 6]),
            new MemoryPatch(0x00401002u, [0x90]),
        ]));
    }

    [Fact]
    public void Write_RejectsTooManyPatchesAndOversizedFile()
    {
        var tooMany = Enumerable.Range(0, MemoryPatchFile.MaxPatchCount + 1)
            .Select(i => new MemoryPatch((uint)(0x00401000 + i), [0x90]));
        Assert.Throws<InvalidOperationException>(() => MemoryPatchFile.Write(tooMany));

        var maxChunk = new byte[MemoryPatchFile.MaxPatchSize];
        var oversized = Enumerable.Range(0, 17)
            .Select(i => new MemoryPatch((uint)(0x00401000 + i * MemoryPatchFile.MaxPatchSize), maxChunk));
        Assert.Throws<InvalidOperationException>(() => MemoryPatchFile.Write(oversized));
    }

    [Fact]
    public void Read_RejectsMalformedHeadersAndEntries()
    {
        Assert.Throws<InvalidDataException>(() => MemoryPatchFile.Read([]));
        Assert.Throws<InvalidDataException>(() => MemoryPatchFile.Read(new byte[15]));

        // Bad magic
        var badMagic = MemoryPatchFile.Write([]);
        badMagic[0] = (byte)'X';
        Assert.Throws<InvalidDataException>(() => MemoryPatchFile.Read(badMagic));

        // Unsupported version (0 and 2)
        foreach (var version in new uint[] { 0, 2 })
        {
            var badVersion = MemoryPatchFile.Write([]);
            BinaryPrimitives.WriteUInt32LittleEndian(badVersion.AsSpan(4, 4), version);
            Assert.Throws<InvalidDataException>(() => MemoryPatchFile.Read(badVersion));
        }

        // Non-zero header flags
        var badHeaderFlags = MemoryPatchFile.Write([]);
        BinaryPrimitives.WriteUInt32LittleEndian(badHeaderFlags.AsSpan(8, 4), 1);
        Assert.Throws<InvalidDataException>(() => MemoryPatchFile.Read(badHeaderFlags));

        // Patch count exceeds MaxPatchCount
        var tooMany = MemoryPatchFile.Write([]);
        BinaryPrimitives.WriteUInt32LittleEndian(tooMany.AsSpan(12, 4), MemoryPatchFile.MaxPatchCount + 1);
        Assert.Throws<InvalidDataException>(() => MemoryPatchFile.Read(tooMany));

        // Truncated entry header
        var basePatch = MemoryPatchFile.Write([new MemoryPatch(0x00401000u, [0x90, 0x90])]);
        Assert.Throws<InvalidDataException>(() => MemoryPatchFile.Read(basePatch.AsSpan(0, MemoryPatchFile.HeaderSize + 4)));

        // Zero-size patch
        var zeroSize = (byte[])basePatch.Clone();
        BinaryPrimitives.WriteUInt32LittleEndian(zeroSize.AsSpan(MemoryPatchFile.HeaderSize + 4, 4), 0);
        Assert.Throws<InvalidDataException>(() => MemoryPatchFile.Read(zeroSize));

        // Oversized patch entry
        var hugeSize = (byte[])basePatch.Clone();
        BinaryPrimitives.WriteUInt32LittleEndian(hugeSize.AsSpan(MemoryPatchFile.HeaderSize + 4, 4), MemoryPatchFile.MaxPatchSize + 1);
        Assert.Throws<InvalidDataException>(() => MemoryPatchFile.Read(hugeSize));

        // 32-bit address overflow
        var overflow = (byte[])basePatch.Clone();
        BinaryPrimitives.WriteUInt32LittleEndian(overflow.AsSpan(MemoryPatchFile.HeaderSize, 4), 0xFFFFFFFFu);
        Assert.Throws<InvalidDataException>(() => MemoryPatchFile.Read(overflow));

        // Unknown entry flags (0x2 and 0x80000000)
        foreach (var badFlag in new uint[] { 0x2u, 0x80000000u })
        {
            var badEntryFlags = (byte[])basePatch.Clone();
            BinaryPrimitives.WriteUInt32LittleEndian(badEntryFlags.AsSpan(MemoryPatchFile.HeaderSize + 8, 4), badFlag);
            Assert.Throws<InvalidDataException>(() => MemoryPatchFile.Read(badEntryFlags));
        }

        // Truncated replacement bytes
        Assert.Throws<InvalidDataException>(() => MemoryPatchFile.Read(basePatch.AsSpan(0, basePatch.Length - 1)));

        // Truncated expected bytes
        var guarded = MemoryPatchFile.Write([new MemoryPatch(0x00401000u, [0x90, 0x90], [0x55, 0x8B])]);
        Assert.Throws<InvalidDataException>(() => MemoryPatchFile.Read(guarded.AsSpan(0, guarded.Length - 1)));

        // Trailing bytes
        var trailing = new byte[basePatch.Length + 1];
        basePatch.CopyTo(trailing, 0);
        Assert.Throws<InvalidDataException>(() => MemoryPatchFile.Read(trailing));

        // Oversized span and stream
        Assert.Throws<InvalidDataException>(() => MemoryPatchFile.Read(new byte[MemoryPatchFile.MaxFileSize + 1]));
        using var hugeStream = new MemoryStream(new byte[MemoryPatchFile.MaxFileSize + 1]);
        Assert.Throws<InvalidDataException>(() => MemoryPatchFile.Read(hugeStream));
    }

    [Fact]
    public void WriteAndRead_AcceptsExactUpperLimitsAndRejectsNullStreams()
    {
        Assert.Throws<ArgumentNullException>(() => MemoryPatchFile.Write(null!, []));
        Assert.Throws<ArgumentNullException>(() => MemoryPatchFile.Read((Stream)null!));

        // Exact MaxPatchSize (1 MiB)
        var maxPayload = new byte[MemoryPatchFile.MaxPatchSize];
        maxPayload[0] = 0xAA;
        maxPayload[^1] = 0x55;
        var singleMax = new[] { new MemoryPatch(0x00401000u, maxPayload) };
        Assert.Equal(singleMax, MemoryPatchFile.Read(MemoryPatchFile.Write(singleMax)));

        // Exact MaxPatchCount (65536)
        var maxCountPatches = Enumerable.Range(0, MemoryPatchFile.MaxPatchCount)
            .Select(i => new MemoryPatch((uint)(0x00401000 + i), [(byte)(i & 0xFF)]))
            .ToArray();
        var serialized = MemoryPatchFile.Write(maxCountPatches);
        Assert.Equal(maxCountPatches, MemoryPatchFile.Read(serialized));
    }

    [Fact]
    public void MemoryPatch_ValueEqualityIgnoresDescription()
    {
        var a = new MemoryPatch(0x00401000u, [0x90, 0x90], [0x55, 0x8B], "first");
        var b = new MemoryPatch(0x00401000u, [0x90, 0x90], [0x55, 0x8B], "second");
        var c = new MemoryPatch(0x00401000u, [0x90, 0x90], "unconditional");
        var d = new MemoryPatch(0x00401004u, [0x90, 0x90], [0x55, 0x8B]);

        Assert.Equal(a, b);
        Assert.Equal(a.GetHashCode(), b.GetHashCode());
        Assert.NotEqual(a, c);
        Assert.NotEqual(a, d);
        Assert.Contains("0x00401000", a.ToString());
        Assert.Contains("guarded", a.ToString());
        Assert.Contains("first", a.ToString());
    }

    [LoaderFact]
    public void ModBuilder_WritesPatchesDatOnlyWhenPatchesPresent()
    {
        var emptyBuilder = new ModBuilder("unused");
        var emptyFiles = emptyBuilder.BuildFiles();
        Assert.DoesNotContain(MemoryPatchFile.ModPath, emptyFiles.Keys);

        var patches = new[]
        {
            new MemoryPatch(0x00410BB0u, [0x90], [0x55], "test patch"),
            new MemoryPatch(0x00610C60u, [0xC3]),
        };
        var builder = new ModBuilder("unused");
        builder.MemoryPatches.AddRange(patches);

        var files = builder.BuildFiles();
        Assert.True(files.TryGetValue(MemoryPatchFile.ModPath, out var raw));
        Assert.Equal(patches, MemoryPatchFile.Read(raw));

        var zipBytes = builder.BuildZip();
        using var archive = new ZipArchive(new MemoryStream(zipBytes), ZipArchiveMode.Read);
        var entry = archive.GetEntry(MemoryPatchFile.ModPath);
        Assert.NotNull(entry);
        using var entryStream = entry.Open();
        Assert.Equal(patches, MemoryPatchFile.Read(entryStream));
    }
}
