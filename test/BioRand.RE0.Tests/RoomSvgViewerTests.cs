using System.Globalization;
using System.Numerics;
using System.Xml.Linq;
using IntelOrca.Biohazard.BioRand.RE0.Rooms;
using IntelOrca.Biohazard.Mt.Collision;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

public sealed class RoomSvgViewerTests
{
    private static readonly XNamespace SvgNs = "http://www.w3.org/2000/svg";

    [Fact]
    public void CoordinateMath_EntryHeadingAndCameraForward_MatchDeducedConventions()
    {
        // Cardinal headings: 0 deg -> +Z, +90 deg -> +X, +-180 deg -> -Z, -90 deg -> -X
        AssertEntryForward(0f, 0f, 1f);
        AssertEntryForward(90f, 1f, 0f);
        AssertEntryForward(180f, 0f, -1f);
        AssertEntryForward(-90f, -1f, 0f);

        // Fallback to -rot0.y when Heading / HeadingDeg are unset
        var rotOnly = new RoomEntryData { Index = 0, Rot = [0f, -MathF.PI * 0.5f, 0f] };
        Assert.True(RoomCoordinateMath.TryGetEntryForwardXZ(rotOnly, out var rx, out var rz, out var rDeg));
        Assert.Equal(1f, rx, precision: 3);
        Assert.Equal(0f, rz, precision: 3);
        Assert.Equal(90f, rDeg, precision: 1);

        // Translation helper
        var stagePos = RoomCoordinateMath.AddTranslation([71f, 0f, 188f], [2690f, 0f, 0f]);
        Assert.Equal([2761f, 0f, 188f], stagePos);

        // Dummy camera detection
        Assert.True(RoomCoordinateMath.IsDummyCamera(new RoomCameraData { Index = 3, Pos = [100f, 100f, -100f], Dist = 24f }));
        Assert.True(RoomCoordinateMath.IsDummyCamera(new RoomCameraData { Index = 11, Pos = [0f, 0f, 0f], Rot = [0f, 0f, 0f] }));
        Assert.False(RoomCoordinateMath.IsDummyCamera(new RoomCameraData { Index = 0, Pos = [260.564f, 285.927f, 61.154f], Rot = [-1.138f, 2.5028f, 3.1416f], Dist = 2.4126f }));

        // Explicit camera target overrides provisional rot math
        var explicitCam = new RoomCameraData { Index = 0, Pos = [0f, 100f, 0f], Rot = [0f, 0f, 0f], Target = [50f, 0f, 0f] };
        Assert.True(RoomCoordinateMath.ComputeCameraForward(explicitCam, out var expFwd, out _, out var isExplicit));
        Assert.True(isExplicit);
        Assert.True(expFwd.X > 0.4f && expFwd.Y < -0.8f);
        Assert.True(RoomCoordinateMath.TryComputeCameraTargetXZ(explicitCam, 0f, 200f, out var etx, out var etz, out isExplicit));
        Assert.True(isExplicit);
        Assert.Equal(50f, etx, precision: 3);
        Assert.Equal(0f, etz, precision: 3);

        // Cross-check (+sin h, +cos h) across committed canonical rooms against door-to-entry inward vectors
        var roomsDir = Path.Combine(FindRepositoryRoot(), "data", "rooms");
        var index = RoomDataJson.DeserializeIndex(File.ReadAllText(Path.Combine(roomsDir, "index.json")));
        var aligned = 0;
        var total = 0;
        foreach (var item in index.Rooms.Where(r => !r.IsVariant))
        {
            var room = RoomDataJson.DeserializeRoom(File.ReadAllText(Path.Combine(roomsDir, item.File)));
            var doorZones = room.Zones
                .Where(z => !z.Empty && z.Center is { Length: >= 3 } && z.Triggers.Any(t => t.Kind == "door"))
                .ToArray();
            foreach (var entry in room.Entries.Where(e => !e.DemoOnly && e.Pos is { Length: >= 3 }))
            {
                if (!RoomCoordinateMath.TryGetEntryForwardXZ(entry, out var fdx, out var fdz, out _))
                    continue;
                var ex = entry.Pos![0];
                var ey = entry.Pos[1];
                var ez = entry.Pos[2];
                RoomZoneData? nearest = null;
                var bestDist = float.MaxValue;
                foreach (var z in doorZones)
                {
                    if (MathF.Abs(ey - z.Center![1]) >= 150f)
                        continue;
                    var dist = MathF.Sqrt((ex - z.Center[0]) * (ex - z.Center[0]) + (ez - z.Center[2]) * (ez - z.Center[2]));
                    if (dist < bestDist)
                    {
                        bestDist = dist;
                        nearest = z;
                    }
                }
                if (nearest != null && bestDist > 10f && bestDist < 200f)
                {
                    var vx = (ex - nearest.Center![0]) / bestDist;
                    var vz = (ez - nearest.Center[2]) / bestDist;
                    var dot = fdx * vx + fdz * vz;
                    total++;
                    if (dot > 0.5f)
                        aligned++;
                }
            }
        }
        Assert.True(total >= 200, $"Expected >= 200 door-entry pairs, saw {total}");
        Assert.True(aligned >= total - 5, $"Expected near-universal entry alignment, got {aligned}/{total}");
    }

    [Fact]
    public void SvgRenderer_SyntheticRoomWithAllFeatures_EmitsValidSvgAndAllLayers()
    {
        var doc = BuildSyntheticRoom();
        var svg = RoomSvgRenderer.Render(doc);

        Assert.DoesNotContain("\r\n", svg, StringComparison.Ordinal);
        Assert.EndsWith("\n", svg, StringComparison.Ordinal);

        var xml = XDocument.Parse(svg);
        var root = xml.Root;
        Assert.NotNull(root);
        Assert.Equal(SvgNs + "svg", root.Name);

        var viewBox = root.Attribute("viewBox")?.Value;
        Assert.NotNull(viewBox);
        var vbParts = viewBox.Split(' ', StringSplitOptions.RemoveEmptyEntries);
        Assert.Equal(4, vbParts.Length);
        foreach (var part in vbParts)
            Assert.True(float.TryParse(part, CultureInfo.InvariantCulture, out var v) && float.IsFinite(v));

        string[] expectedLayerIds =
        [
            "layer-grid",
            "layer-axes",
            "layer-floors",
            "layer-wall-bounds",
            "layer-walls",
            "layer-zones-aux",
            "layer-zones-camera",
            "layer-zones-event",
            "layer-cameras",
            "layer-doors",
            "layer-pickups",
            "layer-enemies",
            "layer-save",
            "layer-itembox",
            "layer-entries",
            "layer-hud",
        ];

        var groupsById = xml.Descendants(SvgNs + "g")
            .Where(g => g.Attribute("id") != null)
            .ToDictionary(g => g.Attribute("id")!.Value, StringComparer.Ordinal);

        foreach (var id in expectedLayerIds)
            Assert.True(groupsById.ContainsKey(id), $"Missing expected SVG layer group '{id}'.");

        Assert.Contains("url(#stair-hatch)", svg, StringComparison.Ordinal);
        Assert.Contains("url(#arrow-entry-usable)", svg, StringComparison.Ordinal);
        Assert.Contains("url(#arrow-entry-demo)", svg, StringComparison.Ordinal);
        Assert.Contains("url(#arrow-camera)", svg, StringComparison.Ordinal);
        Assert.Contains("D0→tr02:4 [K] [R]", svg, StringComparison.Ordinal);
        Assert.Contains("SAVE #1", svg, StringComparison.Ordinal);
        Assert.Contains("BOX (Storage)", svg, StringComparison.Ordinal);
        Assert.Contains("+Z (0°)", svg, StringComparison.Ordinal);
        Assert.Contains("+X (+90°)", svg, StringComparison.Ordinal);
        Assert.Contains("excl. 1 dummy cam, 1 placeholder pickup, 1 unset entry", svg, StringComparison.Ordinal);
        Assert.DoesNotContain("-50000", svg, StringComparison.Ordinal);
    }

    [Fact]
    public void ViewerGenerator_CommittedRooms_ProducesDeterministicValidSvgsAndIndexHtml()
    {
        var roomsDir = Path.Combine(FindRepositoryRoot(), "data", "rooms");
        var generator = new RoomViewerGenerator();

        var runA = generator.Generate(roomsDir);
        var runB = generator.Generate(roomsDir);

        Assert.Equal(159, runA.RoomCount);
        Assert.Equal(159, runB.RoomCount);
        Assert.DoesNotContain("\r\n", runA.IndexHtml, StringComparison.Ordinal);
        Assert.Equal(runA.IndexHtml, runB.IndexHtml);
        Assert.Contains("RE0 Room SVG Viewer", runA.IndexHtml, StringComparison.Ordinal);
        Assert.Contains("tr05.svg", runA.IndexHtml, StringComparison.Ordinal);
        Assert.Contains("sh00.svg", runA.IndexHtml, StringComparison.Ordinal);

        var representativeIds = new HashSet<string>(["tr05", "tr07", "tr0c", "tr18", "sh00", "dm00", "ch00", "bt00", "pl01", "sh09"], StringComparer.Ordinal);
        var seenReps = new HashSet<string>(StringComparer.Ordinal);

        for (var i = 0; i < runA.RoomSvgs.Count; i++)
        {
            var (id, svgA) = runA.RoomSvgs[i];
            var (idB, svgB) = runB.RoomSvgs[i];
            Assert.Equal(id, idB);
            Assert.Equal(svgA, svgB);
            Assert.DoesNotContain("\r\n", svgA, StringComparison.Ordinal);

            var xml = XDocument.Parse(svgA);
            var groupsById = xml.Descendants(SvgNs + "g")
                .Where(g => g.Attribute("id") != null)
                .ToDictionary(g => g.Attribute("id")!.Value, StringComparer.Ordinal);

            Assert.True(groupsById.ContainsKey("layer-floors"), $"{id}: missing layer-floors");
            Assert.True(groupsById["layer-floors"].Elements().Any(), $"{id}: empty layer-floors");
            Assert.True(groupsById.ContainsKey("layer-walls"), $"{id}: missing layer-walls");
            Assert.True(groupsById.ContainsKey("layer-entries"), $"{id}: missing layer-entries");
            Assert.True(groupsById.ContainsKey("layer-hud"), $"{id}: missing layer-hud");

            if (representativeIds.Contains(id))
                seenReps.Add(id);
            if (id == "tr18")
                Assert.Contains("variant of tr0c", svgA, StringComparison.Ordinal);
            if (id is "sh00" or "pl01")
                Assert.Contains("SAVE #", svgA, StringComparison.Ordinal);
        }

        Assert.Equal(representativeIds.Count, seenReps.Count);

        var tempDir = Path.Combine(Path.GetTempPath(), $"re0-viewer-{Guid.NewGuid():N}");
        try
        {
            RoomViewerGenerator.WriteOutput(runA, tempDir);
            Assert.Empty(RoomViewerGenerator.CheckOutput(runA, tempDir));

            var sampleSvgPath = Path.Combine(tempDir, "tr05.svg");
            File.WriteAllText(sampleSvgPath, "<svg/>");
            var diffs = RoomViewerGenerator.CheckOutput(runA, tempDir);
            Assert.Contains(diffs, d => d.StartsWith("Differs:", StringComparison.Ordinal) && d.EndsWith("tr05.svg", StringComparison.Ordinal));

            File.Delete(Path.Combine(tempDir, "index.html"));
            var missing = RoomViewerGenerator.CheckOutput(runA, tempDir);
            Assert.Contains(missing, d => d.StartsWith("Missing", StringComparison.Ordinal) && d.EndsWith("index.html", StringComparison.Ordinal));
        }
        finally
        {
            if (Directory.Exists(tempDir))
                Directory.Delete(tempDir, recursive: true);
        }
    }

    [Fact]
    public void ViewerGenerator_RoomFilter_WritesOnlySelectedRoomsAndRejectsUnknown()
    {
        var roomsDir = Path.Combine(FindRepositoryRoot(), "data", "rooms");
        var generator = new RoomViewerGenerator();

        var subset = generator.Generate(roomsDir, ["sh00", "tr05"]);
        Assert.Equal(2, subset.RoomCount);
        Assert.Equal(["tr05", "sh00"], subset.RoomSvgs.Select(x => x.Id).ToArray());
        Assert.Contains("\"id\":\"tr05\"", subset.IndexHtml, StringComparison.Ordinal);
        Assert.Contains("\"id\":\"sh00\"", subset.IndexHtml, StringComparison.Ordinal);
        Assert.DoesNotContain("\"id\":\"tr07\"", subset.IndexHtml, StringComparison.Ordinal);

        Assert.Throws<ArgumentException>(() => generator.Generate(roomsDir, ["zz99"]));
    }

    private static void AssertEntryForward(float deg, float expectedX, float expectedZ)
    {
        var entry = new RoomEntryData
        {
            Index = 0,
            Heading = deg * (MathF.PI / 180f),
            HeadingDeg = deg,
        };
        Assert.True(RoomCoordinateMath.TryGetEntryForwardXZ(entry, out var dx, out var dz, out var outDeg));
        Assert.Equal(expectedX, dx, precision: 3);
        Assert.Equal(expectedZ, dz, precision: 3);
        Assert.Equal(deg, outDeg, precision: 1);
    }

    private static RoomDataDocument BuildSyntheticRoom()
    {
        var width = 6;
        var depth = 6;
        var bitmap0 = new byte[(width * depth + 7) >> 3];
        var bitmap1 = new byte[(width * depth + 7) >> 3];
        for (var z = 0; z < 4; z++)
            for (var x = 0; x < 4; x++)
                SetBit(bitmap0, width, x, z);
        SetBit(bitmap1, width, 4, 2);
        SetBit(bitmap1, width, 5, 2);

        return new RoomDataDocument
        {
            Id = "zz00",
            RoomId = 0,
            Base = "zz99",
            VariantFlag = 42,
            Name = "Synthetic Test Room",
            Translation = [1000f, 0f, 500f],
            Bounds = new RoomBoundsDto { Min = [0f, 0f, 0f], Max = [200f, 250f, 200f] },
            Floor = new RoomFloorData
            {
                CellSize = 25f,
                PlayerRadius = 30f,
                WallMask = RoomCollision.PrimaryWallMask,
                Origin = [0f, 0f],
                Width = width,
                Depth = depth,
                Levels =
                [
                    new RoomFloorLevel
                    {
                        Level = 0,
                        Y = 0f,
                        MinY = 0f,
                        MaxY = 0f,
                        HasStairs = false,
                        WalkableCount = 16,
                        Walkable = Convert.ToBase64String(bitmap0),
                        WallSegments = [[0f, 0f, 150f, 0f], [0f, 0f, 0f, 150f]],
                    },
                    new RoomFloorLevel
                    {
                        Level = 1,
                        Y = 120f,
                        MinY = 0f,
                        MaxY = 120f,
                        HasStairs = true,
                        WalkableCount = 2,
                        Walkable = Convert.ToBase64String(bitmap1),
                        WallSegments = [[100f, 50f, 150f, 50f]],
                    },
                ],
            },
            Walls =
            [
                new RoomWallGroup { Mask = RoomCollision.PrimaryWallMask, Name = "primary", FaceCount = 8, Bounds = new RoomBoundsDto { Min = [0f, 0f, 0f], Max = [150f, 250f, 150f] } },
                new RoomWallGroup { Mask = RoomCollision.EnemyWallMask, Name = "enemy", FaceCount = 4, Bounds = new RoomBoundsDto { Min = [10f, 0f, 10f], Max = [140f, 250f, 140f] } },
                new RoomWallGroup { Mask = RoomCollision.LedgeMask, Name = "ledge", FaceCount = 2, Bounds = new RoomBoundsDto { Min = [90f, 0f, 40f], Max = [150f, 120f, 90f] } },
            ],
            Entries =
            [
                new RoomEntryData
                {
                    Index = 0,
                    Pos = [40f, 0f, 120f],
                    PartnerPos = [70f, 0f, 120f],
                    Heading = 0f,
                    HeadingDeg = 0f,
                    HasPrimary = true,
                    HasAlt = true,
                    HasPartner = true,
                    DemoOnly = false,
                    Walkable = true,
                    FloorLevel = 0,
                },
                new RoomEntryData
                {
                    Index = 1,
                    Pos = [120f, 120f, 65f],
                    Heading = MathF.PI * 0.5f,
                    HeadingDeg = 90f,
                    HasPrimary = true,
                    DemoOnly = true,
                    Walkable = true,
                    FloorLevel = 1,
                },
                new RoomEntryData
                {
                    Index = 2,
                    PartnerPos = [30f, 0f, 40f],
                    HasPartner = true,
                    DemoOnly = true,
                },
                new RoomEntryData
                {
                    Index = 3,
                    DemoOnly = true,
                },
            ],
            Cameras =
            [
                new RoomCameraData { Index = 0, FloorLabel = "1F", Pos = [140f, 240f, 20f], Rot = [0.6f, -0.8f, 0f], Dist = 2.4f },
                new RoomCameraData { Index = 1, FloorLabel = "2F", Pos = [20f, 200f, 160f], Target = [80f, 0f, 80f], Dist = 2.2f, Scrolling = true },
                new RoomCameraData { Index = 2, FloorLabel = "1F", Pos = [100f, 100f, -100f], Dist = 24f },
            ],
            Zones =
            [
                new RoomZoneData
                {
                    Index = 0,
                    Center = [80f, 0f, 160f],
                    Bounds = new RoomBoundsDto { Min = [60f, -10f, 145f], Max = [100f, 10f, 175f] },
                    Triggers = [new RoomTriggerData { Trigger = 1, Kind = "door", CondName = "DoorInteract" }],
                },
                new RoomZoneData
                {
                    Index = 1,
                    Center = [30f, 0f, 30f],
                    Bounds = new RoomBoundsDto { Min = [15f, -10f, 15f], Max = [45f, 10f, 45f] },
                    Triggers = [new RoomTriggerData { Trigger = 2, Kind = "examine", CondName = "ExamineZone" }],
                },
            ],
            CameraZones =
            [
                new RoomZoneData { Index = 0, Center = [75f, 100f, 75f], Bounds = new RoomBoundsDto { Min = [0f, 0f, 0f], Max = [150f, 200f, 150f] } },
            ],
            FootstepZones =
            [
                new RoomSimpleZoneData { Index = 0, Center = [50f, 0f, 50f], Bounds = new RoomBoundsDto { Min = [25f, 0f, 25f], Max = [75f, 20f, 75f] } },
            ],
            NoDropZones =
            [
                new RoomSimpleZoneData { Index = 0, Center = [100f, 0f, 100f], Bounds = new RoomBoundsDto { Min = [80f, 0f, 80f], Max = [120f, 20f, 120f] } },
            ],
            Doors =
            [
                new RoomDoorData
                {
                    DoorId = 0,
                    Target = "tr02",
                    TargetRoomId = 2,
                    TargetEntry = 4,
                    Opcode = "door",
                    Keys = [72],
                    Character = "rebecca",
                    Bindings = [new RoomDoorBinding { Trigger = 1, ZoneLayer = "b", Zone = 0 }],
                },
            ],
            Pickups =
            [
                new RoomPickupData { Id = 0, Item = 43, ItemName = "Green Herb", Amount = 1, Pos = [55f, 0f, 55f], OnFloor = true },
                new RoomPickupData { Id = 1, Item = 22, ItemName = "Handgun", Amount = 15, Pos = [145f, 0f, 120f], OnFloor = false, SnappedPos = [87.5f, 0f, 87.5f], SnapDistance = 66f, Fixed = true },
                new RoomPickupData { Id = 2, Item = 1, ItemName = "Dial", Amount = 1, Pos = [0f, -50000f, 0f], Placeholder = true },
            ],
            ScriptPickups =
            [
                new RoomScriptPickupData { Trigger = 5, ZoneLayer = "b", Zone = 1, Item = 44, ItemName = "Red Herb", Count = 1, Opcode = "item_get", Offset = "0x0100" },
            ],
            Enemies =
            [
                new RoomEnemyData { Id = 0, Type = 0x10, TypeName = "Zombie", Pos = [110f, 0f, 95f] },
            ],
            Save = new RoomSaveData
            {
                Id = 1,
                Trigger = 3,
                ZoneLayer = "b",
                Zone = 1,
                Pos = [25f, 0f, 25f],
                FloorLevel = 0,
                SnappedPos = [37.5f, 0f, 37.5f],
                SnapDistance = 17.68f,
            },
            ItemBox = new RoomItemBoxData
            {
                Pos = [125f, 0f, 130f],
                Label = "Storage",
            },
        };
    }

    private static void SetBit(byte[] bitmap, int width, int x, int z)
    {
        var idx = z * width + x;
        bitmap[idx >> 3] |= (byte)(1 << (idx & 7));
    }

    private static string FindRepositoryRoot()
    {
        foreach (var start in new[] { AppContext.BaseDirectory, Directory.GetCurrentDirectory() })
        {
            var dir = new DirectoryInfo(start);
            while (dir != null)
            {
                if (File.Exists(Path.Combine(dir.FullName, "biorand-re0.slnx")))
                    return dir.FullName;
                dir = dir.Parent;
            }
        }
        throw new DirectoryNotFoundException("Could not locate repository root containing biorand-re0.slnx.");
    }
}
