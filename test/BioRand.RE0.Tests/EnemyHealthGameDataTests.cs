using System.Buffers.Binary;
using System.IO.Compression;
using System.Security.Cryptography;
using System.Text;
using IntelOrca.Biohazard.BioRand.RE0.Mod;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

[Trait("Category", "GameData")]
public sealed class EnemyHealthGameDataTests
{
    [GameDataFact]
    public void EmbeddedExpectedBytes_MatchRe0HdExeByteForByte()
    {
        var exePath = Path.Combine(GameData.RequiredDirectory, "re0hd.exe");
        Assert.True(File.Exists(exePath), $"Missing executable at {exePath}");
        var exe = File.ReadAllBytes(exePath);
        var pe = PeImage.Parse(exe);

        Assert.Equal(0x00400000u, pe.ImageBase);

        // Verify the Jan 28 2025 build string in .rdata.
        var rdata = pe.ReadSectionBytes(".rdata");
        var buildString = Encoding.ASCII.GetBytes("MasterRelease Jan 28 2025 16:45:59\0");
        Assert.True(rdata.AsSpan().IndexOf(buildString) >= 0, "Expected Jan 28 2025 build string in .rdata.");

        // Verify Enemy_Life_tbl pointer table (.data 0x00D79E78) and every embedded target row.
        for (var i = 0; i < EnemyHealthTargets.All.Length; i++)
        {
            var target = EnemyHealthTargets.All[i];
            var ptr = pe.ReadUInt32(EnemyHealthTargets.EnemyLifeTablePointerAddress + (uint)(target.EmTblNo * 4));
            Assert.Equal(target.TableAddress, ptr);

            var actualBytes = pe.ReadBytes(target.TableAddress, target.ByteSize);
            Assert.Equal(target.GetExpectedBytes(), actualBytes);
        }

        // Verify shared pointer aliases documented for non-overlap enforcement.
        Assert.Equal(
            pe.ReadUInt32(EnemyHealthTargets.EnemyLifeTablePointerAddress + 8u * 4u),
            pe.ReadUInt32(EnemyHealthTargets.EnemyLifeTablePointerAddress + 9u * 4u));
        var leechPtr = pe.ReadUInt32(EnemyHealthTargets.EnemyLifeTablePointerAddress + 18u * 4u);
        Assert.Equal(leechPtr, pe.ReadUInt32(EnemyHealthTargets.EnemyLifeTablePointerAddress + 19u * 4u));
        Assert.Equal(leechPtr, pe.ReadUInt32(EnemyHealthTargets.EnemyLifeTablePointerAddress + 20u * 4u));

        // Verify decrypted .text bytes at 0x0047570B (uEnemy37::init) using SteamStub 3.1 decryption in memory.
        var decryptedText = DecryptSteamStub31Text(pe);
        byte[] expectedOep = [0xE8, 0x54, 0xB8, 0x00, 0x00, 0xE9];
        var oepOffset = (int)(0x00C48248u - pe.TextBaseAddress);
        Assert.Equal(expectedOep, decryptedText.AsSpan(oepOffset, expectedOep.Length).ToArray());

        var patchOffset = (int)(EnemyHealthTargets.ProtoTyrantInitPatchAddress - pe.TextBaseAddress);
        var actualPatchBytes = decryptedText.AsSpan(patchOffset, EnemyHealthTargets.ProtoTyrantInitExpectedBytes.Length).ToArray();
        Assert.Equal(EnemyHealthTargets.ProtoTyrantInitExpectedBytes.ToArray(), actualPatchBytes);
    }

    [GameDataFact]
    public void Randomize_DefaultOmitsPatchesDat_CustomWritesValidPatchesDat()
    {
        var randomizer = new Re0Randomizer();
        var options = new Re0RandomizerOptions { GameInputPath = GameData.RequiredDirectory };

        var defaultOut = randomizer.Randomize(new RandomizerInput { Seed = 35825 }, options);
        using (var defaultZip = new ZipArchive(new MemoryStream(defaultOut.Assets[0].Data), ZipArchiveMode.Read))
        {
            Assert.Null(defaultZip.GetEntry(MemoryPatchFile.ModPath));
        }
        Assert.DoesNotContain("<h2>Health</h2>", Encoding.UTF8.GetString(defaultOut.Assets[1].Data));

        var customConfig = RandomizerConfiguration.FromJson("""
        {
            "health/enemy/random": true,
            "health/boss/random": true,
            "health/enemy/min/zombie": 60,
            "health/enemy/max/zombie": 140,
            "health/boss/min/proto-tyrant-1": 150,
            "health/boss/max/proto-tyrant-1": 250,
            "health/boss/min/proto-tyrant-2": 400,
            "health/boss/max/proto-tyrant-2": 600
        }
        """);
        var customOut = randomizer.Randomize(new RandomizerInput { Seed = 35825, Configuration = customConfig }, options);
        using var customZip = new ZipArchive(new MemoryStream(customOut.Assets[0].Data), ZipArchiveMode.Read);
        var patchEntry = customZip.GetEntry(MemoryPatchFile.ModPath);
        Assert.NotNull(patchEntry);

        using var patchStream = patchEntry.Open();
        var patches = MemoryPatchFile.Read(patchStream);
        Assert.Equal(19, patches.Length);

        var pe = PeImage.Parse(File.ReadAllBytes(Path.Combine(GameData.RequiredDirectory, "re0hd.exe")));
        var decryptedText = DecryptSteamStub31Text(pe);
        foreach (var patch in patches)
        {
            var actual = patch.Address == EnemyHealthTargets.ProtoTyrantInitPatchAddress
                ? decryptedText.AsSpan((int)(patch.Address - pe.TextBaseAddress), patch.Size).ToArray()
                : pe.ReadBytes(patch.Address, patch.Size);
            Assert.Equal(patch.ExpectedBytes.ToArray(), actual);
        }

        Assert.Contains("<h2>Health</h2>", Encoding.UTF8.GetString(customOut.Assets[1].Data));
        using var logReader = new StreamReader(customZip.GetEntry(Re0Randomizer.LogFileName)!.Open());
        Assert.Contains("Health", logReader.ReadToEnd());
    }

    private static byte[] DecryptSteamStub31Text(PeImage pe)
    {
        var entryFileOffset = pe.VirtualAddressToFileOffset(pe.ImageBase + pe.AddressOfEntryPoint);
        var rawHeader = pe.Data.AsSpan(entryFileOffset - 0xF0, 0xF0);
        var header = new byte[0xF0];

        var key = BinaryPrimitives.ReadUInt32LittleEndian(rawHeader);
        BinaryPrimitives.WriteUInt32LittleEndian(header, key);
        for (var i = 4; i < 0xF0; i += 4)
        {
            var cipher = BinaryPrimitives.ReadUInt32LittleEndian(rawHeader.Slice(i, 4));
            BinaryPrimitives.WriteUInt32LittleEndian(header.AsSpan(i, 4), cipher ^ key);
            key = cipher;
        }

        Assert.Equal(0xC0DEC0DFu, BinaryPrimitives.ReadUInt32LittleEndian(header.AsSpan(4, 4)));

        var codeSize = checked((int)BinaryPrimitives.ReadUInt64LittleEndian(header.AsSpan(0x50, 8)));
        var aesKey = header.AsSpan(0x58, 32).ToArray();
        var encryptedIv = header.AsSpan(0x78, 16).ToArray();
        var stolenBytes = header.AsSpan(0x88, 16);

        using var aes = Aes.Create();
        aes.KeySize = 256;
        aes.Key = aesKey;
        aes.Padding = PaddingMode.None;

        var iv = aes.DecryptEcb(encryptedIv, PaddingMode.None);
        var textSection = pe.GetSection(".text");
        var encryptedBlob = new byte[16 + codeSize];
        stolenBytes.CopyTo(encryptedBlob);
        pe.Data.AsSpan((int)textSection.PointerToRawData, codeSize).CopyTo(encryptedBlob.AsSpan(16));

        var decryptedBlob = aes.DecryptCbc(encryptedBlob, iv, PaddingMode.None);
        return decryptedBlob.AsSpan(0, codeSize).ToArray();
    }

    private readonly record struct PeSection(string Name, uint VirtualAddress, uint VirtualSize, uint PointerToRawData, uint SizeOfRawData);

    private sealed class PeImage
    {
        public byte[] Data { get; }
        public uint ImageBase { get; }
        public uint AddressOfEntryPoint { get; }
        public IReadOnlyList<PeSection> Sections { get; }
        public uint TextBaseAddress => ImageBase + GetSection(".text").VirtualAddress;

        private PeImage(byte[] data, uint imageBase, uint addressOfEntryPoint, PeSection[] sections)
        {
            Data = data;
            ImageBase = imageBase;
            AddressOfEntryPoint = addressOfEntryPoint;
            Sections = sections;
        }

        public static PeImage Parse(byte[] data)
        {
            var span = data.AsSpan();
            Assert.Equal((ushort)0x5A4D, BinaryPrimitives.ReadUInt16LittleEndian(span));
            var lfanew = BinaryPrimitives.ReadInt32LittleEndian(span.Slice(0x3C, 4));
            Assert.Equal(0x00004550u, BinaryPrimitives.ReadUInt32LittleEndian(span.Slice(lfanew, 4)));

            var sectionCount = BinaryPrimitives.ReadUInt16LittleEndian(span.Slice(lfanew + 6, 2));
            var optHeaderSize = BinaryPrimitives.ReadUInt16LittleEndian(span.Slice(lfanew + 20, 2));
            var optOffset = lfanew + 24;
            Assert.Equal((ushort)0x010B, BinaryPrimitives.ReadUInt16LittleEndian(span.Slice(optOffset, 2)));

            var entryPoint = BinaryPrimitives.ReadUInt32LittleEndian(span.Slice(optOffset + 16, 4));
            var imageBase = BinaryPrimitives.ReadUInt32LittleEndian(span.Slice(optOffset + 28, 4));

            var sectionsOffset = optOffset + optHeaderSize;
            var sections = new PeSection[sectionCount];
            for (var i = 0; i < sectionCount; i++)
            {
                var off = sectionsOffset + i * 40;
                var name = Encoding.ASCII.GetString(span.Slice(off, 8)).TrimEnd('\0');
                var virtualSize = BinaryPrimitives.ReadUInt32LittleEndian(span.Slice(off + 8, 4));
                var virtualAddress = BinaryPrimitives.ReadUInt32LittleEndian(span.Slice(off + 12, 4));
                var sizeOfRawData = BinaryPrimitives.ReadUInt32LittleEndian(span.Slice(off + 16, 4));
                var pointerToRawData = BinaryPrimitives.ReadUInt32LittleEndian(span.Slice(off + 20, 4));
                sections[i] = new PeSection(name, virtualAddress, virtualSize, pointerToRawData, sizeOfRawData);
            }

            return new PeImage(data, imageBase, entryPoint, sections);
        }

        public PeSection GetSection(string name) =>
            Sections.Single(s => string.Equals(s.Name, name, StringComparison.Ordinal));

        public byte[] ReadSectionBytes(string name)
        {
            var sec = GetSection(name);
            return Data.AsSpan((int)sec.PointerToRawData, (int)sec.SizeOfRawData).ToArray();
        }

        public int VirtualAddressToFileOffset(uint va)
        {
            var rva = va - ImageBase;
            foreach (var sec in Sections)
            {
                var span = Math.Max(sec.VirtualSize, sec.SizeOfRawData);
                if (rva >= sec.VirtualAddress && rva < sec.VirtualAddress + span)
                    return checked((int)(sec.PointerToRawData + (rva - sec.VirtualAddress)));
            }
            throw new InvalidOperationException($"VA 0x{va:X8} not in any PE section.");
        }

        public byte[] ReadBytes(uint va, int count) =>
            Data.AsSpan(VirtualAddressToFileOffset(va), count).ToArray();

        public uint ReadUInt32(uint va) =>
            BinaryPrimitives.ReadUInt32LittleEndian(Data.AsSpan(VirtualAddressToFileOffset(va), 4));
    }
}
