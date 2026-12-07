using System.Collections.Immutable;

namespace IntelOrca.Biohazard.BioRand.RE0.Mod;

/// <summary>
/// A static memory patch to apply to <c>re0hd.exe</c> after SteamStub unpacks <c>.text</c>.
/// Addresses are 32-bit virtual addresses (Jan 28 2025 build, image base <c>0x00400000</c>, no ASLR).
/// Original <see cref="ExpectedBytes"/> are mandatory so the loader never patches an unexpected exe layout.
/// </summary>
public sealed class MemoryPatch : IEquatable<MemoryPatch>
{
    public uint Address { get; }
    public ImmutableArray<byte> Bytes { get; }
    public ImmutableArray<byte> ExpectedBytes { get; }
    public string? Description { get; }

    public int Size => Bytes.Length;

    public MemoryPatch(uint address, ReadOnlySpan<byte> bytes, ReadOnlySpan<byte> expectedBytes, string? description = null)
    {
        ValidateRange(address, bytes);
        if (expectedBytes.Length != bytes.Length)
        {
            throw new ArgumentException(
                $"Expected bytes length ({expectedBytes.Length}) must match replacement bytes length ({bytes.Length}).",
                nameof(expectedBytes));
        }

        Address = address;
        Bytes = [.. bytes];
        ExpectedBytes = [.. expectedBytes];
        Description = description;
    }

    private static void ValidateRange(uint address, ReadOnlySpan<byte> bytes)
    {
        if (bytes.IsEmpty)
            throw new ArgumentException("Patch bytes cannot be empty.", nameof(bytes));
        if (bytes.Length > MemoryPatchFile.MaxPatchSize)
        {
            throw new ArgumentOutOfRangeException(
                nameof(bytes), bytes.Length, $"Patch size cannot exceed {MemoryPatchFile.MaxPatchSize} bytes.");
        }
        if ((ulong)address + (ulong)bytes.Length > uint.MaxValue + 1UL)
        {
            throw new ArgumentOutOfRangeException(
                nameof(address), address, $"Patch range 0x{address:X8} + {bytes.Length} overflows 32-bit address space.");
        }
    }

    /// <summary>
    /// Compares binary patch content (<see cref="Address"/>, <see cref="Bytes"/>, and
    /// <see cref="ExpectedBytes"/>). <see cref="Description"/> is not persisted in
    /// <c>patches.dat</c> and is excluded from equality.
    /// </summary>
    public bool Equals(MemoryPatch? other)
    {
        if (ReferenceEquals(this, other))
            return true;
        if (other is null || Address != other.Address)
            return false;
        return Bytes.AsSpan().SequenceEqual(other.Bytes.AsSpan())
            && ExpectedBytes.AsSpan().SequenceEqual(other.ExpectedBytes.AsSpan());
    }

    /// <inheritdoc />
    public override bool Equals(object? obj) => obj is MemoryPatch other && Equals(other);

    /// <inheritdoc />
    public override int GetHashCode()
    {
        var hc = new HashCode();
        hc.Add(Address);
        hc.AddBytes(Bytes.AsSpan());
        hc.AddBytes(ExpectedBytes.AsSpan());
        return hc.ToHashCode();
    }

    public override string ToString()
    {
        var summary = $"0x{Address:X8} ({Size} byte{(Size == 1 ? "" : "s")})";
        return Description is null ? summary : $"{summary} ({Description})";
    }
}
