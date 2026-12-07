using System.Buffers.Binary;
using System.Collections.Immutable;

namespace IntelOrca.Biohazard.BioRand.RE0.Mod;

/// <summary>
/// Binary reader and writer for <c>biorand/patches.dat</c>.
/// </summary>
public static class MemoryPatchFile
{
    public const string FileName = "patches.dat";
    public const string ModPath = $"{ModBuilder.OverlayDirectory}/{FileName}";

    public static ReadOnlySpan<byte> Magic => "BRPT"u8;
    public const uint FormatVersion = 1;

    public const int HeaderSize = 16;
    public const int EntryHeaderSize = 12;
    public const int MaxFileSize = 16 * 1024 * 1024;
    public const int MaxPatchSize = 1 * 1024 * 1024;
    public const int MaxPatchCount = 65536;

    public static byte[] Write(IEnumerable<MemoryPatch> patches)
    {
        ArgumentNullException.ThrowIfNull(patches);

        var list = new List<MemoryPatch>();
        long totalSize = HeaderSize;
        foreach (var patch in patches)
        {
            if (patch is null)
                throw new ArgumentException("Patch collection cannot contain null entries.", nameof(patches));
            if (list.Count >= MaxPatchCount)
                throw new InvalidOperationException($"Patch count cannot exceed {MaxPatchCount}.");

            list.Add(patch);
            long payloadSize = (long)patch.Size * 2;
            totalSize += EntryHeaderSize + payloadSize;
            if (totalSize > MaxFileSize)
                throw new InvalidOperationException($"Patch file cannot exceed {MaxFileSize} bytes.");
        }

        if (FindOverlapError(list) is { } overlapError)
            throw new InvalidOperationException(overlapError);

        var output = new byte[totalSize];
        var span = output.AsSpan();
        Magic.CopyTo(span);
        BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(4, 4), FormatVersion);
        BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(8, 4), 0);
        BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(12, 4), (uint)list.Count);

        var offset = HeaderSize;
        foreach (var patch in list)
        {
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(offset, 4), patch.Address);
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(offset + 4, 4), (uint)patch.Size);
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(offset + 8, 4), 0u);
            offset += EntryHeaderSize;

            patch.Bytes.AsSpan().CopyTo(span.Slice(offset, patch.Size));
            offset += patch.Size;

            patch.ExpectedBytes.AsSpan().CopyTo(span.Slice(offset, patch.Size));
            offset += patch.Size;
        }

        return output;
    }

    public static void Write(Stream stream, IEnumerable<MemoryPatch> patches)
    {
        ArgumentNullException.ThrowIfNull(stream);
        stream.Write(Write(patches));
    }

    public static ImmutableArray<MemoryPatch> Read(ReadOnlySpan<byte> data)
    {
        if (data.Length < HeaderSize)
            throw new InvalidDataException("Patch file is smaller than the 16-byte header.");
        if (data.Length > MaxFileSize)
            throw new InvalidDataException($"Patch file exceeds maximum size of {MaxFileSize} bytes.");
        if (!data[..4].SequenceEqual(Magic))
            throw new InvalidDataException("Invalid patch file magic (expected BRPT).");

        var version = BinaryPrimitives.ReadUInt32LittleEndian(data.Slice(4, 4));
        if (version != FormatVersion)
            throw new InvalidDataException($"Unsupported patch file version {version}.");

        var headerFlags = BinaryPrimitives.ReadUInt32LittleEndian(data.Slice(8, 4));
        if (headerFlags != 0)
            throw new InvalidDataException($"Unsupported non-zero patch file header flags 0x{headerFlags:X8}.");

        var patchCount = BinaryPrimitives.ReadUInt32LittleEndian(data.Slice(12, 4));
        if (patchCount > MaxPatchCount)
            throw new InvalidDataException($"Patch count {patchCount} exceeds maximum {MaxPatchCount}.");

        var capacity = (int)Math.Min(patchCount, (uint)((data.Length - HeaderSize) / EntryHeaderSize));
        var builder = ImmutableArray.CreateBuilder<MemoryPatch>(capacity);

        var offset = HeaderSize;
        for (var i = 0u; i < patchCount; i++)
        {
            if (data.Length - offset < EntryHeaderSize)
                throw new InvalidDataException($"Patch {i}: truncated entry header.");

            var address = BinaryPrimitives.ReadUInt32LittleEndian(data.Slice(offset, 4));
            var size = BinaryPrimitives.ReadUInt32LittleEndian(data.Slice(offset + 4, 4));
            var flags = BinaryPrimitives.ReadUInt32LittleEndian(data.Slice(offset + 8, 4));
            offset += EntryHeaderSize;

            if (size == 0)
                throw new InvalidDataException($"Patch {i}: patch size cannot be zero.");
            if (size > MaxPatchSize)
                throw new InvalidDataException($"Patch {i}: size {size} exceeds maximum {MaxPatchSize}.");
            if ((ulong)address + size > uint.MaxValue + 1UL)
                throw new InvalidDataException($"Patch {i}: address 0x{address:X8} + {size} overflows 32-bit address space.");
            if (flags != 0)
                throw new InvalidDataException($"Patch {i}: unsupported non-zero entry flags 0x{flags:X8}.");

            var payloadSize = (int)size * 2;
            if (data.Length - offset < payloadSize)
                throw new InvalidDataException($"Patch {i}: truncated patch byte payload.");

            var bytes = data.Slice(offset, (int)size);
            var expected = data.Slice(offset + (int)size, (int)size);
            builder.Add(new MemoryPatch(address, bytes, expected));
            offset += payloadSize;
        }

        if (offset != data.Length)
            throw new InvalidDataException($"Unexpected {data.Length - offset} trailing bytes after last patch entry.");

        if (FindOverlapError(builder) is { } overlapError)
            throw new InvalidDataException(overlapError);

        return builder.MoveToImmutable();
    }

    public static ImmutableArray<MemoryPatch> Read(Stream stream)
    {
        ArgumentNullException.ThrowIfNull(stream);

        using var ms = new MemoryStream();
        var buffer = new byte[81920];
        while (true)
        {
            var remaining = MaxFileSize + 1 - (int)ms.Length;
            if (remaining <= 0)
                throw new InvalidDataException($"Patch file exceeds maximum size of {MaxFileSize} bytes.");

            var read = stream.Read(buffer, 0, Math.Min(buffer.Length, remaining));
            if (read == 0)
                break;
            ms.Write(buffer, 0, read);
        }

        return Read(ms.GetBuffer().AsSpan(0, (int)ms.Length));
    }

    private static string? FindOverlapError(IReadOnlyList<MemoryPatch> patches)
    {
        if (patches.Count < 2)
            return null;

        var ranges = new (ulong Start, ulong End)[patches.Count];
        for (var i = 0; i < patches.Count; i++)
            ranges[i] = (patches[i].Address, (ulong)patches[i].Address + (ulong)patches[i].Size);
        Array.Sort(ranges, static (a, b) => a.Start != b.Start ? a.Start.CompareTo(b.Start) : a.End.CompareTo(b.End));

        for (var i = 1; i < ranges.Length; i++)
        {
            if (ranges[i].Start < ranges[i - 1].End)
            {
                return $"Overlapping memory patches at 0x{ranges[i - 1].Start:X8}..0x{ranges[i - 1].End:X8} " +
                       $"and 0x{ranges[i].Start:X8}..0x{ranges[i].End:X8}.";
            }
        }

        return null;
    }
}
