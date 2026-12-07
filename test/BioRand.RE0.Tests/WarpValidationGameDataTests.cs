using System.Buffers.Binary;
using System.Text;
using System.Text.RegularExpressions;
using IntelOrca.Biohazard.BioRand.RE0.Doors;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.Mt.Arc;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

public sealed class WarpValidationGameDataTests
{
    private const int TotalRoomCount = 0x163;
    private const uint SceneInfoTypeHash = 0x0B2FACE7u;
    private const uint MtArrayTypeHash = 0x71134D41u;
    private const uint SceneEntryTypeHash = 0x42890DA7u;
    private const uint BgChangeTableTypeHash = 0x405FF76Eu;

    private static readonly (string Code, int Base)[] AllStages =
    [
        ("tr", 0), ("sh", 36), ("dm", 86), ("ch", 99), ("bt", 132), ("pl", 141),
        ("dt", 175), ("ds", 205), ("dd", 231), ("dc", 239), ("dp", 274),
    ];

    private static string FindRepoRoot()
    {
        var dir = new DirectoryInfo(AppContext.BaseDirectory);
        while (dir is not null && !File.Exists(Path.Combine(dir.FullName, "biorand-re0.slnx")))
            dir = dir.Parent;
        return dir?.FullName ?? throw new InvalidOperationException("Could not locate repository root.");
    }

    private static string ReadWarpValidationHeader() =>
        File.ReadAllText(Path.Combine(FindRepoRoot(), "src", "loader", "src", "warp_validation.h"));

    private static string StripLineComments(string block) =>
        Regex.Replace(block, @"//[^\r\n]*", string.Empty);

    private static byte[] ParseLoaderEntryCounts()
    {
        var header = ReadWarpValidationHeader();
        var match = Regex.Match(
            header,
            @"kGameplayRoomEntryCounts\s*\[[^\]]*\]\s*=\s*\{(?<body>.*?)\};",
            RegexOptions.Singleline);
        Assert.True(match.Success, "Could not find kGameplayRoomEntryCounts in warp_validation.h");

        var body = StripLineComments(match.Groups["body"].Value);
        var values = Regex.Matches(body, @"\b\d+\b")
            .Select(m => byte.Parse(m.Value))
            .ToArray();
        Assert.Equal(RoomIds.GameplayRoomCount, values.Length);
        return values;
    }

    private static Dictionary<int, byte> ParseVariantMaxEntryOverrides()
    {
        var header = ReadWarpValidationHeader();
        var match = Regex.Match(
            header,
            @"kVariantMaxEntryOverrides\s*\[\s*\]\s*=\s*\{(?<body>.*?)\};",
            RegexOptions.Singleline);
        Assert.True(match.Success, "Could not find kVariantMaxEntryOverrides in warp_validation.h");

        var body = StripLineComments(match.Groups["body"].Value);
        var overrides = new Dictionary<int, byte>();
        foreach (Match pair in Regex.Matches(body, @"\{\s*(?<room>\d+)\s*,\s*(?<max>\d+)\s*\}"))
        {
            var room = int.Parse(pair.Groups["room"].Value);
            var max = byte.Parse(pair.Groups["max"].Value);
            overrides[room] = max;
        }
        return overrides;
    }

    private static string GetAnyRoomCode(int index)
    {
        for (var i = AllStages.Length - 1; i >= 0; i--)
        {
            if (index >= AllStages[i].Base)
                return $"{AllStages[i].Code}{index - AllStages[i].Base:x2}";
        }
        throw new ArgumentOutOfRangeException(nameof(index), index, null);
    }

    [Fact]
    public void LoaderEntryCountTable_MatchesEmbeddedDoorTable()
    {
        var counts = ParseLoaderEntryCounts();
        var overrides = ParseVariantMaxEntryOverrides();
        var doorTable = DoorTable.LoadEmbedded();

        foreach (var room in doorTable.Rooms)
        {
            Assert.Equal(room.EntryCount, counts[room.Index]);
            Assert.InRange(counts[room.Index], 1, 15);
        }

        Assert.NotEmpty(overrides);
        foreach (var (room, maxEntries) in overrides)
        {
            Assert.InRange(room, 0, RoomIds.GameplayRoomCount - 1);
            Assert.True(maxEntries > counts[room], $"Override for room {room} ({maxEntries}) should exceed base ({counts[room]}).");
            Assert.InRange(maxEntries, 1, 15);
        }
    }

    [Re0Fact]
    public void LoaderEntryCountTable_MatchesAllSceneBscnFilesAndBgChange()
    {
        var counts = ParseLoaderEntryCounts();
        var overrides = ParseVariantMaxEntryOverrides();

        var gameDir = Re0FactAttribute.GameDirectory!;
        var sceneDir = Path.Combine(gameDir, "nativePC", "arc", "scene");
        Assert.True(Directory.Exists(sceneDir), $"Missing scene directory: {sceneDir}");

        var actualCounts = new byte[TotalRoomCount];
        var matchedArcs = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

        for (var idx = 0; idx < TotalRoomCount; idx++)
        {
            var code = GetAnyRoomCode(idx);
            var arcFileName = $"{code}.arc";
            var arcPath = Path.Combine(sceneDir, arcFileName);
            if (!File.Exists(arcPath))
            {
                if (idx < RoomIds.GameplayRoomCount)
                    Assert.Equal(0, counts[idx]);
                continue;
            }

            matchedArcs.Add(arcFileName);
            var arc = new ArcFile(File.ReadAllBytes(arcPath));
            var bscnIndex = -1;
            for (var i = 0; i < arc.Count; i++)
            {
                if (arc[i].TypeHash == SceneInfoTypeHash)
                {
                    Assert.True(bscnIndex == -1, $"{arcFileName} contains multiple rSceneInfo entries");
                    bscnIndex = i;
                }
            }

            Assert.True(bscnIndex >= 0, $"{arcFileName} has no rSceneInfo (.bscn) entry");
            var bscn = arc.GetFileData(bscnIndex).Span;
            var entryCount = CountBscnEntries(bscn, arcFileName);
            Assert.InRange(entryCount, 1, 10);
            actualCounts[idx] = (byte)entryCount;

            if (idx < RoomIds.GameplayRoomCount)
                Assert.Equal(actualCounts[idx], counts[idx]);
            else
                Assert.Equal(1, actualCounts[idx]);
        }

        var diskArcs = Directory.GetFiles(sceneDir, "*.arc").Select(Path.GetFileName).ToHashSet(StringComparer.OrdinalIgnoreCase);
        Assert.True(diskArcs.SetEquals(matchedArcs), "Unmatched scene archives found on disk.");

        var residentArcPath = Path.Combine(gameDir, "nativePC", "arc", "game_systems", "resident.arc");
        Assert.True(File.Exists(residentArcPath), $"Missing resident.arc: {residentArcPath}");
        var residentArc = new ArcFile(File.ReadAllBytes(residentArcPath));
        var bctIndex = residentArc.IndexOf(@"scene\bgchange", BgChangeTableTypeHash);
        Assert.True(bctIndex >= 0, "scene\\bgchange not found in resident.arc");

        var expectedOverrides = ComputeVariantMaxOverrides(residentArc.GetFileData(bctIndex).Span, actualCounts);
        Assert.Equal(expectedOverrides.OrderBy(kv => kv.Key), overrides.OrderBy(kv => kv.Key));
    }

    private static Dictionary<int, byte> ComputeVariantMaxOverrides(ReadOnlySpan<byte> bct, byte[] actualCounts)
    {
        Assert.Equal("bct2"u8.ToArray(), bct[..4].ToArray());
        var version = BinaryPrimitives.ReadUInt32LittleEndian(bct.Slice(4, 4));
        Assert.Equal(1u, version);
        var entryCount = BinaryPrimitives.ReadUInt32LittleEndian(bct.Slice(8, 4));

        var pos = 12;
        var maxByBase = new byte[RoomIds.GameplayRoomCount];
        Array.Copy(actualCounts, maxByBase, RoomIds.GameplayRoomCount);

        for (uint i = 0; i < entryCount; i++)
        {
            var baseRoom = BinaryPrimitives.ReadUInt16LittleEndian(bct.Slice(pos, 2));
            var ruleCount = BinaryPrimitives.ReadUInt16LittleEndian(bct.Slice(pos + 2, 2));
            pos += 4;
            Assert.InRange(baseRoom, 0, RoomIds.GameplayRoomCount - 1);

            for (var r = 0; r < ruleCount; r++)
            {
                pos += 2; // flagId
                var targetRoom = BinaryPrimitives.ReadUInt16LittleEndian(bct.Slice(pos, 2));
                pos += 2;
                Assert.InRange(targetRoom, 0, RoomIds.GameplayRoomCount - 1);
                if (actualCounts[targetRoom] > maxByBase[baseRoom])
                    maxByBase[baseRoom] = actualCounts[targetRoom];
            }
        }
        Assert.Equal(bct.Length, pos);

        var overrides = new Dictionary<int, byte>();
        for (var room = 0; room < RoomIds.GameplayRoomCount; room++)
        {
            if (maxByBase[room] > actualCounts[room])
                overrides[room] = maxByBase[room];
        }
        return overrides;
    }

    private static int CountBscnEntries(ReadOnlySpan<byte> raw, string context)
    {
        Assert.Equal("XFS\0"u8.ToArray(), raw[..4].ToArray());
        var version = BinaryPrimitives.ReadUInt16LittleEndian(raw.Slice(4, 2));
        Assert.Equal((ushort)15, version);

        var classCount = (int)BinaryPrimitives.ReadUInt32LittleEndian(raw.Slice(16, 4));
        var typeTreeSize = (int)BinaryPrimitives.ReadUInt32LittleEndian(raw.Slice(20, 4));
        const int schemaBase = 24;

        var classes = new (uint Hash, (string Name, byte Type, int Bytes)[] Props)[classCount];
        for (var c = 0; c < classCount; c++)
        {
            var classOffset = (int)BinaryPrimitives.ReadUInt32LittleEndian(raw.Slice(schemaBase + c * 4, 4));
            var cpos = schemaBase + classOffset;
            var hash = BinaryPrimitives.ReadUInt32LittleEndian(raw.Slice(cpos, 4));
            var propCount = (int)BinaryPrimitives.ReadUInt32LittleEndian(raw.Slice(cpos + 4, 4));
            cpos += 8;

            var props = new (string Name, byte Type, int Bytes)[propCount];
            for (var p = 0; p < propCount; p++)
            {
                var nameOffset = (int)BinaryPrimitives.ReadUInt32LittleEndian(raw.Slice(cpos, 4));
                var type = raw[cpos + 4];
                var bytes = (int)BinaryPrimitives.ReadUInt16LittleEndian(raw.Slice(cpos + 6, 2));
                var nameSlice = raw[(schemaBase + nameOffset)..];
                var nul = nameSlice.IndexOf((byte)0);
                var name = Encoding.ASCII.GetString(nameSlice[..nul]);
                props[p] = (name, type, bytes);
                cpos += 24;
            }
            classes[c] = (hash, props);
        }

        var pos = schemaBase + typeTreeSize;
        var rootTag = BinaryPrimitives.ReadUInt32LittleEndian(raw.Slice(pos, 4));
        pos += 4;
        Assert.True((rootTag & 1u) == 1u, $"{context}: expected inline root object");
        var rootClassIdx = (int)((rootTag & 0xFFFFu) >> 1);
        Assert.Equal(SceneInfoTypeHash, classes[rootClassIdx].Hash);
        pos += 4; // root size

        foreach (var prop in classes[rootClassIdx].Props)
        {
            var count = (int)BinaryPrimitives.ReadUInt32LittleEndian(raw.Slice(pos, 4));
            pos += 4;

            if (prop.Name == "mEntry")
            {
                Assert.Equal(1, count);
                var arrTag = BinaryPrimitives.ReadUInt32LittleEndian(raw.Slice(pos, 4));
                pos += 4;
                Assert.True((arrTag & 1u) == 1u, $"{context}: expected inline MtArray for mEntry");
                var arrClassIdx = (int)((arrTag & 0xFFFFu) >> 1);
                Assert.Equal(MtArrayTypeHash, classes[arrClassIdx].Hash);
                pos += 4; // array object size

                foreach (var arrProp in classes[arrClassIdx].Props)
                {
                    var elemCount = (int)BinaryPrimitives.ReadUInt32LittleEndian(raw.Slice(pos, 4));
                    pos += 4;
                    if (arrProp.Name == "mpArray")
                    {
                        for (var e = 0; e < elemCount; e++)
                        {
                            var entryTag = BinaryPrimitives.ReadUInt32LittleEndian(raw.Slice(pos, 4));
                            pos += 4;
                            Assert.True((entryTag & 1u) == 1u, $"{context}: null or ref mEntry[{e}]");
                            var entryClassIdx = (int)((entryTag & 0xFFFFu) >> 1);
                            Assert.Equal(SceneEntryTypeHash, classes[entryClassIdx].Hash);
                            var entrySize = (int)BinaryPrimitives.ReadUInt32LittleEndian(raw.Slice(pos, 4));
                            pos += entrySize;
                        }
                        return elemCount;
                    }
                    SkipElements(raw, ref pos, elemCount, arrProp.Type, arrProp.Bytes);
                }
            }
            else
            {
                SkipElements(raw, ref pos, count, prop.Type, prop.Bytes);
            }
        }

        throw new InvalidDataException($"{context}: mEntry property not found in rSceneInfo.");
    }

    private static void SkipElements(ReadOnlySpan<byte> raw, ref int pos, int count, byte type, int bytes)
    {
        for (var i = 0; i < count; i++)
        {
            if (type is 1 or 2)
            {
                var tag = BinaryPrimitives.ReadUInt32LittleEndian(raw.Slice(pos, 4));
                pos += 4;
                if (tag != 0)
                {
                    var size = (int)BinaryPrimitives.ReadUInt32LittleEndian(raw.Slice(pos, 4));
                    pos += size;
                }
            }
            else if (type == 14)
            {
                var nul = raw[pos..].IndexOf((byte)0);
                Assert.True(nul >= 0, "Unterminated XFS string.");
                pos += nul + 1;
            }
            else
            {
                pos += bytes;
            }
        }
    }
}
